#!/usr/bin/env bash
# Builds the release files into $1 (default dist/). Needs PICO_SDK_PATH and
# arm-none-eabi-gcc on the PATH; used by .github/workflows/handheld.yml and
# works the same on a PC.
set -euo pipefail
out=$(realpath -m "${1:-dist}")
b=build-ci
mkdir -p "$out"
gen=(); command -v ninja >/dev/null && gen=(-G Ninja)

cmake -S . -B $b "${gen[@]}" -DPICO_BOARD=pico -DCMAKE_BUILD_TYPE=Release -DST7735=ON
cmake --build $b --target sms_st7735_loader sms_st7735
cp $b/sms_st7735_loader.uf2 "$out/SMS.uf2"            # for the SD boot loader
cp $b/sms_st7735.uf2 "$out/SMS-standalone.uf2"        # flashed on its own
ls -l "$out"
