/*
 * SMS Plus (Sega Master System, Game Gear, SG-1000) on the Pico-GB handheld
 * with a 1.8" ST7735 display (160x128).
 *
 * Copyright (c) 2026 Praneel7015. GPL-3.0-or-later, like the rest of this
 * repository (see LICENSE). Written with the help of an AI assistant
 * (Anthropic's Claude). Built like the InfoNES port for the same handheld
 * (github.com/Praneel7015/PicoSystem_InfoNes, st7735/main_st7735.cpp).
 *
 * Replaces main.cpp (HDMI boards) for the ST7735 build:
 *
 *  - Picture: smsplus hands over one line at a time (palette indices); core 0
 *    turns it into packed colours, core 1 scales it and streams it to the
 *    panel by DMA. Nothing is cropped:
 *      Game Gear 160x144      -> 160x128 (9 lines to 8)
 *      Master System 256x192  -> 160x120 (8:5 both ways; 4-pixel bars)
 *      Master System 256x224  -> 160x128 (8:5 across, 7:4 down)
 *  - Sound: the PSG at 44.1 kHz by I2S (GP26-28); waiting for the previous
 *    frame's sound paces the emulation.
 *  - Buttons on GP2-9: B = button 1, A = button 2, START = Start (Game Gear)
 *    or Pause (Master System). SELECT+START held 2 s: save and back to the
 *    boot loader.
 *  - The ROM is in flash at SMS_ROM_ADDR. Its file is found on the SD card
 *    by content, which gives its size and type (.sms, .gg, .sg); without a
 *    card, the "TMR SEGA" header is used. Battery RAM is saved to
 *    "<rom file name>.sav" next to the ROM.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/vreg.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"

#include "shared.h"

extern "C" {
#include "st7735.h"
#include "i2s.h"
#include "ff.h"
#include "handheld_boot.h"
}

#ifndef SMS_ROM_ADDR
#define SMS_ROM_ADDR 0x10080000u
#endif
#define SMS_ROM_MAX (PICO_FLASH_SIZE_BYTES - (SMS_ROM_ADDR - XIP_BASE))
#ifndef SMS_SYS_KHZ
#define SMS_SYS_KHZ 250000
#endif
#ifndef SMS_SPI_HZ
#define SMS_SPI_HZ 24000000 /* clk_peri is 48 MHz after set_sys_clock_khz() in SDK 2.x */
#endif

enum { PIN_UP = 2, PIN_DOWN, PIN_LEFT, PIN_RIGHT, PIN_A, PIN_B, PIN_SELECT, PIN_START };

/* ----------------------------------------------- memory for the core ---- */

extern "C" void *frens_f_malloc(size_t size) { return malloc(size); }
extern "C" void frens_f_free(void *ptr) { free(ptr); }

/* ----------------------------------------------------------- palette ---- */

/* Colours as "spread" words: 5-bit R, G, B in 10-bit fields (bits 20, 10,
 * 0), so one add or multiply works on all three channels. */
static uint32_t pal_spread[32];

static inline uint32_t spread5(unsigned r, unsigned g, unsigned b)
{
    return (r << 20) | (g << 10) | b;
}

extern "C" void __not_in_flash_func(sms_palette_sync)(int index)
{
    static const uint8_t lv[4] = {0, 10, 21, 31};
    uint8_t c = vdp.cram[index];
    pal_spread[index] = spread5(lv[c & 3], lv[(c >> 2) & 3], lv[(c >> 4) & 3]);
}

extern "C" void __not_in_flash_func(sms_palette_syncGG)(int index)
{
    uint8_t lo = vdp.cram[(index << 1) | 0], hi = vdp.cram[(index << 1) | 1];
    unsigned r = lo & 15, g = lo >> 4, b = hi & 15;
    pal_spread[index] = spread5((r * 31 + 7) / 15, (g * 31 + 7) / 15, (b * 31 + 7) / 15);
}

extern "C" void sms_palette_syncSG(int index)
{
    const uint8 *rgb = tms_palette_rgb[index & 15];
    pal_spread[index] = spread5(rgb[0] >> 3, rgb[1] >> 3, rgb[2] >> 3);
}

/* ------------------------------------------------------------ picture ---- */

/* Picture modes; each has its own scaling and viewport. */
enum { MODE_SMS192, MODE_SMS224, MODE_GG, MODE_COUNT };
static const struct geom {
    uint16_t in_w, in_h;  /* source picture */
    uint8_t out_y, out_h; /* rows on the panel (always 160 wide) */
    uint8_t line_u, row_u; /* down: line i covers [i*line_u, +line_u), row r [r*row_u, +row_u) */
} geoms[MODE_COUNT] = {
    {256, 192, 4, 120, 5, 8},
    {256, 224, 0, 128, 4, 7},
    {160, 144, 0, 128, 8, 9},
};

/* Lines handed from core 0 (emulator) to core 1 (scaler), as packed colours. */
#define NLINES 8
static uint32_t ring_px[NLINES][256];
static uint8_t ring_y[NLINES], ring_mode[NLINES];
static volatile uint32_t nl_head, nl_tail;
static uint8_t frame_mode;

extern "C" void __not_in_flash_func(sms_render_line)(int line, const uint8_t *buffer)
{
    const geom &g = geoms[frame_mode];
    int y;
    if (frame_mode == MODE_GG)
        y = line - 24;
    else if (frame_mode == MODE_SMS224)
        y = line + 6; /* render.c moves a 224-line picture up 6 lines for HDMI */
    else
        y = line;
    if (y < 0 || y >= g.in_h)
        return;
    while (nl_head - nl_tail >= NLINES)
        tight_loop_contents();
    uint32_t *d = ring_px[nl_head % NLINES];
    if (buffer) {
        const uint8_t *s = buffer + (frame_mode == MODE_GG ? 48 : 0);
        for (unsigned x = 0; x < g.in_w; x++)
            d[x] = pal_spread[s[x] & 31];
    } else {
        memset(d, 0, g.in_w * 4);
    }
    ring_y[nl_head % NLINES] = (uint8_t)y;
    ring_mode[nl_head % NLINES] = frame_mode;
    __dmb();
    nl_head = nl_head + 1;
    __sev();
}

/* Across, 256 -> 160: output pixel j covers input [j*8/5, (j+1)*8/5);
 * weights in fifths, sum 8, so a field is at most 31*8 = 248; >> 2 makes
 * it ~2x the 5-bit value (<= 62). Game Gear (160 -> 160) doubles instead.
 * Down: a row adds up row_u line weights, so fields stay <= 62*9 = 558. */
#define FIELD_MASK62 0x03F0FC3Fu
#define FIELD_HALF4 0x00200802u /* 2 in each field: rounds the >> 2 */
static uint32_t acc[2][ST7735_WIDTH];

static void __not_in_flash_func(add_line)(const uint32_t *p, bool narrow, uint32_t *a, unsigned wa,
                                          uint32_t *b, unsigned wb)
{
    if (narrow) {
        for (unsigned j = 0; j < ST7735_WIDTH; j++) {
            uint32_t o = p[j] << 1;
            a[j] += o * wa;
            if (wb)
                b[j] += o * wb;
        }
        return;
    }
    for (unsigned g = 0; g < 32; g++, p += 8, a += 5, b += 5) {
        uint32_t o[5];
        o[0] = ((p[0] * 5 + p[1] * 3 + FIELD_HALF4) >> 2) & FIELD_MASK62;
        o[1] = ((p[1] * 2 + p[2] * 5 + p[3] + FIELD_HALF4) >> 2) & FIELD_MASK62;
        o[2] = (((p[3] + p[4]) * 4 + FIELD_HALF4) >> 2) & FIELD_MASK62;
        o[3] = ((p[4] + p[5] * 5 + p[6] * 2 + FIELD_HALF4) >> 2) & FIELD_MASK62;
        o[4] = ((p[6] * 3 + p[7] * 5 + FIELD_HALF4) >> 2) & FIELD_MASK62;
        for (unsigned t = 0; t < 5; t++) {
            a[t] += o[t] * wa;
            if (wb)
                b[t] += o[t] * wb;
        }
    }
}

static void __not_in_flash_func(emit_row)(unsigned row, uint32_t *a, unsigned row_u)
{
    uint16_t *out;
    while (!(out = st7735_line_try()))
        tight_loop_contents();
    /* fields are 2 * row_u times the 5-bit value */
    const uint32_t m5 = (65536 + row_u) / (2 * row_u);
    const uint32_t m6 = (65536 * 63 / 31 + row_u) / (2 * row_u);
    for (unsigned j = 0; j < ST7735_WIDTH; j++) {
        uint32_t v = a[j];
        uint32_t r = (((v >> 20) & 1023) * m5 + 0x8000) >> 16;
        uint32_t g = (((v >> 10) & 1023) * m6 + 0x8000) >> 16;
        uint32_t b = ((v & 1023) * m5 + 0x8000) >> 16;
        if (r > 31) r = 31;
        if (g > 63) g = 63;
        if (b > 31) b = 31;
        out[j] = (uint16_t)((r << 11) | (g << 5) | b);
        a[j] = 0;
    }
    st7735_line_commit(row);
}

static void __not_in_flash_func(core1_main)()
{
    st7735_stream_begin(); /* the panel's DMA interrupt runs here */
    unsigned cur = 0, shown_mode = MODE_COUNT;
    for (;;) {
        while (nl_tail == nl_head)
            __wfe();
        __dmb();
        unsigned slot = nl_tail % NLINES, i = ring_y[slot], mode = ring_mode[slot];
        const geom &g = geoms[mode];
        if (i == 0) {
            if (mode != shown_mode) {
                st7735_set_viewport(0, g.out_y, ST7735_WIDTH, g.out_h, 0);
                shown_mode = mode;
            }
            memset(acc, 0, sizeof(acc));
            cur = 0;
        }
        if (mode == shown_mode) {
            unsigned start = g.line_u * i, end = start + g.line_u, r0 = start / g.row_u;
            unsigned edge = g.row_u * (r0 + 1);
            unsigned w0 = end <= edge ? g.line_u : edge - start;
            add_line(ring_px[slot], g.in_w == ST7735_WIDTH, acc[cur], w0, acc[cur ^ 1], g.line_u - w0);
            if (end >= edge && r0 < g.out_h) {
                emit_row(r0, acc[cur], g.row_u);
                cur ^= 1;
            }
        }
        __dmb();
        nl_tail = nl_tail + 1;
    }
}

/* -------------------------------------------------------------- sound ---- */

static i2s_config_t i2s;
static int16_t snd_frame[2 * 1024];

static void sound_init()
{
    i2s = i2s_get_default_config();
    i2s.sample_freq = SMS_AUD_RATE;
    i2s.dma_trans_count = 1024;
    i2s_volume(&i2s, 0);
    i2s_init(&i2s);
}

/* After each frame: DC-block the PSG output and hand it to the DMA once the
 * previous frame's sound has played. This wait paces the emulation. */
static void __not_in_flash_func(sound_frame)()
{
    static int32_t prev_l, prev_r, dc_l, dc_r;
    int n = snd.bufsize < 1024 ? snd.bufsize : 1024;
    for (int i = 0; i < n; i++) {
        int32_t xl = snd.buffer[0][i], xr = snd.buffer[1][i];
        int32_t yl = xl - prev_l + dc_l - (dc_l >> 9);
        int32_t yr = xr - prev_r + dc_r - (dc_r >> 9);
        prev_l = xl;
        prev_r = xr;
        dc_l = yl;
        dc_r = yr;
        snd_frame[2 * i] = (int16_t)(yl > 32767 ? 32767 : yl < -32768 ? -32768 : yl);
        snd_frame[2 * i + 1] = (int16_t)(yr > 32767 ? 32767 : yr < -32768 ? -32768 : yr);
    }
    dma_channel_wait_for_finish_blocking(i2s.dma_channel);
    memcpy(i2s.dma_buf, snd_frame, n * 4);
    dma_channel_transfer_from_buffer_now(i2s.dma_channel, i2s.dma_buf, n);
}

/* ------------------------------------------------------------ buttons ---- */

static bool pressed(unsigned pin) { return !gpio_get(pin); }

static uint32_t quit_held;

/* Returns true when SELECT+START has been held for 2 s. */
static bool read_buttons()
{
    uint32_t pad = 0, sys = 0;
    if (pressed(PIN_UP)) pad |= INPUT_UP;
    if (pressed(PIN_DOWN)) pad |= INPUT_DOWN;
    if (pressed(PIN_LEFT)) pad |= INPUT_LEFT;
    if (pressed(PIN_RIGHT)) pad |= INPUT_RIGHT;
    /* sms.c reads INPUT_BUTTON2 as button 1 (bit 0x10) and INPUT_BUTTON1 as button 2 */
    if (pressed(PIN_B)) pad |= INPUT_BUTTON2;
    if (pressed(PIN_A)) pad |= INPUT_BUTTON1;
    bool sel = pressed(PIN_SELECT), start = pressed(PIN_START);
    if (start && !sel)
        sys |= IS_GG ? INPUT_START : INPUT_PAUSE;
    input.pad[0] = pad;
    input.pad[1] = 0;
    input.system = sys;
    quit_held = (sel && start) ? quit_held + 1 : 0;
    return quit_held >= 120;
}

/* ---------------------------------------------------- ROM and saves ---- */

static const uint8_t *rom_image = (const uint8_t *)SMS_ROM_ADDR;
static uint32_t rom_bytes;
static int rom_type = -1;
static bool sd_mounted;
static FATFS fs;
static char save_path[FF_MAX_LFN + 1], tmp_path[FF_MAX_LFN + 5];
static bool save_ok;
static uint32_t saved_hash, seen_hash;
static uint32_t changed_frame, first_change_frame, last_save_frame, frame;
static bool changed;

static uint32_t fnv(const uint8_t *p, uint32_t n)
{
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

static int type_of(const char *ext)
{
    if (!strcasecmp(ext, ".sms")) return TYPE_SMS;
    if (!strcasecmp(ext, ".gg")) return TYPE_GG;
    if (!strcasecmp(ext, ".sg")) return TYPE_SG;
    return -1;
}

/* Find the ROM's file on the card: a .sms/.gg/.sg file whose contents are
 * the same as the flash. Gives the size, the type and the save file name. */
static bool find_rom_file()
{
    static FILINFO fi;
    static uint8_t buf[4096];
    DIR dir;
    bool found = false;
    if (f_opendir(&dir, "/") != FR_OK)
        return false;
    while (!found && f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
        const char *dot = strrchr(fi.fname, '.');
        int type = dot ? type_of(dot) : -1;
        if ((fi.fattrib & AM_DIR) || type < 0 || fi.fsize < 1024 || fi.fsize > SMS_ROM_MAX)
            continue;
        FIL f;
        UINT n = 0;
        if (f_open(&f, fi.fname, FA_READ) != FR_OK)
            continue;
        /* Compare the whole file: regional versions and translations often
         * share their first and last bytes, and flash past a ROM still
         * holds the previous one. */
        bool same = true;
        for (uint32_t off = 0; same && off < fi.fsize; off += n) {
            uint32_t want = fi.fsize - off < sizeof(buf) ? fi.fsize - off : sizeof(buf);
            same = f_read(&f, buf, want, &n) == FR_OK && n == want && !memcmp(buf, rom_image + off, want);
        }
        f_close(&f);
        if (same) {
            rom_bytes = fi.fsize;
            rom_type = type;
            size_t base = dot - fi.fname;
            if (base + 9 > sizeof(save_path)) /* room for ".sav" and, in tmp_path, ".tmp" */
                base = sizeof(save_path) - 9;
            memcpy(save_path, fi.fname, base);
            strcpy(save_path + base, ".sav");
            found = true;
        }
    }
    f_closedir(&dir);
    return found;
}

/* No card: the "TMR SEGA" header at 0x7FF0 (or 0x3FF0, 0x1FF0) gives the
 * console (region nibble 5-7 = Game Gear) and the size. */
static bool rom_from_header()
{
    static const uint32_t at[] = {0x7ff0, 0x3ff0, 0x1ff0};
    static const uint32_t kb[16] = {256, 512, 1024, 0, 0, 0, 0, 0, 0, 0, 8, 16, 32, 48, 64, 128};
    for (uint32_t o : at) {
        const uint8_t *h = rom_image + o;
        if (memcmp(h, "TMR SEGA", 8))
            continue;
        unsigned region = h[15] >> 4, size = kb[h[15] & 15];
        rom_type = region >= 5 && region <= 7 ? TYPE_GG : TYPE_SMS;
        rom_bytes = (size ? size : 256) * 1024;
        if (rom_bytes > SMS_ROM_MAX)
            rom_bytes = SMS_ROM_MAX;
        return true;
    }
    return false;
}

/* Called by system_reset(). A save interrupted between writing the .tmp
 * file and renaming it is picked up from the .tmp file; if a save exists
 * but can't be read, saving stays off so it is never overwritten. */
extern "C" void system_load_sram(void)
{
    FIL f;
    UINT n = 0;
    save_ok = false;
    if (!sd_mounted || !save_path[0] || !sms.sram)
        return;
    const char *path = save_path;
    FRESULT fr = f_stat(save_path, nullptr);
    if (fr == FR_NO_FILE && f_stat(tmp_path, nullptr) == FR_OK) {
        path = tmp_path;
    } else if (fr == FR_NO_FILE) {
        save_ok = true;
        saved_hash = seen_hash = fnv(sms.sram, SRAM_BYTES);
        return;
    }
    if (f_open(&f, path, FA_READ) == FR_OK) {
        save_ok = f_read(&f, sms.sram, SRAM_BYTES, &n) == FR_OK;
        f_close(&f);
    }
    if (save_ok) {
        sms.save = 1;
        if (path == tmp_path)
            save_ok = f_rename(tmp_path, save_path) == FR_OK;
    }
    saved_hash = seen_hash = fnv(sms.sram, SRAM_BYTES);
    printf("save RAM <- %s: %s (%u bytes)\n", path, save_ok ? "ok" : "FAILED, saving off", n);
}

/* Write the battery RAM if it changed since the last write: to the .tmp
 * file, then replace the .sav with it. */
static void write_sram()
{
    FIL f;
    UINT n = 0;
    if (!sd_mounted || !save_ok || !sms.save || !sms.sram)
        return;
    uint32_t h = fnv(sms.sram, SRAM_BYTES);
    if (h == saved_hash)
        return;
    bool ok = false;
    if (f_open(&f, tmp_path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        ok = f_write(&f, sms.sram, SRAM_BYTES, &n) == FR_OK && n == SRAM_BYTES;
        ok = f_close(&f) == FR_OK && ok;
    }
    if (ok) {
        FRESULT fr = f_unlink(save_path);
        ok = (fr == FR_OK || fr == FR_NO_FILE) && f_rename(tmp_path, save_path) == FR_OK;
    }
    if (ok)
        saved_hash = h;
    printf("save RAM -> %s: %s\n", save_path, ok ? "ok" : "failed");
}

/* Battery RAM is written through the CPU's memory map, without a hook, so
 * look at it once a second: save once it has stopped changing, or after
 * 10 s of changes; at most every 5 s. */
static void autosave()
{
    if (!sms.save || frame % 60)
        return;
    uint32_t h = fnv(sms.sram, SRAM_BYTES);
    if (h != seen_hash) {
        if (!changed)
            first_change_frame = frame;
        changed = true;
        changed_frame = frame;
        seen_hash = h;
    }
    if (changed && frame - last_save_frame >= 300 &&
        (frame - changed_frame >= 60 || frame - first_change_frame >= 600)) {
        changed = false;
        last_save_frame = frame;
        write_sram();
    }
}

/* ------------------------------------------------------------- main ---- */

static void __attribute__((noreturn)) leave()
{
#ifdef HANDHELD_APP
    handheld_return_to_menu();
#else
    watchdog_reboot(0, 0, 0);
    for (;;)
        ;
#endif
}

static void __attribute__((noreturn)) show_error(const char *msg)
{
    printf("%s\n", msg);
    st7735_fill_rect(0, 0, ST7735_WIDTH, ST7735_HEIGHT, ST7735_RGB(128, 0, 0));
    for (;;) {
        if (pressed(PIN_SELECT) || pressed(PIN_START))
            leave();
        sleep_ms(20);
    }
}

int main()
{
    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(10);
    set_sys_clock_khz(SMS_SYS_KHZ, true);
    stdio_init_all();
    printf("SMS Plus ST7735\n");

    for (unsigned p = PIN_UP; p <= PIN_START; p++) {
        gpio_init(p);
        gpio_set_dir(p, GPIO_IN);
        gpio_pull_up(p);
    }
#ifdef HANDHELD_APP
    handheld_take_play_request(); /* the ROM is always in the same place */
#endif
    st7735_init(SMS_SPI_HZ);

    sd_mounted = f_mount(&fs, "", 1) == FR_OK;
    if (!(sd_mounted && find_rom_file()) && !rom_from_header())
        show_error("no Master System / Game Gear ROM in flash");
    if (!save_path[0])
        snprintf(save_path, sizeof(save_path), "SMS%08lX.SAV", (unsigned long)fnv(rom_image, rom_bytes));
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", save_path);
    printf("ROM: %lu bytes, %s; save file %s\n", (unsigned long)rom_bytes,
           rom_type == TYPE_GG ? "Game Gear" : rom_type == TYPE_SG ? "SG-1000" : "Master System", save_path);

    load_rom((uintptr_t)rom_image, (int)rom_bytes, rom_type);
    system_init(SMS_AUD_RATE);
    system_reset(); /* loads the battery RAM (system_load_sram) */

    sound_init();
    multicore_launch_core1(core1_main);

    for (;;) {
        bool quit = read_buttons();
        frame_mode = IS_GG ? MODE_GG : IS_224_MODE ? MODE_SMS224 : MODE_SMS192;
        sms_frame(0);
        sound_frame();
        frame++;
        autosave();
        if (quit)
            break;
    }
    write_sram(); /* only if it changed */
    leave();
}
