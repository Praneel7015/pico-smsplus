# SMS Plus on a Pico-GB handheld with a 1.8" ST7735

This branch adds a build of this Sega Master System / Game Gear / SG-1000
emulator for the [Pico-GB](https://github.com/YouMakeTech/Pico-GB) handheld
wiring with a 1.8" 128x160 ST7735 display module (the kind with a microSD
slot on the back). It goes with the Game Boy build and SD-card boot loader at
[Praneel7015/Pico-GB](https://github.com/Praneel7015/Pico-GB), the NES build
at [Praneel7015/PicoSystem_InfoNes](https://github.com/Praneel7015/PicoSystem_InfoNes)
and the Doom port at [Praneel7015/rp2040-doom](https://github.com/Praneel7015/rp2040-doom).

Written with the help of an AI assistant (Anthropic's Claude). Not yet tested
on real hardware: it was checked in a cycle-counted RP2040 emulator (see
"Testing").

Without `-DST7735=ON` this repository builds exactly as before.

## Download

Ready-made files are on the [releases page](https://github.com/Praneel7015/pico-smsplus/releases/latest):
`SMS.uf2` (for the SD boot loader) and `SMS-standalone.uf2`. The SD boot loader itself (`handheld_loader.uf2`) is in the
[Pico-GB release](https://github.com/Praneel7015/Pico-GB/releases/latest).

Every push is built by GitHub Actions (`.github/workflows/handheld.yml`), and a tag like `st7735-v1.0` publishes a release. To build the same files on a PC (arm-none-eabi-gcc and pico-sdk 2.1.1): `PICO_SDK_PATH=/path/to/pico-sdk .github/scripts/build-handheld.sh` puts them in `dist/`.

## What it does

* **Picture**, scaled by area averaging, nothing cropped:

  | Console | Picture | On the panel |
  |---|---|---|
  | Game Gear | 160x144 | 160x128 (9 lines to 8) |
  | Master System, SG-1000 | 256x192 | 160x120, 4-pixel bars above and below |
  | Master System, 224-line games | 256x224 | 160x128 |

  Core 0 runs the emulator; core 1 scales the lines and streams them to the
  panel by DMA.
* **Sound**: the PSG through the I2S amplifier on GP26 (DIN), GP27 (BCLK),
  GP28 (LRCLK) at 44.1 kHz. (The FM unit is only emulated on the RP2350.)
* **Saves**: a game with battery RAM gets `<ROM file name>.sav` on the SD
  card, next to the ROM. It is written a second after the battery RAM stops
  changing (checked once a second), or after 10 s if it keeps changing (at
  most every 5 s, and only when it changed), and when you quit. A save goes
  to `<name>.sav.tmp` first and then replaces the old file, so a power cut
  keeps a good copy; a save that can't be read is never overwritten.
* **ROMs** are in flash at 0x10080000 (1.5 MB of room on a 2 MB Pico). The
  emulator finds the ROM's file on the card by its contents, which gives the
  size and the console (`.sms`, `.gg`, `.sg`); without a card it uses the
  "TMR SEGA" header in the ROM.

## Controls

| Button | Master System | Game Gear |
|---|---|---|
| D-pad | D-pad | D-pad |
| B | button 1 | button 1 |
| A | button 2 | button 2 |
| START | Pause | Start |
| SELECT + START, hold 2 s | save, back to the boot loader's list | the same |

## Building

```bash
cmake -S . -B build-st -DST7735=ON -DPICO_BOARD=pico -DPICO_SDK_PATH=/path/to/pico-sdk
cmake --build build-st
```

| Target | For |
|---|---|
| `sms_st7735_loader` | the SD boot loader: copy `sms_st7735_loader.uf2` to the card as `SMS.uf2` |
| `sms_st7735` | flashing on its own; then flash a ROM to 0x10080000, e.g. `picotool load -v -t bin game.sms -o 0x10080000` |

Display settings are passed with
`-DST7735_DEFS="ST7735_MADCTL=0xA0;ST7735_INVERT=1"`: `ST7735_MADCTL=0xA0`
if the picture is upside down (the default, `0x60`, puts the module's SD slot
on top), set bit 0x08 (`0x68`, `0xA8`) if red and blue are swapped, `ST7735_INVERT=1` if the colours look like a negative,
`ST7735_XOFF=1;ST7735_YOFF=2` if there is a line of garbage on one edge.

## With the boot loader

1. Flash the boot loader once (`handheld_loader.uf2` from the Pico-GB repo).
2. Copy `SMS.uf2` and your `.sms`, `.gg` and `.sg` files to the root folder
   of the SD card.
3. Switch on, choose a game from the list, press A.

## Speed

The emulator runs the RP2040 at 250 MHz (1.2 V). The upstream README notes
that some games don't reach full speed on an RP2040; the Pico 2 (RP2350) is
faster but this build is for the RP2040 only so far.

## Testing

Run in the rp2040js emulator (both cores, cycle-counted) with models of the
ST7735 and of an SD card, using two small test ROMs written for it (a
Master System and a Game Gear one that draw 16 colour stripes and write to
battery RAM):

* both run at 60 fps; the Master System picture is 160x120 with bars, the
  Game Gear picture shows its 160-pixel window full-screen;
* the console type and the save file name come from the ROM's file on the
  card.

## Files

`st7735/` holds everything for this build:

* `main_st7735.cpp`, `st7735.cmake`: the front end (GPL-3.0-or-later, like
  this repository)
* `st7735.c/.h`, `sdcard.c`, `handheld_boot.h`, `handheld_app.cmake`: MIT,
  shared with the other handheld ports
* `fatfs/`: FatFs by ChaN (its own BSD-style licence, `fatfs/LICENSE.txt`)
* `i2s/`: I2S output from Pico-GB: `i2s.c`/`i2s.h` by Vincent Mistler (MIT), `audio_i2s.pio` by Raspberry Pi (BSD-3-Clause)

The emulator core in `smsplus/` is unchanged.

## Credits

SMS Plus by Charles MacDonald; the Pico port, which this is a fork of, by
Frank Hoedemakers (see `README.md`). Pico-GB by YouMakeTech.
