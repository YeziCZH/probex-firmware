# SPDX-License-Identifier: BSD-3-Clause
# Reject an accidental return to XIP on a dual-core build.
execute_process(COMMAND "${NM}" -n "${ELF}" OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
foreach(name pico2_sample_words arm_stream_run worker worker_vectors worker_stack reset_irq worker_fault
        tunnel_arm_handle tunnel_arm_periodic_dump_handle tunnel_arm_rtt_handle
        tunnel_arm_native_handle arm_dap_memory arm_jtag_memory probex_swd_exchange)
    if(NOT symbols MATCHES "200[0-7][0-9a-f][0-9a-f][0-9a-f][0-9a-f] [a-zA-Z] ${name}\n")
        message(FATAL_ERROR "Core 1 symbol missing or outside SRAM: ${name}")
    endif()
endforeach()
