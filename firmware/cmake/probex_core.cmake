# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
# Portable ProbeX V2.0 kernel include directories and platform-independent C sources.
# Any MCU port provides its own probex_pal_port.h, probex_pal.c, CDC UART bridge,
# CherryUSB DCD backend, and board_hal.h implementation.

set(PROBEX_CORE_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../src"
    "${CMAKE_CURRENT_LIST_DIR}/../src/core"
    "${CMAKE_CURRENT_LIST_DIR}/../src/pal"
    "${CMAKE_CURRENT_LIST_DIR}/../src/jtag"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/riscv"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb"
    "${CMAKE_CURRENT_LIST_DIR}/../boards"
)

set(PROBEX_CORE_C_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/../src/main.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/core/probex_sched.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/core/probex_stream.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/jtag/jtag_gpio.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/jtag/jtag_tap.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_frame.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_dispatch.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_control.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_arm.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_arm_monitor.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_jtag.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_wch.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/tunnel_reset.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/riscv/tunnel_riscv.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/riscv/tunnel_riscv_memory.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/protocol/riscv/tunnel_riscv_monitor.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/debug_transport.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/arm_dap.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/arm_jtag.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/wch_sdi.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/wch_rvswd.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/reset_transaction.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/probex_pin_arbiter.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_debug.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_debug_reset.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_debug_sba.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_debug_progbuf.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_debug_trigger.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_dtm.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/target/riscv/riscv_dtm_batch.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb/probex_usb.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb/probex_usb_rx_queue.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb/probex_vendor_tx_slots.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb/probex_usb_descriptors.c"
)

set(PROBEX_PORTABLE_MEM_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../src/core/probex_memory.c")
set(PROBEX_HPM_MEM_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../src/core/probex_memory.S")
