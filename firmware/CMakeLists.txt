# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
cmake_minimum_required(VERSION 3.13)

set(PROBEX_PORT "hpm" CACHE STRING "Target MCU port backend: hpm, rp2350, cortex_m7, or template")
set(APP_NAME probex)
set(PROBEX_VERSION "0.5.0" CACHE STRING "Firmware version (major.minor.patch)")

if(PROBEX_PORT STREQUAL "rp2350")
    include(ports/rp2350/pico2.cmake)
    return()
endif()

if(PROBEX_PORT STREQUAL "ag32")
    include(ports/ag32/ag32.cmake)
    return()
endif()

if(NOT PROBEX_PORT STREQUAL "hpm")
    project(${APP_NAME}_core VERSION ${PROBEX_VERSION} LANGUAGES C)

    include(cmake/probex_core.cmake)

    set(PROBEX_PORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ports/${PROBEX_PORT}" CACHE PATH "Directory supplying probex_pal_port.h and port USB config")
    set(PROBEX_CHERRYUSB_DIR "" CACHE PATH "Path to CherryUSB root directory")
    set(PROBEX_USB_PORT_CONFIG_HEADER "\"probex_usb_port_config.h\"" CACHE STRING "Header included by src/usb/usb_config.h")

    set(lite_profile "${PROBEX_PORT}")
    set(lite_profile_id 0)
    set(lite_revision "portable")
    set(lite_build_utc "portable")
    set(TOOLCHAIN_VARIANT "${CMAKE_C_COMPILER_ID}")
    set(HPM_BUILD_TYPE "portable")
    set(lite_uf2_address "0")
    set(probex_build_jtag_max_hz 0)
    set(probex_build_cjtag_max_hz 0)
    configure_file(cmake/probex_build_info.h.in generated/probex_build_info.h @ONLY)

    add_library(probex_core STATIC
        ${PROBEX_CORE_C_SOURCES}
        ${PROBEX_PORTABLE_MEM_SOURCE}
    )
    target_include_directories(probex_core PUBLIC
        ${PROBEX_CORE_INCLUDE_DIRS}
        "${PROBEX_PORT_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
    )
    if(PROBEX_CHERRYUSB_DIR)
        target_include_directories(probex_core PUBLIC
            "${PROBEX_CHERRYUSB_DIR}/core"
            "${PROBEX_CHERRYUSB_DIR}/common"
            "${PROBEX_CHERRYUSB_DIR}/class/cdc"
            "${PROBEX_CHERRYUSB_DIR}/osal"
        )
    endif()
    target_compile_definitions(probex_core PUBLIC
        "PROBEX_USB_PORT_CONFIG_HEADER=${PROBEX_USB_PORT_CONFIG_HEADER}"
        PROBEX_USE_SCAN_OVERLAY=0
    )
    target_compile_options(probex_core PRIVATE -std=c11 -Wall -Wextra -Werror)
    return()
endif()

set(CONFIG_CHERRYUSB 1)
set(CONFIG_CHERRYUSB_DEVICE 1)
set(CONFIG_USB_DEVICE 1)
set(CONFIG_USB_DEVICE_CDC_ACM 1)

set(PROBEX_BOARD "" CACHE STRING "Target ProbeX board profile: hpm5301evklite, hpm5300evk, hslink_pro, probex_ob, or akalink_lite")
if(NOT PROBEX_BOARD)
    if(BOARD STREQUAL "hpm5300evk")
        set(PROBEX_BOARD "hpm5300evk")
    else()
        set(PROBEX_BOARD "hpm5301evklite")
    endif()
endif()

if(NOT PROBEX_BOARD MATCHES "^(hpm5301evklite|hpm5300evk|hslink_pro|probex_ob|akalink_lite)$")
    message(FATAL_ERROR "Unsupported PROBEX_BOARD=${PROBEX_BOARD}; expected hpm5301evklite, hpm5300evk, hslink_pro, probex_ob, or akalink_lite")
endif()

option(PROBEX_EVK_EXTERNAL_QSPI "Use the HPM5301EVK Lite J3 wiring for a second SPI instance" OFF)
if(PROBEX_EVK_EXTERNAL_QSPI AND NOT PROBEX_BOARD STREQUAL "hpm5301evklite")
    message(FATAL_ERROR "PROBEX_EVK_EXTERNAL_QSPI requires PROBEX_BOARD=hpm5301evklite")
endif()

if(PROBEX_BOARD STREQUAL "hpm5300evk")
    if(NOT DEFINED BOARD OR BOARD STREQUAL "")
        set(BOARD "hpm5300evk")
    elseif(NOT BOARD STREQUAL "hpm5300evk")
        message(FATAL_ERROR "PROBEX_BOARD=hpm5300evk requires BOARD=hpm5300evk")
    endif()
else()
    if(NOT DEFINED BOARD OR BOARD STREQUAL "")
        set(BOARD "hpm5301evklite")
    elseif(NOT BOARD STREQUAL "hpm5301evklite")
        message(FATAL_ERROR "PROBEX_BOARD=${PROBEX_BOARD} requires BOARD=hpm5301evklite")
    endif()
endif()

if(NOT HPM_BUILD_TYPE)
    if(PROBEX_BOARD MATCHES "^(hslink_pro|probex_ob|akalink_lite)$")
        set(HPM_BUILD_TYPE "flash_uf2")
    else()
        set(HPM_BUILD_TYPE "flash_xip")
    endif()
endif()
if(PROBEX_BOARD STREQUAL "hslink_pro" AND NOT HPM_BUILD_TYPE STREQUAL "flash_uf2")
    message(FATAL_ERROR "hslink_pro requires HPM_BUILD_TYPE=flash_uf2 to preserve CherryUF2")
endif()
if(NOT HPM_BUILD_TYPE MATCHES "^flash_(xip|uf2)$")
    message(FATAL_ERROR "ProbeX supports HPM_BUILD_TYPE=flash_xip or flash_uf2")
endif()

set(CUSTOM_GCC_LINKER_FILE "${CMAKE_CURRENT_BINARY_DIR}/generated/flash_xip.ld")
include(cmake/evk_scan_overlay.cmake)
if(PROBEX_BOARD STREQUAL "akalink_lite")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/boards/akalink_lite/hot_sections.ld" PROBEX_HOT_SECTIONS)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS boards/akalink_lite/hot_sections.ld)
endif()
configure_file(boards/common/flash_xip.ld "${CUSTOM_GCC_LINKER_FILE}" @ONLY)
set(EXCLUDED_IDES "iar;ses")

option(PROBER_DEBUG_INFO "Emit DWARF debug information" ON)
if(PROBER_DEBUG_INFO)
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g -fno-unwind-tables -fno-asynchronous-unwind-tables")
    string(APPEND CMAKE_ASM_FLAGS_RELEASE " -g")
    string(APPEND CMAKE_C_FLAGS_RELWITHDEBINFO " -g -fno-unwind-tables -fno-asynchronous-unwind-tables")
endif()

find_package(hpm-sdk REQUIRED HINTS $ENV{HPM_SDK_BASE})
project(${APP_NAME} VERSION ${PROBEX_VERSION})

# The HPM port owns the application vectors and does not use the SDK board timer.
sdk_compile_definitions(-DCONFIG_CHERRYUSB_CUSTOM_IRQ_HANDLER=1 -DNO_BOARD_TIMER_SUPPORT=1)

option(PROBEX_ISR_SAVE_CACHE_CTL_CONTEXT "Save cache-control CSRs in ProbeX ISR wrappers" OFF)
if(PROBEX_BOARD STREQUAL "probex_ob")
    set(probex_paced_buffer_count_default "8")
    set(probex_paced_buffer_count_max "8")
elseif(PROBEX_BOARD STREQUAL "hpm5301evklite" OR PROBEX_BOARD STREQUAL "hpm5300evk")
    set(probex_paced_buffer_count_default "4")
    set(probex_paced_buffer_count_max "4")
else()
    set(probex_paced_buffer_count_default "2")
    set(probex_paced_buffer_count_max "4")
endif()
set(PROBEX_PACED_BUFFER_COUNT "${probex_paced_buffer_count_default}" CACHE STRING "Number of timed JTAG sample buffers")
if(NOT PROBEX_PACED_BUFFER_COUNT MATCHES "^[2-8]$" OR PROBEX_PACED_BUFFER_COUNT GREATER probex_paced_buffer_count_max)
    message(FATAL_ERROR "PROBEX_PACED_BUFFER_COUNT must be between 2 and ${probex_paced_buffer_count_max} for ${PROBEX_BOARD}")
endif()
option(PROBEX_CDC_COPY_AUDIT "Attribute HSLink CDC TX copy costs to alignment and IRQs" OFF)
option(PROBEX_SCHED_AUDIT "Expose experimental foreground timing diagnostics" OFF)
option(PROBEX_OB_PACED_TRACE "Capture probe-side pacing and USB timing for ProbeX OB" OFF)
if(PROBEX_ISR_SAVE_CACHE_CTL_CONTEXT)
    sdk_compile_definitions(-DPROBEX_ISR_SAVE_CACHE_CTL_CONTEXT=1)
else()
    sdk_compile_definitions(-DPROBEX_ISR_SAVE_CACHE_CTL_CONTEXT=0)
endif()

set(lite_uf2_address "0")
if(HPM_BUILD_TYPE STREQUAL "flash_uf2")
    include(cmake/uf2_layout.cmake)
    set(uf2_app_offset "${probex_uf2_offset_${PROBEX_BOARD}}")
    math(EXPR lite_uf2_address "${probex_uf2_flash_base} + ${uf2_app_offset}" OUTPUT_FORMAT HEXADECIMAL)
    set(uf2_app_capacity "${probex_uf2_capacity_${PROBEX_BOARD}}")
    if(NOT uf2_app_capacity)
        # The SDK's board descriptor supplies the linker flash size, e.g. 1M.
        string(REGEX REPLACE "K$" " * 1024" uf2_flash_size "${flash_size}")
        string(REGEX REPLACE "M$" " * 1024 * 1024" uf2_flash_size "${uf2_flash_size}")
        math(EXPR uf2_app_capacity "(${uf2_flash_size}) - ${uf2_app_offset}")
    endif()
    sdk_linker_global_symbols("_probex_uf2_address=${lite_uf2_address}"
                              "_probex_uf2_capacity=${uf2_app_capacity}")
    set(uf2_converter "$ENV{HPM_SDK_BASE}/samples/tinyuf2/uf2conv.py")
    set(uf2_checker "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_uf2.py")
    set(uf2_binary "${EXECUTABLE_OUTPUT_PATH}/${APP_BIN_NAME}")
    set(uf2_output "${EXECUTABLE_OUTPUT_PATH}/${APP_NAME}.uf2")
    add_custom_command(OUTPUT "${uf2_output}"
        COMMAND "${PYTHON_EXECUTABLE}" -W "ignore:invalid escape sequence:SyntaxWarning"
                "${uf2_converter}" -f "${probex_uf2_family}"
                -b "${lite_uf2_address}" -c -o "${uf2_output}.tmp" "${uf2_binary}"
        COMMAND "${PYTHON_EXECUTABLE}" "${uf2_checker}" "${uf2_output}.tmp" "${uf2_binary}"
                "${lite_uf2_address}" "${uf2_app_capacity}" "${probex_uf2_family}"
        COMMAND "${CMAKE_COMMAND}" -E rename "${uf2_output}.tmp" "${uf2_output}"
        DEPENDS ${APP_ELF_NAME} "${uf2_converter}" "${uf2_checker}"
        VERBATIM)
    add_custom_target(probex_uf2 ALL DEPENDS "${uf2_output}")
endif()

set(PROBER_BUILD_GIT_SHA "" CACHE STRING "Git revision for source archives")
set(lite_revision "${PROBER_BUILD_GIT_SHA}")
if(lite_revision STREQUAL "")
    execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    RESULT_VARIABLE revision_status OUTPUT_VARIABLE lite_revision
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT revision_status EQUAL 0)
        set(lite_revision "unknown")
    endif()
endif()
string(LENGTH "${lite_revision}" lite_revision_length)
if(lite_revision_length GREATER 64 OR NOT lite_revision MATCHES "^(unknown|[0-9a-f]+)$")
    message(FATAL_ERROR "PROBER_BUILD_GIT_SHA must be a lowercase hexadecimal revision")
endif()
string(TIMESTAMP lite_build_utc "%Y-%m-%dT%H:%M:%SZ" UTC)

if(PROBEX_BOARD STREQUAL "hslink_pro")
    set(lite_profile "hslink-pro")
    set(lite_profile_id 3)
elseif(PROBEX_BOARD STREQUAL "probex_ob")
    set(lite_profile "probex-ob")
    set(lite_profile_id 4)
elseif(PROBEX_BOARD STREQUAL "akalink_lite")
    set(lite_profile "akalink-lite")
    set(lite_profile_id 6)
elseif(PROBEX_BOARD STREQUAL "hpm5300evk")
    set(lite_profile "hpm5300evk")
    set(lite_profile_id 2)
else()
    set(lite_profile "hpm5301evklite")
    set(lite_profile_id 1)
endif()

# The publishable wire ceilings are part of the build identity. Keep the
# ProbeX OB values here, next to the profile selection, so release packaging
# can reject an image that silently drifts below the qualified capability.
if(PROBEX_BOARD STREQUAL "probex_ob")
    set(probex_build_jtag_max_hz 30000000)
    set(probex_build_cjtag_max_hz 25000000)
else()
    set(probex_build_jtag_max_hz 30000000)
    set(probex_build_cjtag_max_hz 30000000)
endif()

set(probex_debug_scan_backend "fgpio")
configure_file(cmake/probex_build_info.h.in generated/probex_build_info.h @ONLY)
target_include_directories(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

target_include_directories(${HPM_SDK_LIB_ITF} BEFORE INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src/usb")

# Compile the SDK's HPM endpoint primitives with the ProbeX completion worker.
set(probex_sdk_usb_dcd "$ENV{HPM_SDK_BASE}/middleware/cherryusb/port/hpmicro/usb_dc_hpm.c")
get_target_property(probex_sdk_sources ${HPM_SDK_LIB} SOURCES)
if(NOT probex_sdk_usb_dcd IN_LIST probex_sdk_sources)
    message(FATAL_ERROR "The HPM CherryUSB device controller source is missing from the SDK target")
endif()
list(REMOVE_ITEM probex_sdk_sources "${probex_sdk_usb_dcd}")
if(PROBEX_BOARD STREQUAL "probex_ob")
    set(probex_sdk_usb_device "$ENV{HPM_SDK_BASE}/components/usb/device/hpm_usb_device.c")
    if(NOT probex_sdk_usb_device IN_LIST probex_sdk_sources)
        message(FATAL_ERROR "The HPM USB device implementation is missing from the SDK target")
    endif()
    list(REMOVE_ITEM probex_sdk_sources "${probex_sdk_usb_device}")
    # The SDK archiver retains removed members in existing archives.
    set_property(TARGET ${HPM_SDK_LIB} PROPERTY OUTPUT_NAME hpm_sdk_ob_usb)
    set_property(SOURCE ports/hpm/hpm_usb_dcd.c APPEND PROPERTY COMPILE_DEFINITIONS
                 "PROBEX_HPM_SDK_USB_DEVICE=\"${probex_sdk_usb_device}\"")
endif()
set_property(TARGET ${HPM_SDK_LIB} PROPERTY SOURCES "${probex_sdk_sources}")
set_property(SOURCE ports/hpm/hpm_usb_dcd.c APPEND PROPERTY COMPILE_DEFINITIONS
             "PROBEX_HPM_SDK_USB_DCD=\"${probex_sdk_usb_dcd}\"")
get_target_property(sdk_link_items ${HPM_SDK_LIB_ITF} INTERFACE_LINK_LIBRARIES)
if(sdk_link_items)
    list(REMOVE_ITEM sdk_link_items "-u _printf_float" "-u _scanf_float")
    set_property(TARGET ${HPM_SDK_LIB_ITF} PROPERTY INTERFACE_LINK_LIBRARIES "${sdk_link_items}")
endif()

sdk_ld_options("-Wl,--wrap=usb_dcd_bus_reset" "-Wl,--wrap=usbd_event_ep0_setup_complete_handler")
set(probex_arch "-march=rv32imac_zicsr_zifencei_zba_zbb_zbc_zbs")
if(TOOLCHAIN_VARIANT STREQUAL "nds-gcc")
    string(APPEND probex_arch "_xandes")
    sdk_nds_compile_options("${probex_arch}")
    sdk_nds_ld_options("${probex_arch}")
else()
    sdk_compile_options("${probex_arch}")
    sdk_ld_options("${probex_arch}")
endif()

include(CheckCCompilerFlag)
function(check_probex_arch flag)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    check_c_compiler_flag("${flag}" PROBEX_ARCH_SUPPORTED)
    if(NOT PROBEX_ARCH_SUPPORTED)
        message(FATAL_ERROR "The ProbeX compiler must support ${flag}")
    endif()
endfunction()
check_probex_arch("${probex_arch}")

# AHB SRAM requires naturally aligned accesses; prevent combining unaligned USB byte reads.
sdk_compile_options("$<$<COMPILE_LANGUAGE:C>:-mstrict-align>")
target_compile_options(app PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Werror;-fstack-usage>")
sdk_compile_definitions(-DNDEBUG)

set(probex_optimization_default "O2")
set(PROBEX_OPTIMIZATION "${probex_optimization_default}" CACHE STRING "Optimization level for hot scan paths")
if(NOT PROBEX_OPTIMIZATION MATCHES "^(O0|O1|O2|O3|Og|Os)$")
    message(FATAL_ERROR "Unsupported PROBEX_OPTIMIZATION=${PROBEX_OPTIMIZATION}")
endif()
sdk_compile_options("-${PROBEX_OPTIMIZATION}")

# The XIP linker puts libgcc save/restore in ILM. In size-optimized builds
# c_startup itself can otherwise call those helpers before copying .fast.
target_compile_options(${HPM_SDK_GCC_LIB} PRIVATE "$<$<COMPILE_LANGUAGE:C>:-mno-save-restore>")

sdk_inc($ENV{HPM_SDK_BASE}/samples/cherryusb/config)
include(cmake/probex_core.cmake)
sdk_app_inc(
    ${PROBEX_CORE_INCLUDE_DIRS}
    ports/hpm
    boards/common
    "boards/${PROBEX_BOARD}"
)

sdk_app_src(
    ${PROBEX_CORE_C_SOURCES}
    ${PROBEX_HPM_MEM_SOURCE}
    ports/hpm/hpm_pal.c
    ports/hpm/hpm_paced_timer.c
    ports/hpm/probex_paced_engine.c
    ports/hpm/hpm_usb_dcd.c
    ports/hpm/hpm_cdc_uart.c
    boards/common/board_common.c
    boards/common/scan_overlay.c
)

target_compile_definitions(app PRIVATE
    PROBEX_ENABLE_RV32_NATIVE_DEBUG=1
    PROBEX_DM_CAPTURE_PIPELINE=1
    PROBEX_CDC_RX_ZERO_COPY=1
    PROBEX_CDC_TX_ZERO_COPY=1
    PROBER_USB_CDC_IN_BATCH_BYTES=2047U
)
if(PROBEX_SCHED_AUDIT)
    target_compile_definitions(app PRIVATE PROBEX_SCHED_AUDIT=1)
endif()
if(PROBEX_CDC_COPY_AUDIT)
    if(NOT PROBEX_SCHED_AUDIT OR NOT PROBEX_BOARD STREQUAL "hslink_pro")
        message(FATAL_ERROR "CDC copy audit requires HSLink Pro and PROBEX_SCHED_AUDIT")
    endif()
    target_compile_definitions(app PRIVATE PROBEX_CDC_COPY_AUDIT=1)
    sdk_app_src(ports/hpm/hpm_cdc_copy_audit.c)
endif()
option(PROBEX_USB_STOP_TRACE "Record USB stop request timestamps via lab snapshot 0x7e" OFF)
if(PROBEX_USB_STOP_TRACE)
    # Leave room in DLM for the existing CDC, USB and sampling buffers.
    set_property(SOURCE src/protocol/tunnel_jtag.c APPEND PROPERTY COMPILE_DEFINITIONS PROBEX_JTAG25_DIAGNOSTICS=1)
    target_compile_definitions(app PRIVATE PROBEX_USB_LATENCY_TRACE=1 PROBEX_USB_STOP_TRACE=1)
    set_property(SOURCE boards/common/probex_usb_stop_trace.c APPEND PROPERTY COMPILE_DEFINITIONS
                 PROBEX_USB_STOP_ROWS=48 PROBEX_USB_STOP_ROWS_IN_DLM=1)
    sdk_app_src(boards/common/probex_usb_stop_trace.c)
endif()
sdk_app_src(src/protocol/riscv/tunnel_rv32_native.c)
if(NOT PROBEX_BOARD STREQUAL "probex_ob")
    target_compile_definitions(app PRIVATE PROBEX_ENABLE_ARM_NATIVE_DEBUG=1)
    sdk_app_src(src/protocol/tunnel_arm_native.c)
endif()

if(NOT PROBEX_BOARD STREQUAL "hslink_pro")
    sdk_app_src(boards/common/tinyuf2_board_boot.c)
    if(HPM_BUILD_TYPE STREQUAL "flash_uf2")
        target_compile_definitions(app PRIVATE PROBEX_TINYUF2_HANDOFF)
    endif()
endif()

if(PROBEX_BOARD STREQUAL "hslink_pro" OR PROBEX_BOARD STREQUAL "akalink_lite")
    if(PROBEX_BOARD STREQUAL "akalink_lite")
        sdk_compile_definitions(-DPROBEX_AKALINK_LITE=1 -DPROBEX_CDC_SHARED_TDI_TDO=1 -DPROBEX_USE_SCAN_OVERLAY=1)
        sdk_ld_options(-Wl,--emit-relocs)
        sdk_app_src(boards/akalink_lite/board_backend.c)
    else()
        sdk_compile_definitions(-DPROBEX_USE_SCAN_OVERLAY=0)
        sdk_ld_options("-Wl,--wrap=init_usb0_pins")
        sdk_app_src(boards/hslink_pro/hardware_version.c boards/hslink_pro/status_led.c)
        target_compile_definitions(app PRIVATE PROBEX_ENABLE_SPI0_DMA=1
            PROBEX_HSLINK_EXTERNAL_SPI2=1 PROBEX_SPI_NO_CONFIG_IO=1)
        sdk_app_src(boards/common/spi0_dma.c src/protocol/tunnel_spi.c)
    endif()
    sdk_compile_definitions(-DPROBEX_HSLINK_WCH=1 -DPROBEX_COMPACT_ILM=1)
    target_compile_definitions(app PRIVATE PROBEX_WCH_RVSWD_BURST=1)
    sdk_linker_global_symbols("_probex_hslink_pro=1")
    set(probex_usb_device "$ENV{HPM_SDK_BASE}/components/usb/device/hpm_usb_device.c")
    if(NOT probex_usb_device IN_LIST probex_sdk_sources)
        message(FATAL_ERROR "The HPM USB device source is missing from the SDK target")
    endif()
    list(REMOVE_ITEM probex_sdk_sources "${probex_usb_device}")
    set_property(TARGET ${HPM_SDK_LIB} PROPERTY SOURCES "${probex_sdk_sources}")
    # The SDK archiver keeps removed members in an existing archive.
    set_property(TARGET ${HPM_SDK_LIB} PROPERTY OUTPUT_NAME hpm_sdk_hslink)
    sdk_app_src("${probex_usb_device}")
    set_property(SOURCE "${probex_usb_device}" APPEND PROPERTY COMPILE_OPTIONS
        -Os -include "${CMAKE_CURRENT_SOURCE_DIR}/ports/hpm/hpm_usb_device_ilm.h")
    # Keep the paced timer ISR out of Flash-backed libgcc prologues.
    set_property(SOURCE ports/hpm/arm_paced.c
                 APPEND PROPERTY COMPILE_OPTIONS "-mno-save-restore")
    target_compile_definitions(app PRIVATE
        PROBEX_ENABLE_ARM_STRICT_DUMP=1
        PROBEX_ARM_FAST_IR=1
        PROBEX_SWD_WINDOW_30=1
        PROBEX_ENABLE_ARM_PACED_RTT=1
        PROBEX_LIMIT_DEBUG_ILM=1
    )
    set(probex_sdk_dma "$ENV{HPM_SDK_BASE}/drivers/src/hpm_dmav2_drv.c")
    set_property(SOURCE "${probex_sdk_dma}" TARGET_DIRECTORY ${HPM_SDK_LIB}
        APPEND PROPERTY COMPILE_OPTIONS
        -include "${CMAKE_CURRENT_SOURCE_DIR}/ports/hpm/hpm_dma_ilm.h")
    sdk_app_src(ports/hpm/arm_paced.c)
    target_compile_definitions(app PRIVATE
        "PROBER_USB_TYPE=PROBER_USB_TYPE_LITE"
        "PROBER_USB_MAX_POWER_MA=300U"
        "PROBEX_HSLINK_CDC_SERVICE_IRQ=1"
        PROBEX_CDC_SERVICE_IRQ=1
        "PROBER_PACED_RAMFUNC=PROBER_DEBUG_RAMFUNC"
        "PROBEX_CDC_UART_PINS=\"board_pins.h\""
        "PROBEX_JTAG_BULK_GUARD_20MHZ=4U"
        "PROBEX_PACED_BUFFER_COUNT=${PROBEX_PACED_BUFFER_COUNT}"
    )
    sdk_app_src(
        boards/common/jtag_paced.c
        boards/common/swd_wire.c
        boards/common/fgpio/fgpio_wch_sdi.c
        boards/common/fgpio/fgpio_wch_rvswd.c
        boards/${PROBEX_BOARD}/board_profile.c
        boards/${PROBEX_BOARD}/board_io.c
        boards/hslink_pro/scan_hal.c
        boards/hslink_pro/scan.c
        boards/hslink_pro/scan_d25.S
        boards/hslink_pro/cjtag.c
        boards/hslink_pro/wch_io.c
        src/jtag/cjtag_gpio.c
    )
elseif(PROBEX_BOARD STREQUAL "probex_ob")
    set(PROBEX_OB_JTAG_GUARD_25MHZ "5" CACHE STRING "Extra DMI idle clocks for ProbeX OB four-wire JTAG at 25 MHz")
    if(NOT PROBEX_OB_JTAG_GUARD_25MHZ MATCHES "^(0|[1-9][0-9]*)$" OR PROBEX_OB_JTAG_GUARD_25MHZ GREATER 255)
        message(FATAL_ERROR "PROBEX_OB_JTAG_GUARD_25MHZ must be a decimal integer from 0 to 255 without leading zeros")
    endif()
    sdk_compile_definitions(
        -DPROBEX_USE_SCAN_OVERLAY=0
        # ProbeX submits at most 8 KiB per transfer. One qTD covers 16 KiB.
        -DUSB_SOC_DCD_QTD_COUNT_EACH_ENDPOINT=2
        -DPROBEX_ENABLE_ARM=0
        -DPROBEX_ENABLE_WCH=0
        -DPROBEX_ENABLE_RISCV=1
        -DPROBEX_ENABLE_CJTAG=1
    )
    sdk_linker_global_symbols("_probex_no_scan_overlay=1")
    target_compile_definitions(app PRIVATE
        "PROBER_USB_TYPE=PROBER_USB_TYPE_OB"
        "PROBEX_CDC_UART_PINS=\"board_pins.h\""
        "PROBER_PACED_RAMFUNC=PROBER_DEBUG_RAMFUNC"
        "PROBEX_JTAG_GUARD_25MHZ=${PROBEX_OB_JTAG_GUARD_25MHZ}U"
        "PROBEX_PACED_BUFFER_COUNT=${PROBEX_PACED_BUFFER_COUNT}"
        PROBEX_CDC_HOTPATH_ILM=1
    )
    target_compile_definitions(app PRIVATE
        PROBEX_OB_FGPIO_PACED=1
        PROBEX_LIMIT_DEBUG_ILM=1
        PROBEX_JTAG_SBA_READ_GUARD_30MHZ=2U
        PROBEX_USB_POLL_RAMFUNC=1
    )
    if(PROBEX_OB_PACED_TRACE)
        target_compile_definitions(app PRIVATE PROBEX_OB_PACED_TRACE=1 PROBEX_PACED_TRACE=1)
        sdk_app_src(boards/common/paced_trace.c)
    endif()
    sdk_app_src(
        boards/common/jtag_paced.c
        boards/probex_ob/board_profile.c
        boards/probex_ob/jtag_scan.c
        boards/probex_ob/jtag_scan_d25.S
        boards/probex_ob/jtag_dmi_kernels.S
        boards/probex_ob/cjtag_ob.c
        src/jtag/cjtag_gpio.c
        src/jtag/cjtag_raw.c
    )
else()
    sdk_compile_definitions(-DPROBEX_USE_SCAN_OVERLAY=1)
    if(PROBEX_EVK_EXTERNAL_QSPI)
        target_compile_definitions(app PRIVATE PROBEX_EVK_EXTERNAL_QSPI=1)
    endif()
    target_compile_definitions(app PRIVATE
        "PROBEX_CDC_UART_PINS=\"board_pins_evk.h\""
        PROBEX_ARM_FAST_IR=1
        PROBEX_SWD_WINDOW_30=1
        PROBEX_LITE_FGPIO_PACED=1
        "PROBER_PACED_RAMFUNC=PROBER_DEBUG_RAMFUNC"
        "PROBEX_PACED_BUFFER_COUNT=${PROBEX_PACED_BUFFER_COUNT}"
        PROBEX_ENABLE_ARM_STRICT_DUMP=1
        PROBEX_ENABLE_SPI0_DMA=1
        PROBEX_ENABLE_GPIO_TUNNEL=1
    )
    sdk_app_src(
        "boards/${PROBEX_BOARD}/board_profile.c"
        ports/hpm/arm_paced.c
        boards/common/evk_board.c
        boards/common/spi0_dma.c
        boards/common/swd_wire.c
        src/protocol/tunnel_spi.c
        boards/common/gpio_tunnel_evk.c
        boards/common/fgpio/evk_jtag_fgpio.c
        boards/common/fgpio/fgpio_common.c
        boards/common/fgpio/fgpio_jtag.c
        boards/common/fgpio/fgpio_jtag_fixed.S
        boards/common/fgpio/fgpio_jtag_sba.S
        boards/common/fgpio/fgpio_raw_jtag.c
        boards/common/fgpio/fgpio_raw_jtag_fixed.S
        boards/common/jtag_paced.c
        boards/common/fgpio/fgpio_arm_jtag.c
        boards/common/fgpio/fgpio_arm_jtag_drw.S
        boards/common/fgpio/fgpio_swd.c
        boards/common/fgpio/fgpio_swd_fixed.S
        boards/common/fgpio/fgpio_swd_drw.S
        boards/common/fgpio/fgpio_wch_sdi.c
        boards/common/fgpio/fgpio_wch_rvswd.c
        boards/common/probex_board_cjtag_asm.S
        boards/common/probex_board_cjtag_fixed_d25.S
        src/jtag/cjtag_gpio.c
        src/jtag/cjtag_raw.c
    )
endif()

set_source_files_properties(
    src/protocol/tunnel_frame.c
    src/protocol/tunnel_dispatch.c
    src/protocol/tunnel_control.c
    src/protocol/tunnel_arm.c
    src/protocol/tunnel_arm_monitor.c
    src/protocol/tunnel_reset.c
    src/protocol/riscv/tunnel_riscv.c
    src/protocol/riscv/tunnel_riscv_memory.c
    src/protocol/riscv/tunnel_riscv_monitor.c
    src/target/reset_transaction.c
    src/target/riscv/riscv_debug.c
    src/target/riscv/riscv_debug_reset.c
    src/target/riscv/riscv_debug_sba.c
    src/target/riscv/riscv_debug_progbuf.c
    src/target/riscv/riscv_debug_trigger.c
    src/target/riscv/riscv_dtm.c
    src/target/riscv/riscv_dtm_batch.c
    ports/hpm/hpm_cdc_uart.c
    src/usb/probex_usb.c
    src/usb/probex_usb_rx_queue.c
    src/usb/probex_vendor_tx_slots.c
    PROPERTIES COMPILE_OPTIONS "-Os"
)

if(PROBEX_BOARD STREQUAL "probex_ob")
    # Keep the foreground USB/CDC hot paths out of Flash prologue thunks.
    set_property(SOURCE src/usb/probex_usb.c ports/hpm/hpm_cdc_uart.c
                 APPEND PROPERTY COMPILE_OPTIONS "-mno-save-restore")
endif()


add_custom_target(check_dm_ilm ALL
    COMMAND "${PYTHON_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_dm_ilm.py"
            "${CMAKE_OBJDUMP}" "$<TARGET_FILE:${APP_ELF_NAME}>"
    DEPENDS ${APP_ELF_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_dm_ilm.py"
    VERBATIM)
if(PROBEX_BOARD STREQUAL "akalink_lite")
    add_custom_target(check_lite_ilm ALL
        COMMAND "${PYTHON_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_lite_ilm.py"
                "${CMAKE_OBJDUMP}" "$<TARGET_FILE:${APP_ELF_NAME}>"
        DEPENDS ${APP_ELF_NAME}
        VERBATIM)
endif()
generate_ide_projects()
