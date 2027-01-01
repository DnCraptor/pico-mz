# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
#set(PICO_PLATFORM "rp2040" CACHE STRING "Chip type")
set(PICO_PLATFORM "rp2350" CACHE STRING "Chip type")
set(PICO_BOARD "murmulator" CACHE STRING "Board type")
#set(PICO_BOARD "murmulator2" CACHE STRING "Board type")
#set(PICO_BOARD "olimex-pico-pc" CACHE STRING "Board type")
#set(PICO_BOARD "pimoroni-pico-dv" CACHE STRING "Board type")
#set(PICO_BOARD "waveshare_rp2040_pizero" CACHE STRING "Board type")
#set(PICO_BOARD "waveshare_rp2350_pizero" CACHE STRING "Board type")

#set(m1p2-launcher ON)

# Видеовыход: HDMI по умолчанию, -DVGA_DRV=ON либо -DSOFTTV=ON (композит;
# PAL, с -DTV_NTSC=ON — NTSC). VGA и композит выводит резисторный ЦАП, он есть
# только на Murmulator 1 и 2.
option(VGA_DRV "VGA 640x480@60 through the resistor DAC" OFF)
option(SOFTTV "Software composite video through the VGA DAC" OFF)
option(TV_NTSC "NTSC instead of PAL for SOFTTV" OFF)
# HDMI со звуком на блоке HSTX. Он выведен только на GP12-GP19, где HDMI есть у
# Murmulator 2.0 и Olimex PICO-PC.
option(HDMI_HSTX "HDMI with audio by the HSTX block of RP2350" OFF)
IF(HDMI_HSTX AND (VGA_DRV OR SOFTTV))
    message(FATAL_ERROR "HDMI_HSTX excludes VGA_DRV and SOFTTV")
ENDIF()
IF(HDMI_HSTX AND NOT PICO_BOARD MATCHES "^(murmulator2|olimex-pico-pc)$")
    message(FATAL_ERROR "${PICO_BOARD}: HDMI is not on the HSTX pins GPIO12-19")
ENDIF()
IF(VGA_DRV AND SOFTTV)
    message(FATAL_ERROR "VGA_DRV and SOFTTV are mutually exclusive")
ENDIF()
IF(TV_NTSC AND NOT SOFTTV)
    message(FATAL_ERROR "TV_NTSC requires SOFTTV")
ENDIF()
IF((VGA_DRV OR SOFTTV) AND NOT PICO_BOARD MATCHES "^murmulator2?$")
    message(FATAL_ERROR "${PICO_BOARD}: only HDMI output is available")
ENDIF()
IF(VGA_DRV OR SOFTTV OR HDMI_HSTX)
    set(HDMI_DVI OFF)
ELSE()
    set(HDMI_DVI ON)
ENDIF()

#задаётся видеовыходом, см. ниже
#set(CPU_MHZ 366)
#set(CPU_MHZ 372)
#set(CPU_MHZ 378)
set(CPU_MHZ 400)
#set(CPU_MHZ 440)
#set(CPU_MHZ 444)
#set(CPU_MHZ 456)
#set(CPU_MHZ 460)
#set(CPU_MHZ 512)
#set(CPU_MHZ 500)
#set(CPU_MHZ 520)

set (PORT_VERSION "0.1.10")

# MZ-2000: 640x480@60 is the default; 800x600 is retained for A/B tests.
option(MZ_HDMI_640 "Use 640x480 HDMI instead of 800x600" ON)
# Дешёвый USB-захват теряет HDMI со звуком, поэтому по умолчанию чистый DVI.
option(MZ_HDMI_AUDIO "HDMI audio/data islands; cheap USB capture may drop the picture" OFF)
IF(HDMI_DVI)
    IF(MZ_HDMI_640)
        SET(CPU_MHZ 252)
    ELSE()
        SET(CPU_MHZ 400)
    ENDIF()
    message(STATUS ">>> HDMI_DVI: CPU_MHZ=${CPU_MHZ}")
ENDIF()
# VGA: делитель PIO ровно 10; HSTX: 252 / 2 = 126 МГц. Композит: частоты, при которых делитель даёт
# четыре отсчёта на период поднесущей точнее 2 ppm (NTSC — ровно 22).
IF(VGA_DRV OR HDMI_HSTX)
    SET(CPU_MHZ 252)
ELSEIF(SOFTTV AND TV_NTSC)
    SET(CPU_MHZ 315)
ELSEIF(SOFTTV)
    SET(CPU_MHZ 324)
ENDIF()
# TODO: 2040
IF(RGB_TV)
    IF(NOT CPU_MHZ EQUAL 448)
        message(STATUS ">>> RGB_TV: CPU_MHZ принудительно 448 (было ${CPU_MHZ})")
    ENDIF()
    SET(CPU_MHZ 448)
ENDIF()


set(KBDUSB ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

SET(PROJECT_NAME mz)
set(FLASH_SIZE 4096)
set(BUILD_NAME "${PROJECT_NAME}")

set(OUTPUT_DIR "${CMAKE_SOURCE_DIR}/bin/${CMAKE_BUILD_TYPE}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${OUTPUT_DIR}")

project(mz C CXX ASM)

message(STATUS ">>> PICO_PLATFORM=${PICO_PLATFORM}")
message(STATUS ">>> PICO_BOARD=${PICO_BOARD}")
message(STATUS ">>> PICO_BOARD_HEADER_DIRS=${PICO_BOARD_HEADER_DIRS}")

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

add_subdirectory(drivers/audio)
add_subdirectory(drivers/picomp3lib)
add_subdirectory(drivers/nespad)
add_subdirectory(drivers/fatfs)
add_subdirectory(drivers/sdcard)
add_subdirectory(drivers/vga-nextgen)
add_subdirectory(drivers/hdmi-hstx)
add_subdirectory(drivers/st7789)
add_subdirectory(drivers/hdmi)
add_subdirectory(drivers/tv)
add_subdirectory(drivers/tv-software)
add_subdirectory(drivers/graphics)
IF(HDMI_DVI)
    # libdvi берётся из PICO-BK: скопировать drivers/libdvi в дерево,
    # убрав из его CMakeLists строку с bk.c (это склейка под БК-0010)
    add_subdirectory(drivers/libdvi)
    add_subdirectory(drivers/hdmi-dvi)
ENDIF()
add_subdirectory(drivers/psram)

#target_compile_definitions(${PROJECT_NAME} PRIVATE VGA)

# The retained Korvet Main.cpp still depends on the absent Emu80 PAL and is
# not part of this target.
if(NOT PICO_PLATFORM MATCHES "^rp2350" OR RGB_TV OR TFT OR HDMI OR NOT KBDUSB)
    message(FATAL_ERROR "RP2350, KBDUSB and HDMI_DVI, HDMI_HSTX, VGA_DRV or SOFTTV are required")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/MzZ80.cmake")

set(SRC
    src/pico/MzBoot.cpp
    src/mz2000/Machine.cpp
    src/pico/MzRoms.S
)

# Встроенные IPL и CGROM; файлы в /mz на карте имеют приоритет.
set(MZ_ROM_DIR "${CMAKE_CURRENT_LIST_DIR}/sdcard/MZ")
set_source_files_properties(src/pico/MzRoms.S PROPERTIES
    COMPILE_DEFINITIONS "MZ_IPL_ROM=\"${MZ_ROM_DIR}/ipl.rom\";MZ_CGROM_ROM=\"${MZ_ROM_DIR}/cgrom.rom\""
    OBJECT_DEPENDS "${MZ_ROM_DIR}/ipl.rom;${MZ_ROM_DIR}/cgrom.rom"
)

add_executable(${PROJECT_NAME} ${SRC})
mz_add_z80(${PROJECT_NAME} "${CMAKE_CURRENT_LIST_DIR}/src/mz2000")

# pull in common dependencies
target_link_libraries(${PROJECT_NAME} PRIVATE
    psram
    audio
    graphics
    picomp3lib
    
    nespad
    sdcard
    fatfs
    
    pico_runtime
    pico_stdlib
    pico_multicore
    hardware_dma
    hardware_pio
    hardware_i2c
    hardware_interp
    hardware_timer
    hardware_clocks
    hardware_pwm
    hardware_flash
    hardware_exception
    stdc++
    
    tinyusb_host tinyusb_board
)

target_include_directories(${PROJECT_NAME} PRIVATE
        src
)

if (PICO_CYW43_SUPPORTED)
    target_link_libraries(${PROJECT_NAME} pico_cyw43_arch_none)
endif()

pico_enable_stdio_uart(${PROJECT_NAME} 0)
pico_enable_stdio_usb(${PROJECT_NAME} 0)

# create map/bin/hex file etc.
pico_add_extra_outputs(${PROJECT_NAME})

# add url via pico_set_program_url
if (m1p2-launcher)
    pico_set_linker_script(${PROJECT_NAME} "${CMAKE_SOURCE_DIR}/memmap.ld")
endif()
target_link_options(${PROJECT_NAME} PRIVATE -Xlinker --print-memory-usage --data-sections)
target_compile_definitions(${PROJECT_NAME} PRIVATE FLASH_SIZE=${FLASH_SIZE})

# performance:
target_compile_options(${PROJECT_NAME} PRIVATE
    -O3 -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>
)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--gc-sections)

include(CheckIPOSupported)
check_ipo_supported(RESULT IPO_SUPPORTED OUTPUT IPO_ERROR LANGUAGES C CXX)
if (IPO_SUPPORTED)
    set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)

    # pico_stdio provides the __wrap_printf/__wrap_puts/__wrap_putchar/
    # __wrap_getchar symbols used by Pico SDK linker options.  GCC 14 LTO can
    # lose those plugin-defined wrapper symbols during ltrans, producing both
    # undefined and duplicate definitions.  Keep only this SDK translation
    # unit outside LTO; the emulator and all hot paths remain LTO-enabled.
    set_source_files_properties(
        "${PICO_SDK_PATH}/src/rp2_common/pico_stdio/stdio.c"
        PROPERTIES COMPILE_OPTIONS "-fno-lto"
    )
else()
    message(WARNING "IPO/LTO is not supported: ${IPO_ERROR}")
endif()

IF(KBDUSB)
    add_subdirectory(drivers/ps2kbd)
    target_link_libraries(${PROJECT_NAME} PRIVATE ps2kbd)
    target_compile_definitions(${PROJECT_NAME} PRIVATE KBDUSB)
ELSE()
    add_subdirectory(drivers/ps2)
    target_link_libraries(${PROJECT_NAME} PRIVATE ps2)
    target_compile_definitions(${PROJECT_NAME} PRIVATE KBDPS2)
ENDIF()

add_subdirectory(drivers/hway)
target_link_libraries(${PROJECT_NAME} PRIVATE hway)
target_compile_definitions(${PROJECT_NAME} PRIVATE HWAY)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    PORT_VERSION="${PORT_VERSION}"
    CPU_MHZ=${CPU_MHZ}
    USE_NESPAD=1
)

if(${PICO_PLATFORM} MATCHES "rp2040")
    pico_define_boot_stage2(slower_boot2 ${PICO_DEFAULT_BOOT_STAGE2_FILE})
    target_compile_definitions(slower_boot2 PRIVATE PICO_FLASH_SPI_CLKDIV=4)
    pico_set_boot_stage2(${PROJECT_NAME} slower_boot2)
    if(${PICO_BOARD} MATCHES "murmulator2")
        SET(BUILD_NAME "m2p1-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "olimex-pico-pc")
        SET(BUILD_NAME "PCp1-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "pimoroni-pico-dv")
        SET(BUILD_NAME "DVp1-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "waveshare_rp2040_pizero")
        SET(BUILD_NAME "z0p1-${PROJECT_NAME}-${CPU_MHZ}")
    else()
        SET(BUILD_NAME "m1p1-${PROJECT_NAME}-${CPU_MHZ}")
    endif()
else()
    if(${PICO_BOARD} MATCHES "murmulator2")
        SET(BUILD_NAME "m2p2-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "olimex-pico-pc")
        SET(BUILD_NAME "PCp2-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "pimoroni-pico-dv")
        SET(BUILD_NAME "DVp2-${PROJECT_NAME}-${CPU_MHZ}")
    elseif(${PICO_BOARD} MATCHES "waveshare_rp2350_pizero")
        SET(BUILD_NAME "z0p2-${PROJECT_NAME}-${CPU_MHZ}")
    else()
        SET(BUILD_NAME "m1p2-${PROJECT_NAME}-${CPU_MHZ}")
    endif()
endif()


# Звук. Одна прошивка обслуживает и PWM-плату, и I2S-плату: тип выхода
# определяется электрической прозвонкой выводов при старте (см. startAudio()
# в src/pico/MzAudio.h), если плата не задаёт AUDIO_FORCE_PWM/I2S.
# AUDIO_PWM определять НЕЛЬЗЯ — иначе в драйвере audio включается ветка
# AUDIO_PWM_PIN и i2s_init() не настраивает PIO.
IF(CS4334)
    target_compile_definitions(${PROJECT_NAME} PRIVATE I2S_CS4334)
    SET(BUILD_NAME "${BUILD_NAME}-CS4334")
ENDIF()
# Olimex RP2040-PICO-PC: PWM является единственным допустимым звуковым
# выходом (I2S на этой плате не разведён). Аппаратный DVI clock на PIO,
# поэтому PWM-каналы GP27/GP28 свободны для звука.
IF(${PICO_BOARD} MATCHES "olimex-pico-pc")
    SET(AUDIO_FORCE_PWM ON)
ENDIF()
# Pimoroni Pico DV Demo Base: ЦАП PCM5100A распаян на плате (GP26/27/28),
# другого звукового выхода нет. Прозвонка рассчитана на съёмные модули
# Murmulator и здесь только мешает — фиксируем I2S.
IF(${PICO_BOARD} MATCHES "pimoroni-pico-dv")
    SET(AUDIO_FORCE_I2S ON)
ENDIF()

# Принудительный выбор звука попадает в имя файла суффиксом после видео:
# <board>-mz-<mhz>-HDMI-DVI[-PWM|-I2S]-<version>.uf2
SET(MZ_AUDIO_SUFFIX "")
IF(AUDIO_FORCE_PWM)
    target_compile_definitions(${PROJECT_NAME} PRIVATE AUDIO_FORCE_PWM)
    SET(MZ_AUDIO_SUFFIX "-PWM")
ELSEIF(AUDIO_FORCE_I2S)
    target_compile_definitions(${PROJECT_NAME} PRIVATE AUDIO_FORCE_I2S)
    SET(MZ_AUDIO_SUFFIX "-I2S")
ENDIF()

IF(TFT)
    target_link_libraries(${PROJECT_NAME} PRIVATE st7789)
    target_compile_definitions(${PROJECT_NAME} PRIVATE TFT)
    IF(ILI9341)
        SET(BUILD_NAME "${BUILD_NAME}-ILI9341-${PORT_VERSION}")
        target_compile_definitions(${PROJECT_NAME} PRIVATE ILI9341)
    ELSE()
        SET(BUILD_NAME "${BUILD_NAME}-ST7789-${PORT_VERSION}")
    ENDIF()
ELSEIF(HDMI)
    target_link_libraries(${PROJECT_NAME} PRIVATE hdmi)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HDMI)
    SET(BUILD_NAME "${BUILD_NAME}-HDMI-${PORT_VERSION}")
ELSEIF(RGB_TV)
    target_compile_definitions(${PROJECT_NAME} PRIVATE RGB_TV)
    target_link_libraries(${PROJECT_NAME} PRIVATE tv)
    SET(BUILD_NAME "${BUILD_NAME}-TV-RGB-${PORT_VERSION}")
ELSEIF(HDMI_DVI)
    # VESA DMT 800x600@72: пиксельная 50.0 МГц ровно, битовая 500 МГц,
    # делитель PIO единичный.
    #
    # Конфигурация выводов берётся по плате: у murmulator 1.x разъём HDMI
    # начинается с GPIO 6 (данные 8/10/12, такт 6), у murmulator 2.0 —
    # с GPIO 12 (данные 14/16/18, такт 12). Обе таблицы есть в libdvi,
    # в common_dvi_pin_configs.h.
    IF(${PICO_BOARD} MATCHES "murmulator2")
        SET(DVI_PIN_CFG murmulator2_cfg)
    ELSEIF(${PICO_BOARD} MATCHES "olimex-pico-pc")
        SET(DVI_PIN_CFG Olimex_RP2040_PICO_PC_cfg)
    ELSEIF(${PICO_BOARD} MATCHES "pimoroni-pico-dv")
        # Pimoroni Pico DV Demo Base: разводка совпадает с murmulator 1.x
        # (такт 6, данные 8/10/12), но берём именно её собственную таблицу.
        SET(DVI_PIN_CFG pimoroni_demo_hdmi_cfg)
    ELSEIF(${PICO_BOARD} MATCHES "waveshare_rp2040_pizero")
        SET(DVI_PIN_CFG waveshare_rp2040_pizero_hdmi_cfg)
    ELSEIF(${PICO_BOARD} MATCHES "waveshare_rp2350_pizero")
        SET(DVI_PIN_CFG waveshare_rp2350_pizero_hdmi_cfg)
    ELSE()
        SET(DVI_PIN_CFG murmulator_cfg)
    ENDIF()
    message(STATUS ">>> DVI_DEFAULT_SERIAL_CONFIG=${DVI_PIN_CFG}")
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        HDMI_DVI
        DVI_DEFAULT_SERIAL_CONFIG=${DVI_PIN_CFG}
        DVI_N_TMDS_BUFFERS=4
        $<$<BOOL:${MZ_HDMI_640}>:MZ_HDMI_640=1>
        $<$<BOOL:${MZ_HDMI_AUDIO}>:MZ_HDMI_AUDIO=1>
    )
    IF(${PICO_BOARD} MATCHES "olimex-pico-pc")
        # Такт HDMI (GPIO12/13) — от PIO, а не от ШИМ: блок ШИМ 6 этих
        # выводов нужен левому каналу звука (GPIO28).
        target_compile_definitions(${PROJECT_NAME} PRIVATE DVI_USE_PIO_CLOCK)
    ENDIF()
    target_link_libraries(${PROJECT_NAME} PRIVATE hdmi-dvi)
    SET(BUILD_NAME "${BUILD_NAME}-HDMI-DVI${MZ_AUDIO_SUFFIX}")
    IF(MZ_HDMI_AUDIO)
        SET(BUILD_NAME "${BUILD_NAME}-HDMI-AUDIO")
    ENDIF()
    SET(BUILD_NAME "${BUILD_NAME}-${PORT_VERSION}")
ELSEIF(HDMI_HSTX)
    # Выводы каналов 0, 1, 2 от GP12, по цифре на канал начиная с младшей.
    IF(${PICO_BOARD} MATCHES "olimex-pico-pc")
        SET(HSTX_LANE_PINS 0x462u)
    ELSE()
        SET(HSTX_LANE_PINS 0x642u)
    ENDIF()
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        HDMI_HSTX
        HSTX_LANE_PINS=${HSTX_LANE_PINS}
        MZ_HDMI_AUDIO=1
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE hdmi-hstx)
    SET(BUILD_NAME "${BUILD_NAME}-HDMI-HSTX${MZ_AUDIO_SUFFIX}-${PORT_VERSION}")
ELSEIF(SOFTTV)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SOFTTV)
    target_link_libraries(${PROJECT_NAME} PRIVATE tv-software)
    # По умолчанию PAL: Вектор-06Ц выдаёт именно его, и кадровый буфер
    # эмулятора повторяет ту же развёртку. NTSC — по отдельному ключу.
    IF(TV_NTSC)
        target_compile_definitions(${PROJECT_NAME} PRIVATE TV_NTSC)
        SET(BUILD_NAME "${BUILD_NAME}-TV-SOFT-NTSC-${PORT_VERSION}")
    ELSE()
        SET(BUILD_NAME "${BUILD_NAME}-TV-SOFT-PAL-${PORT_VERSION}")
    ENDIF()
ELSE()
    target_compile_definitions(${PROJECT_NAME} PRIVATE VGA_DRV)
    target_link_libraries(${PROJECT_NAME} PRIVATE vga-nextgen)
    SET(BUILD_NAME "${BUILD_NAME}-VGA-${PORT_VERSION}")
ENDIF()

if(${PICO_BOARD} MATCHES "waveshare_rp2350_pizero")
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for RP2350-PiZero")
elseif(${PICO_BOARD} MATCHES "waveshare_rp2040_pizero")
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for RP2040-PiZero")
elseif(${PICO_BOARD} MATCHES "olimex-pico-pc")
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for Olimex RP2040-PICO-PC")
elseif(${PICO_BOARD} MATCHES "pimoroni-pico-dv")
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for Pimoroni Pico DV Demo Base")
elseif(${PICO_BOARD} MATCHES "murmulator2")
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for MURMULATOR 2.0")
else()
    pico_set_program_name(${PROJECT_NAME} "Sharp MZ-2000 for MURMULATOR 1.x")
endif()
pico_set_program_version(${PROJECT_NAME} "${PORT_VERSION}")

set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "${BUILD_NAME}")
