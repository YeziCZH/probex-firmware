# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
cmake_minimum_required(VERSION 3.13)

set(UF2_BOOT_BOARD "probex_ob" CACHE STRING "Board port for uf2_boot")
set_property(CACHE UF2_BOOT_BOARD PROPERTY STRINGS akalink_lite probex_ob hpm5301evklite hpm5300evk)
if(UF2_BOOT_BOARD MATCHES "^(akalink_lite|probex_ob)$")
    set(board_port "${CMAKE_CURRENT_SOURCE_DIR}/boards/${UF2_BOOT_BOARD}")
elseif(UF2_BOOT_BOARD MATCHES "^(hpm5301evklite|hpm5300evk)$")
    set(board_port "${CMAKE_CURRENT_SOURCE_DIR}/boards/evk")
else()
    message(FATAL_ERROR "Unsupported UF2_BOOT_BOARD: ${UF2_BOOT_BOARD}")
endif()
include("${board_port}/board.cmake")
include(../cmake/uf2_layout.cmake)
set(uf2_app_offset "${probex_uf2_offset_${UF2_BOOT_BOARD}}")
if(NOT uf2_app_offset)
    message(FATAL_ERROR "Missing UF2 flash layout for ${UF2_BOOT_BOARD}")
endif()

set(APP_NAME uf2_boot)
set(HPM_BUILD_TYPE flash_xip)
set(CONFIG_TINYUSB 1)
set(CONFIG_USB_DEVICE 1)
set(CONFIG_USB_DEVICE_MSC 1)
set(CONFIG_USB_DEVICE_HID 1)

find_package(hpm-sdk REQUIRED HINTS $ENV{HPM_SDK_BASE})
project(${APP_NAME})

set(tinyuf2 "${HPM_SDK_BASE}/samples/tinyuf2/src")
# The SDK exports CURRENT.UF2 by comparing an XIP address to the partition
# size. Bound the generated blocks by their index within the app partition.
set(ghostfat_source "${tinyuf2}/ghostfat.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ghostfat_source}")
file(READ "${ghostfat_source}" ghostfat_code)
string(REPLACE "if (addr < _flash_size) {" "if (fileRelativeSector < UF2_SECTOR_COUNT) {"
    ghostfat_fixed "${ghostfat_code}")
# The SDK writes the entire 8.3 name through one 11-byte padded copy.
string(REPLACE "char name[8];\n    char ext[3];" "char name[11];"
    ghostfat_fixed "${ghostfat_fixed}")
if(NOT ghostfat_fixed STREQUAL ghostfat_code)
    # UF2 headers carry XIP addresses, whereas the ROM read uses NOR offsets.
    string(REPLACE "uf2_board_flash_read(addr, bl->data, bl->payloadSize);"
        "uf2_board_flash_read(addr - BOARD_FLASH_BASE_ADDRESS, bl->data, bl->payloadSize);"
        ghostfat_fixed "${ghostfat_fixed}")
    set(ghostfat_source "${CMAKE_CURRENT_BINARY_DIR}/ghostfat.c")
    file(GENERATE OUTPUT "${ghostfat_source}" CONTENT "${ghostfat_fixed}")
endif()

# Keep serving MSC while the host finishes flushing the FAT volume.
set(msc_source "${tinyuf2}/msc.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${msc_source}")
file(READ "${msc_source}" msc_code)
set(immediate_reset [=[
            uf2_board_dfu_complete();

            /* board_dfu_complete() should not return */
            /* getting here is an indicator of error */
            while (1) {
            }]=])
string(REPLACE "${immediate_reset}" "            uf2_boot_schedule_reboot();" msc_fixed "${msc_code}")
if(NOT msc_fixed STREQUAL msc_code)
    set(msc_source "${CMAKE_CURRENT_BINARY_DIR}/msc.c")
    file(GENERATE OUTPUT "${msc_source}" CONTENT "#include \"port.h\"\n${msc_fixed}")
endif()
sdk_compile_definitions(-DUSB_HOST_MCU_CORE=HPM_CORE0)
sdk_inc("${tinyuf2}" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../boards/common")
sdk_app_src(
    "${tinyuf2}/board_api.c"
    "${ghostfat_source}"
    "${msc_source}"
    "${tinyuf2}/usb_descriptors.c"
    main.c
    flash_guard.c
    "${board_port}/port.c"
)
target_compile_definitions(app PRIVATE "UF2_BOOT_APP_OFFSET=${uf2_app_offset}"
    "UF2_BOOT_FLASH_BASE=${probex_uf2_flash_base}" "UF2_BOOT_FAMILY=${probex_uf2_family}")
if(UF2_BOOT_BOARD STREQUAL "akalink_lite")
    sdk_ld_options(-Wl,--wrap=uf2_board_init -Wl,--wrap=printf)
endif()
target_compile_options(app PRIVATE "-include${board_port}/config.h")
sdk_ld_options(-Wl,--wrap=uf2_write_block)
set(pack_image "${CMAKE_CURRENT_SOURCE_DIR}/pack_image.py")
set(bootloader_image "${EXECUTABLE_OUTPUT_PATH}/${UF2_BOOT_BOARD}_bootloader.bin")
add_custom_command(OUTPUT "${bootloader_image}"
    COMMAND "${PYTHON_EXECUTABLE}" "${pack_image}"
            "${EXECUTABLE_OUTPUT_PATH}/${APP_BIN_NAME}"
            "${bootloader_image}"
            "${uf2_nor_config_offset}" "${uf2_app_offset}"
    DEPENDS ${APP_ELF_NAME} "${pack_image}"
    VERBATIM)
add_custom_target(uf2_boot_image ALL DEPENDS "${bootloader_image}")
