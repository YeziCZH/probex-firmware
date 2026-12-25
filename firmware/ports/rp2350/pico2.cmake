# SPDX-License-Identifier: BSD-3-Clause
if(NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
endif()
set(PICO_BOARD pico2)
set(PICO_PLATFORM rp2350-arm-s)
include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
project(probex VERSION ${PROBEX_VERSION} LANGUAGES C CXX ASM)
pico_sdk_init()
include(cmake/probex_core.cmake)
set(PROBEX_CHERRYUSB_DIR "" CACHE PATH "CherryUSB checkout")
set(usb "${PROBEX_CHERRYUSB_DIR}")
if(NOT EXISTS "${usb}/port/rp2040/usb_dc_rp2040.c")
    message(FATAL_ERROR "Set PROBEX_CHERRYUSB_DIR to upstream CherryUSB with the RP device port")
endif()

# CherryUSB's stock completion routine acknowledges BUFF_STATUS before
# identifying the completed bank. Intercept only the vendor bits before W1C.
set(rp_dcd "${usb}/port/rp2040/usb_dc_rp2040.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rp_dcd}")
file(READ "${rp_dcd}" dcd)
string(FIND "${dcd}" "usb_hw_clear->buf_status = bit;" ack_position)
string(FIND "${dcd}" "next_buffer_ptr += 1024" reservation)
if(ack_position LESS 0 OR reservation LESS 0)
    message(FATAL_ERROR "Check CherryUSB RP DPRAM layout and buffer completion hook")
endif()
string(REPLACE "usb_hw_clear->buf_status = bit;"
    "if (vendor_buffer_irq(bit)) { remaining_buffers &= ~bit; bit <<= 1u; continue; } usb_hw_clear->buf_status = bit;"
    dcd "${dcd}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/rp_dcd.inc" "${dcd}")

set(lite_profile pico2)
set(lite_profile_id 7)
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                OUTPUT_VARIABLE lite_revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT lite_revision)
    set(lite_revision unknown)
endif()
string(TIMESTAMP lite_build_utc "%Y-%m-%dT%H:%M:%SZ" UTC)
set(TOOLCHAIN_VARIANT arm-none-eabi)
set(HPM_BUILD_TYPE flash_uf2)
set(lite_uf2_address 0x10000000)
set(probex_debug_scan_backend pio)
set(probex_build_jtag_max_hz 30000000)
set(probex_build_cjtag_max_hz 30000000)
configure_file(cmake/probex_build_info.h.in generated/probex_build_info.h @ONLY)

set(port_sources boards/pico2/board_profile.c boards/pico2/wire.c boards/pico2/cjtag.c boards/pico2/wch.c
    ports/rp2350/pal.c ports/rp2350/cdc.c src/protocol/tunnel_arm_native.c
    src/protocol/riscv/tunnel_rv32_native.c)
set_source_files_properties(${port_sources} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
add_executable(probex ${PROBEX_CORE_C_SOURCES} ${PROBEX_PORTABLE_MEM_SOURCE}
    boards/common/swd_wire.c ${port_sources}
    ${usb}/core/usbd_core.c ${usb}/class/cdc/usbd_cdc_acm.c ports/rp2350/usb.c)
target_include_directories(probex PRIVATE ${PROBEX_CORE_INCLUDE_DIRS}
    boards/common ports/rp2350 ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${usb}/port/rp2040 ${usb}/core ${usb}/common ${usb}/class/cdc ${usb}/osal)
target_compile_definitions(probex PRIVATE
    PROBEX_ENABLE_CJTAG=1 PROBEX_ENABLE_WCH=1 PROBEX_WCH_SDI_NATIVE_CLOCK=1 PROBEX_WCH_PIO=1 PROBEX_USE_SCAN_OVERLAY=0
    PROBEX_JTAG_UNALIGNED_BURST=1 PROBEX_SBA_REGION_INCREMENT=1
    PROBEX_ENABLE_ARM_NATIVE_DEBUG=1 PROBEX_ARM_MEM_PIPELINE=1
    PROBEX_ENABLE_RV32_NATIVE_DEBUG=1
    # The RP DCD delivers individual FS packets. Buffer a maximum frame
    # while the preceding command is still driving the debug port.
    PROBEX_USB_ARM_HANDOFF=1 PROBEX_USB_OUT_PACKET_BYTES=64U PROBER_USB_RX_QUEUE_BUFFER_COUNT=130U
    PROBEX_USB_PORT_CONFIG_HEADER="probex_usb_port_config.h" PICO_STACK_SIZE=16384)
target_link_libraries(probex PRIVATE pico_stdlib pico_unique_id hardware_pio hardware_watchdog)
option(PROBEX_PICO2_ARM_WORKER "Execute ARM commands on core 1" ON)
if(PROBEX_PICO2_ARM_WORKER)
    target_sources(probex PRIVATE ports/rp2350/arm_worker.c ports/rp2350/arm_stream.c)
    target_compile_definitions(probex PRIVATE PROBEX_ARM_WORKER=1 PICO_CORE1_STACK_SIZE=0)
    target_link_libraries(probex PRIVATE pico_multicore)
    set_source_files_properties(ports/rp2350/arm_worker.c ports/rp2350/arm_stream.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
endif()
add_custom_command(TARGET probex POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:probex>
            -DARM_WORKER=${PROBEX_PICO2_ARM_WORKER}
            -P "${CMAKE_CURRENT_LIST_DIR}/check_worker.cmake" VERBATIM)
pico_generate_pio_header(probex ${CMAKE_CURRENT_SOURCE_DIR}/boards/pico2/scan.pio)
pico_add_extra_outputs(probex)

# Reserve 16 KiB at the top of main SRAM for the protocol and IRQ stack.
# Keep the SDK's image definition, boot block and flash layout intact.
# Boot from flash, then run USB, dispatch and wire code from SRAM.
pico_set_binary_type(probex copy_to_ram)
set(memmap "${PICO_SDK_PATH}/src/rp2_common/pico_crt0/rp2350/memmap_copy_to_ram.ld")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${memmap}")
file(READ "${memmap}" layout)
string(REPLACE "0x20000000, LENGTH = 512k" "0x20000000, LENGTH = 496k" layout "${layout}")
string(REPLACE "0x20081000, LENGTH = 4k" "0x2007C000, LENGTH = 16k" layout "${layout}")
if(NOT layout MATCHES "LENGTH = 496k" OR NOT layout MATCHES "0x2007C000")
    message(FATAL_ERROR "Unexpected RP2350 memory layout. Use Pico SDK 2.2.0.")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/pico2.ld" "${layout}")
pico_set_linker_script(probex "${CMAKE_CURRENT_BINARY_DIR}/pico2.ld")
