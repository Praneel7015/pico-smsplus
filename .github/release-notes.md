Master System / Game Gear / SG-1000 for the Pico-GB handheld with a 1.8" ST7735 display, sound on the I2S amplifier, games from the SD card.

| File | What it is |
|---|---|
| `SMS.uf2` | for the SD-card boot loader: copy it to the SD card with your `.sms`, `.gg`, `.sg` ROMs |
| `SMS-standalone.uf2` | on its own, without the boot loader: flash it with BOOTSEL, then the game at 0x10080000 (see the README) |

**Getting started (SD card):**
1. Flash `handheld_loader.uf2` from the [Pico-GB release](https://github.com/Praneel7015/Pico-GB/releases/latest) once: hold BOOTSEL, plug in USB, drop the file on the RPI-RP2 drive.
2. Copy `SMS.uf2` and your games to the root folder of a FAT32 SD card.
3. Switch on while holding SELECT, choose a game, press A.

Controls, saves and building it yourself: [README-st7735.md](https://github.com/Praneel7015/pico-smsplus/blob/st7735/README-st7735.md) (`.github/scripts/build-handheld.sh` does exactly what this release did). Licence: GPL-3.0, like upstream.

No games are included: bring your own.

Built by GitHub Actions from this tag. Tested on an RP2040 emulator with a model of the display; not yet on real hardware, so please report problems in the issues. Written with the help of an AI assistant (Anthropic's Claude).
