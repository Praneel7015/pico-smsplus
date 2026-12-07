/*
 * Pico handheld boot loader: flash layout and the app side of the protocol.
 *
 * Copyright (c) 2026 Praneel7015. MIT License (the full text is in st7735.c
 * in this folder; this repository as a whole is GPL-3).
 * Written with the help of an AI assistant (Anthropic's Claude).
 *
 *   0x10000000  +--------------------------+
 *               | boot2 + boot loader      |  HH_LOADER_SIZE (16 KiB)
 *   0x10004000  +--------------------------+  HH_APP_BASE
 *               | app: vector table first, |
 *               | no boot2 of its own      |
 *               | (+ its data, e.g. a WAD) |
 *               +--------------------------+  end of flash
 *
 * The loader flashes .uf2 files from the SD card into the app area, keeps
 * itself intact, and starts the app. An app is linked to HH_APP_BASE with
 * cmake/handheld_app.cmake. Include this header in an app to send it back to
 * the loader menu.
 */
#ifndef HANDHELD_BOOT_H
#define HANDHELD_BOOT_H

#include <stdbool.h>
#include <stdint.h>

#define HH_FLASH_BASE   0x10000000u
#define HH_LOADER_SIZE  (16u * 1024u)
#define HH_APP_BASE     (HH_FLASH_BASE + HH_LOADER_SIZE)

/* Watchdog scratch registers 0 and 1 carry a request across a reboot.
 * (The SDK's watchdog_reboot() uses 4..7.) */
#define HH_REQ_MENU     0x554e454du  /* "MENU": show the loader menu */
#define HH_REQ_BOOT     0x544f4f42u  /* "BOOT": start the app, no menu */

/* Scratch registers 2 and 3 carry a request from the loader to the app;
 * the loader passes them through untouched. */
#define HH_APP_PLAY     0x59414c50u  /* "PLAY": the loader put a game ROM in
                                      * the app's flash area (Game Boy: at
                                      * 1 MiB); start it without a menu */

#ifndef HH_NO_APP_HELPERS
#include "hardware/watchdog.h"
#include "hardware/structs/watchdog.h"

/* Reboot into the loader menu (from an app). */
static inline void __attribute__((noreturn)) handheld_return_to_menu(void)
{
    watchdog_hw->scratch[0] = HH_REQ_MENU;
    watchdog_hw->scratch[1] = ~HH_REQ_MENU;
    watchdog_reboot(0, 0, 0);
    for (;;)
        ;
}

/* True once if the loader asked this app to start the game it put in
 * flash (and clears the request). */
static inline bool handheld_take_play_request(void)
{
    bool play = watchdog_hw->scratch[2] == HH_APP_PLAY &&
                watchdog_hw->scratch[3] == ~HH_APP_PLAY;
    watchdog_hw->scratch[2] = watchdog_hw->scratch[3] = 0;
    return play;
}
#endif

#endif
