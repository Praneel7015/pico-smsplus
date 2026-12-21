/*
 * Minimal ST7735 1.8" 128x160 driver for RP2040 handheld ports.
 *
 * Copyright (c) 2026 Praneel7015. MIT License:
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions: the above copyright
 * notice and this permission notice shall be included in all copies or
 * substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
 * WITHOUT WARRANTY OF ANY KIND.
 *
 * Written with the help of an AI assistant (Anthropic's Claude). Derived from
 * mk_st7735.c in github.com/Praneel7015/Pico-GB; init values follow Adafruit's
 * ST7735 library (red tab).
 *
 * Wiring (Pico-GB handheld): SPI0, CS GP17, SCK GP18, MOSI GP19, DC GP20,
 * RST GP21, backlight GP22. Panel tuning: ST7735_MADCTL (0x68 landscape BGR,
 * SD slot on top; upside down 0xA8; red/blue swapped 0x60/0xA0), ST7735_XOFF/YOFF,
 * ST7735_INVERT. The ring of lines is sent by DMA, one RAMWR window per frame;
 * the DMA interrupt (ST7735_DMA_IRQ, 0 or 1) runs on the core that called
 * st7735_stream_begin().
 */
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/spi.h"
#include "hardware/sync.h"
#include "pico/time.h"

#include "st7735.h"

#ifndef ST7735_SPI
#define ST7735_SPI spi0
#endif
#ifndef ST7735_PIN_CS
#define ST7735_PIN_CS 17
#endif
#ifndef ST7735_PIN_SCK
#define ST7735_PIN_SCK 18
#endif
#ifndef ST7735_PIN_MOSI
#define ST7735_PIN_MOSI 19
#endif
#ifndef ST7735_PIN_DC
#define ST7735_PIN_DC 20
#endif
#ifndef ST7735_PIN_RST
#define ST7735_PIN_RST 21
#endif
#ifndef ST7735_PIN_BL
#define ST7735_PIN_BL 22
#endif
#ifndef ST7735_MADCTL
#define ST7735_MADCTL 0x68
#endif
#ifndef ST7735_XOFF
#define ST7735_XOFF 0
#endif
#ifndef ST7735_YOFF
#define ST7735_YOFF 0
#endif
#ifndef ST7735_INVERT
#define ST7735_INVERT 0
#endif
#ifndef ST7735_RING
#define ST7735_RING 8		/* lines of ST7735_WIDTH pixels */
#endif
#ifndef ST7735_DMA_IRQ
#define ST7735_DMA_IRQ 0
#endif

#if ST7735_DMA_IRQ == 0
#define ST_IRQ DMA_IRQ_0
#define st_ints (dma_hw->ints0)
#define st_irq_enable(ch, on) dma_channel_set_irq0_enabled(ch, on)
#define st_irq_ack(ch) dma_channel_acknowledge_irq0(ch)
#else
#define ST_IRQ DMA_IRQ_1
#define st_ints (dma_hw->ints1)
#define st_irq_enable(ch, on) dma_channel_set_irq1_enabled(ch, on)
#define st_irq_ack(ch) dma_channel_acknowledge_irq1(ch)
#endif

static int dma_ch = -1;
static bool streaming;
static unsigned next_y;
static unsigned vp_x, vp_y, vp_w = ST7735_WIDTH, vp_h = ST7735_HEIGHT;

static uint16_t ring[ST7735_RING][ST7735_WIDTH];
static uint8_t ring_y[ST7735_RING];
static volatile uint32_t head, tail;
static volatile bool dma_running;

void __attribute__((weak)) st7735_line_sent(void) {}

static __force_inline void cs(bool v) { gpio_put(ST7735_PIN_CS, v); }
static __force_inline void dc(bool v) { gpio_put(ST7735_PIN_DC, v); }
static __force_inline void spi_bits(unsigned bits)
{
    spi_set_format(ST7735_SPI, bits, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
}

static void st_sync(void)
{
    while (head != tail || dma_running)
        tight_loop_contents();
    while (spi_is_busy(ST7735_SPI))
        tight_loop_contents();
}

/* also reached from the DMA IRQ (window_raw) while a flash save has XIP off */
static void __not_in_flash_func(cmd_raw)(uint8_t c, const uint8_t *args, size_t n)
{
    streaming = false;
    spi_bits(8);
    cs(0);
    dc(0);
    spi_write_blocking(ST7735_SPI, &c, 1);
    dc(1);
    if (n)
        spi_write_blocking(ST7735_SPI, args, n);
    cs(1);
    spi_bits(16);
}

static void cmd(uint8_t c, const uint8_t *args, size_t n)
{
    st_sync();
    cmd_raw(c, args, n);
}

/* Open x0..x1, y0..y1 and start RAMWR; leaves CS low, DC high, 16 bit. */
static void __not_in_flash_func(window_raw)(unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    uint8_t ca[4] = {0, (uint8_t)(x0 + ST7735_XOFF), 0, (uint8_t)(x1 + ST7735_XOFF)};
    uint8_t ra[4] = {0, (uint8_t)(y0 + ST7735_YOFF), 0, (uint8_t)(y1 + ST7735_YOFF)};
    uint8_t c = 0x2C;

    cmd_raw(0x2A, ca, 4);
    cmd_raw(0x2B, ra, 4);
    spi_bits(8);
    cs(0);
    dc(0);
    spi_write_blocking(ST7735_SPI, &c, 1);
    dc(1);
    spi_bits(16);
}

void st7735_fill_rect(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t color)
{
    if (!w || !h || x >= ST7735_WIDTH || y >= ST7735_HEIGHT)
        return;
    if (x + w > ST7735_WIDTH) w = ST7735_WIDTH - x;
    if (y + h > ST7735_HEIGHT) h = ST7735_HEIGHT - y;
    st_sync();
    window_raw(x, y, x + w - 1, y + h - 1);
    for (unsigned n = w * h; n; n--) {
        while (!spi_is_writable(ST7735_SPI))
            tight_loop_contents();
        spi_get_hw(ST7735_SPI)->dr = color;
    }
    while (spi_is_busy(ST7735_SPI))
        tight_loop_contents();
    /* drain RX so the FIFO does not overflow later */
    while (spi_is_readable(ST7735_SPI))
        (void)spi_get_hw(ST7735_SPI)->dr;
    cs(1);
}

void st7735_init(uint32_t spi_hz)
{
    static const uint8_t frm[] = {0x01, 0x2C, 0x2D};
    static const uint8_t frm3[] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};
    static const uint8_t invc[] = {0x07};
    static const uint8_t pw1[] = {0xA2, 0x02, 0x84};
    static const uint8_t pw2[] = {0xC5};
    static const uint8_t pw3[] = {0x0A, 0x00};
    static const uint8_t pw4[] = {0x8A, 0x2A};
    static const uint8_t pw5[] = {0x8A, 0xEE};
    static const uint8_t vm1[] = {0x0E};
    static const uint8_t mad[] = {ST7735_MADCTL};
    static const uint8_t col[] = {0x05};
    static const uint8_t gp[] = {0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D,
                                 0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10};
    static const uint8_t gn[] = {0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D,
                                 0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10};
    const unsigned outs[] = {ST7735_PIN_CS, ST7735_PIN_DC, ST7735_PIN_RST, ST7735_PIN_BL};

    for (unsigned i = 0; i < 4; i++) {
        gpio_init(outs[i]);
        gpio_set_dir(outs[i], GPIO_OUT);
        gpio_put(outs[i], outs[i] != ST7735_PIN_BL);
    }
    gpio_set_function(ST7735_PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(ST7735_PIN_MOSI, GPIO_FUNC_SPI);
    spi_init(ST7735_SPI, 1000000);

    /* SPI clock = clk_peri / (CPSDVSR * (1 + SCR)), CPSDVSR = 2: pick the
     * fastest clock not above spi_hz. spi_set_baudrate() would also do this,
     * but only if the SDK knows the real clk_peri; ask it directly. */
    uint32_t peri = clock_get_hz(clk_peri);
    uint32_t scr = (peri + 2 * spi_hz - 1) / (2 * spi_hz);
    if (scr < 1) scr = 1;
    if (scr > 256) scr = 256;
    spi_get_hw(ST7735_SPI)->cpsr = 2;
    hw_write_masked(&spi_get_hw(ST7735_SPI)->cr0, (scr - 1) << SPI_SSPCR0_SCR_LSB, SPI_SSPCR0_SCR_BITS);
    spi_bits(16);

    if (dma_ch < 0) {
        dma_ch = dma_claim_unused_channel(true);
        dma_channel_config c = dma_channel_get_default_config(dma_ch);
        channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
        channel_config_set_read_increment(&c, true);
        channel_config_set_write_increment(&c, false);
        channel_config_set_dreq(&c, spi_get_dreq(ST7735_SPI, true));
        dma_channel_configure(dma_ch, &c, &spi_get_hw(ST7735_SPI)->dr, NULL, 0, false);
    }
    head = tail = 0;
    dma_running = false;

    gpio_put(ST7735_PIN_RST, 1);
    sleep_ms(5);
    gpio_put(ST7735_PIN_RST, 0);
    sleep_ms(20);
    gpio_put(ST7735_PIN_RST, 1);
    sleep_ms(150);

    cmd(0x01, NULL, 0); sleep_ms(150);   /* SWRESET */
    cmd(0x11, NULL, 0); sleep_ms(255);   /* SLPOUT */
    cmd(0xB1, frm, 3);
    cmd(0xB2, frm, 3);
    cmd(0xB3, frm3, 6);
    cmd(0xB4, invc, 1);
    cmd(0xC0, pw1, 3);
    cmd(0xC1, pw2, 1);
    cmd(0xC2, pw3, 2);
    cmd(0xC3, pw4, 2);
    cmd(0xC4, pw5, 2);
    cmd(0xC5, vm1, 1);
    cmd(ST7735_INVERT ? 0x21 : 0x20, NULL, 0);
    cmd(0x36, mad, 1);
    cmd(0x3A, col, 1);
    cmd(0xE0, gp, 16);
    cmd(0xE1, gn, 16);
    cmd(0x13, NULL, 0); sleep_ms(10);    /* NORON */
    cmd(0x29, NULL, 0); sleep_ms(100);   /* DISPON (backlight still off) */
    st7735_fill_rect(0, 0, ST7735_WIDTH, ST7735_HEIGHT, 0);
    gpio_put(ST7735_PIN_BL, 1);
}

void st7735_set_viewport(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t bar)
{
    if (!w || !h || x + w > ST7735_WIDTH || y + h > ST7735_HEIGHT) {
        x = 0; y = 0; w = ST7735_WIDTH; h = ST7735_HEIGHT;
    }
    st_sync();
    vp_x = x; vp_y = y; vp_w = w; vp_h = h;
    st7735_fill_rect(0, 0, ST7735_WIDTH, y, bar);
    st7735_fill_rect(0, y + h, ST7735_WIDTH, ST7735_HEIGHT - (y + h), bar);
    st7735_fill_rect(0, y, x, h, bar);
    st7735_fill_rect(x + w, y, ST7735_WIDTH - (x + w), h, bar);
}

/* Send ring[tail], with the DMA IRQ masked. */
static void __not_in_flash_func(ring_kick)(void)
{
    if (head == tail) {
        dma_running = false;
        return;
    }
    unsigned y = ring_y[tail % ST7735_RING];
    if (!streaming || y != next_y) {
        while (spi_is_busy(ST7735_SPI))
            tight_loop_contents();
        window_raw(vp_x, vp_y + y, vp_x + vp_w - 1, vp_y + vp_h - 1);
        streaming = true;
    }
    next_y = y + 1;
    dma_running = true;
    dma_channel_transfer_from_buffer_now(dma_ch, ring[tail % ST7735_RING], vp_w);
}

static void __not_in_flash_func(ring_irq)(void)
{
    if (!(st_ints & (1u << dma_ch)))
        return;
    st_ints = 1u << dma_ch;
    if (!dma_running)
        return;
    tail++;
    ring_kick();
    st7735_line_sent();
}

void st7735_stream_begin(void)
{
    st_irq_ack(dma_ch);
    irq_set_exclusive_handler(ST_IRQ, ring_irq);
    st_irq_enable(dma_ch, true);
    irq_set_enabled(ST_IRQ, true);
}

uint16_t *__not_in_flash_func(st7735_line_try)(void)
{
    if (head - tail >= ST7735_RING)
        return NULL;
    return ring[head % ST7735_RING];
}

void __not_in_flash_func(st7735_line_commit)(unsigned row)
{
    ring_y[head % ST7735_RING] = (uint8_t)row;
    uint32_t save = save_and_disable_interrupts();
    head++;
    if (!dma_running)
        ring_kick();
    restore_interrupts(save);
}
