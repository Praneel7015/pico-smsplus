Master System / Game Gear / SG-1000 for the Pico-GB handheld with a 1.8" ST7735 display, sound on the I2S amplifier, games from the SD card.

**New in this release:** the picture is the right way up with the display module's SD slot on top, colours are in RGB order (on BGR panels yellow shows as cyan: build with `ST7735_MADCTL=0x68`), and the boot loader shows its game list at every power-on (no more holding SELECT).

| File | What it is |
|---|---|
| `SMS.uf2` | for the SD-card boot loader: copy it to the SD card with your `.sms`, `.gg`, `.sg` ROMs |
| `SMS-standalone.uf2` | on its own, without the boot loader: flash it with BOOTSEL, then the game at 0x10080000 (see the README) |

**Getting started (SD card):**
1. Flash `handheld_loader.uf2` from the [Pico-GB release](https://github.com/Praneel7015/Pico-GB/releases/latest) once: hold BOOTSEL, plug in USB, drop the file on the RPI-RP2 drive.
2. Copy `SMS.uf2` and your games to the root folder of a FAT32 SD card.
3. Switch on, choose a game from the list, press A.

Controls, saves and building it yourself: [README-st7735.md](https://github.com/Praneel7015/pico-smsplus/blob/st7735/README-st7735.md) (`.github/scripts/build-handheld.sh` does exactly what this release did). Licence: GPL-3.0, like upstream.

No games are included: bring your own.

Built by GitHub Actions from this tag. The display driver and boot loader are shared with the Game Boy and Doom builds, which were tested on real hardware (a Raspberry Pi Pico on a breadboard with the red 1.8" ST7735 module (microSD slot on the back) and a 2 GB card); this emulator itself was tested on an RP2040 emulator with a model of the display, not yet on that hardware. Please report problems in the issues. Written with the help of an AI assistant (Anthropic's Claude).
