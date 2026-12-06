/*
 * SD card in SPI mode on the display module's slot, with ChaN FatFs's disk
 * functions (diskio.h). From the Doom port (github.com/Praneel7015/rp2040-doom,
 * src/pico/sd_save.c).
 *
 * Copyright (c) 2026 Praneel7015. MIT License (text in st7735.c).
 * Written with the help of an AI assistant (Anthropic's Claude).
 */
#include <stdbool.h>
#include <stdint.h>

#include "pico.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/time.h"

#include "ff.h"
#include "diskio.h"

/* the display module's SD slot on the Pico-GB wiring */
#ifndef SD_SPI
#define SD_SPI spi1
#endif
#ifndef SD_PIN_MISO
#define SD_PIN_MISO 12
#endif
#ifndef SD_PIN_CS
#define SD_PIN_CS 13
#endif
#ifndef SD_PIN_SCK
#define SD_PIN_SCK 14
#endif
#ifndef SD_PIN_MOSI
#define SD_PIN_MOSI 15
#endif

/* ------------------------------------------------------------ SD card ---- */

static bool sd_ok, sd_hc;

static inline uint8_t xfer(uint8_t b)
{
    uint8_t r;
    spi_write_read_blocking(SD_SPI, &b, &r, 1);
    return r;
}

static void deselect(void)
{
    gpio_put(SD_PIN_CS, 1);
    xfer(0xff); /* one more clock so the card lets go of MISO */
}

static bool wait_ready(uint32_t ms)
{
    absolute_time_t until = make_timeout_time_ms(ms);
    while (xfer(0xff) != 0xff)
        if (time_reached(until))
            return false;
    return true;
}

static uint8_t cmd(uint8_t c, uint32_t arg)
{
    uint8_t r;
    if (c != 0 && !wait_ready(500))
        return 0xff;
    xfer(0x40 | c);
    xfer(arg >> 24);
    xfer(arg >> 16);
    xfer(arg >> 8);
    xfer(arg);
    xfer(c == 0 ? 0x95 : c == 8 ? 0x87 : 0x01);
    for (int i = 0; i < 10; i++)
        if (!((r = xfer(0xff)) & 0x80))
            return r;
    return 0xff;
}

static bool sd_init(void)
{
    uint8_t r;
    bool v2 = false;

    sd_ok = false;
    spi_init(SD_SPI, 400000);
    gpio_set_function(SD_PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(SD_PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(SD_PIN_MISO, GPIO_FUNC_SPI);
    gpio_pull_up(SD_PIN_MISO);
    gpio_init(SD_PIN_CS);
    gpio_set_dir(SD_PIN_CS, GPIO_OUT);
    gpio_put(SD_PIN_CS, 1);
    for (int i = 0; i < 10; i++)
        xfer(0xff); /* >= 74 clocks with CS high */

    gpio_put(SD_PIN_CS, 0);
    for (int i = 0; (r = cmd(0, 0)) != 0x01; i++)
        if (i > 20)
            goto out;
    if (cmd(8, 0x1aa) == 0x01) {
        uint8_t ocr[4];
        for (int i = 0; i < 4; i++)
            ocr[i] = xfer(0xff);
        if (ocr[2] != 0x01 || ocr[3] != 0xaa)
            goto out;
        v2 = true;
    }
    absolute_time_t until = make_timeout_time_ms(1500);
    do {
        cmd(55, 0);
        r = cmd(41, v2 ? 0x40000000u : 0);
        if (time_reached(until))
            goto out;
    } while (r != 0);
    sd_hc = false;
    if (v2) {
        /* without the OCR we can't tell block from byte addressing */
        if (cmd(58, 0) != 0)
            goto out;
        uint8_t ocr0 = xfer(0xff);
        xfer(0xff);
        xfer(0xff);
        xfer(0xff);
        sd_hc = ocr0 & 0x40;
    }
    if (!sd_hc && cmd(16, 512) != 0)
        goto out;
    sd_ok = true;
out:
    deselect();
    if (sd_ok)
        spi_set_baudrate(SD_SPI, 12500000);
    return sd_ok;
}

static bool sd_read(uint32_t lba, uint8_t *buf)
{
    bool ok = false;
    uint8_t t;
    gpio_put(SD_PIN_CS, 0);
    if (cmd(17, sd_hc ? lba : lba * 512) == 0) {
        absolute_time_t until = make_timeout_time_ms(300);
        while ((t = xfer(0xff)) == 0xff && !time_reached(until))
            ;
        if (t == 0xfe) {
            spi_read_blocking(SD_SPI, 0xff, buf, 512);
            xfer(0xff);
            xfer(0xff); /* CRC */
            ok = true;
        }
    }
    deselect();
    return ok;
}

static bool sd_write(uint32_t lba, const uint8_t *buf)
{
    bool ok = false;
    gpio_put(SD_PIN_CS, 0);
    if (cmd(24, sd_hc ? lba : lba * 512) == 0) {
        xfer(0xff);
        xfer(0xfe); /* start block */
        spi_write_blocking(SD_SPI, buf, 512);
        xfer(0xff);
        xfer(0xff); /* CRC (not checked in SPI mode) */
        ok = (xfer(0xff) & 0x1f) == 0x05 && wait_ready(500);
    }
    deselect();
    return ok;
}

/* ------------------------------------------------- FatFs disk glue ---- */

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 && sd_ok ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return pdrv == 0 && sd_init() ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv || !sd_ok)
        return RES_NOTRDY;
    for (; count; count--, sector++, buff += 512)
        if (!sd_read(sector, buff))
            return RES_ERROR;
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv || !sd_ok)
        return RES_NOTRDY;
    for (; count; count--, sector++, buff += 512)
        if (!sd_write(sector, buff))
            return RES_ERROR;
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd_, void *buff)
{
    (void)buff;
    if (pdrv || !sd_ok)
        return RES_NOTRDY;
    if (cmd_ == CTRL_SYNC) {
        gpio_put(SD_PIN_CS, 0);
        bool ok = wait_ready(500);
        deselect();
        return ok ? RES_OK : RES_ERROR;
    }
    return RES_PARERR;
}
