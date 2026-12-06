# SMS Plus for the Pico-GB handheld with a 1.8" ST7735 display.
# Copyright (c) 2026 Praneel7015. GPL-3.0-or-later. Written with the help of
# an AI assistant (Anthropic's Claude).
#
#   cmake -S . -B build-st -DST7735=ON -DPICO_BOARD=pico -DPICO_SDK_PATH=...
#
# Targets:
#   sms_st7735         flashed on its own; the ROM goes to SMS_ROM_ADDR
#   sms_st7735_loader  for the SD boot loader (put it on the card as SMS.uf2)

if (NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if (NOT PICO_BOARD)
    set(PICO_BOARD pico)
endif()
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(sms_st7735 C CXX ASM)
pico_sdk_init()

set(ST ${CMAKE_CURRENT_LIST_DIR})
set(SMS_ROM_ADDR 0x10080000 CACHE STRING "Flash address of the ROM")
set(ST7735_DEFS "" CACHE STRING "Display tuning, e.g. ST7735_MADCTL=0x68")

include(${ST}/handheld_app.cmake)
file(GLOB SMS_CORE ${ST}/../smsplus/*.c ${ST}/../smsplus/emu2413/*.c)

function(sms_st7735 TARGET)
    add_executable(${TARGET}
        ${ST}/main_st7735.cpp
        ${ST}/st7735.c
        ${ST}/sdcard.c
        ${ST}/fatfs/ff.c
        ${ST}/fatfs/ffunicode.c
        ${ST}/i2s/i2s.c
        ${SMS_CORE}
    )
    pico_generate_pio_header(${TARGET} ${ST}/i2s/audio_i2s.pio)
    target_include_directories(${TARGET} PRIVATE
        ${ST} ${ST}/fatfs ${ST}/i2s ${ST}/../smsplus)
    target_compile_definitions(${TARGET} PRIVATE
        NDEBUG MB_SMS LSB_FIRST=0
        SMS_ROM_ADDR=${SMS_ROM_ADDR}
        ST7735_DMA_IRQ=1
        ${ST7735_DEFS})
    target_compile_options(${TARGET} PRIVATE -O2 -Wno-unused-variable -Wno-unused-function)
    target_link_libraries(${TARGET} PRIVATE
        pico_stdlib pico_multicore
        hardware_dma hardware_pio hardware_spi hardware_clocks hardware_vreg
        hardware_flash hardware_watchdog)
    pico_enable_stdio_uart(${TARGET} 1)
    pico_enable_stdio_usb(${TARGET} 0)
    pico_add_extra_outputs(${TARGET})
endfunction()

sms_st7735(sms_st7735)

sms_st7735(sms_st7735_loader)
target_compile_definitions(sms_st7735_loader PRIVATE HANDHELD_APP)
handheld_app(sms_st7735_loader DATA_START ${SMS_ROM_ADDR})
