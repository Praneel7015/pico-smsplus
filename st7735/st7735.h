/*
 * Minimal ST7735 1.8" 128x160 driver for RP2040 handheld ports (landscape
 * 160x128), with a DMA line ring for streaming a picture.
 *
 * Copyright (c) 2026 Praneel7015. MIT License.
 * Written with the help of an AI assistant (Anthropic's Claude).
 * Derived from mk_st7735.c in github.com/Praneel7015/Pico-GB.
 */
#ifndef ST7735_H
#define ST7735_H

#include <stdbool.h>
#include <stdint.h>

#ifndef ST7735_DMA_IRQ
#define ST7735_DMA_IRQ 0 /* DMA_IRQ_0 or 1 */
#endif

#define ST7735_WIDTH  160u
#define ST7735_HEIGHT 128u

#define ST7735_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

/* Reset and initialise the panel, clear it to black, backlight on.
 * spi_hz is the wanted SPI clock; the divider is computed from clk_peri. */
void st7735_init(uint32_t spi_hz);

/* Fill a rectangle (blocking; waits for the line ring to drain first). */
void st7735_fill_rect(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t color);

/* Set where streamed lines go; the rest of the panel is filled with
 * bar_color. Waits for the ring to drain. */
void st7735_set_viewport(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t bar_color);

/* Streaming. Call on the core that will take the DMA interrupt:
 * st7735_stream_begin() once, then per line st7735_line_try() for a free
 * buffer of viewport-width pixels (NULL if the ring is full) and
 * st7735_line_commit(row) with its row inside the viewport. */
void st7735_stream_begin(void);
uint16_t *st7735_line_try(void);
void st7735_line_commit(unsigned row);

/* Called from the DMA interrupt each time a line has been sent and its
 * buffer is free again. Weak: override it to wake a producer. */
void st7735_line_sent(void);

#endif
