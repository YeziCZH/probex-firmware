# SPDX-License-Identifier: BSD-3-Clause
# Check the linked image, including builds without the Arm worker.
execute_process(COMMAND "${NM}" -n "${ELF}" OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
set(required trv_rv32_native tunnel_rv32_native_actions tunnel_arm_native_handle)
if(ARM_WORKER)
    list(APPEND required pico2_sample_words arm_stream_run worker worker_vectors worker_stack reset_irq worker_fault
        tunnel_arm_handle tunnel_arm_periodic_dump_handle tunnel_arm_rtt_handle
        arm_dap_memory arm_jtag_memory probex_swd_exchange)
endif()
foreach(name IN LISTS required)
    if(NOT symbols MATCHES "200[0-7][0-9a-f][0-9a-f][0-9a-f][0-9a-f] [a-zA-Z] ${name}\n")
        message(FATAL_ERROR "Pico 2 symbol missing or outside SRAM: ${name}")
    endif()
endforeach()
