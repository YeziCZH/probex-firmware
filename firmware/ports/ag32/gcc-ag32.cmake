# SPDX-License-Identifier: BSD-3-Clause
# RISC-V GCC Toolchain for AG32 (AG32VF303 / AG32VF407 / AG32VH407)
# Auto-discovers riscv64-unknown-elf-gcc, riscv32-unknown-elf-gcc, riscv-none-elf-gcc,
# or riscv-none-embed-gcc on PATH or inside AgRV_pio.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(_GCC_HINTS "")
if(DEFINED ENV{AGRV_SDK_DIR})
    list(APPEND _GCC_HINTS "$ENV{AGRV_SDK_DIR}/packages/toolchain-agrv/bin")
endif()
if(WIN32)
    list(APPEND _GCC_HINTS
        "$ENV{USERPROFILE}/.platformio/packages/toolchain-agrv/bin"
        "C:/AgRV_pio/packages/toolchain-agrv/bin"
    )
else()
    list(APPEND _GCC_HINTS "$ENV{HOME}/.platformio/packages/toolchain-agrv/bin")
endif()

find_program(RISCV_GCC_EXECUTABLE
    NAMES riscv-none-elf-gcc riscv32-unknown-elf-gcc riscv64-unknown-elf-gcc riscv-none-embed-gcc
    HINTS ${_GCC_HINTS}
)
if(NOT RISCV_GCC_EXECUTABLE)
    message(FATAL_ERROR "No RISC-V GCC found (tried riscv-none-elf-gcc, riscv32/64-unknown-elf-gcc, riscv-none-embed-gcc)")
endif()

get_filename_component(_GCC_DIR "${RISCV_GCC_EXECUTABLE}" DIRECTORY)
get_filename_component(_GCC_NAME "${RISCV_GCC_EXECUTABLE}" NAME)
string(REGEX REPLACE "gcc(\\.exe)?$" "" _GCC_PREFIX "${_GCC_NAME}")
if(WIN32)
    set(_EXE ".exe")
else()
    set(_EXE "")
endif()

set(CMAKE_C_COMPILER   "${_GCC_DIR}/${_GCC_PREFIX}gcc${_EXE}")
set(CMAKE_CXX_COMPILER "${_GCC_DIR}/${_GCC_PREFIX}g++${_EXE}")
set(CMAKE_ASM_COMPILER "${_GCC_DIR}/${_GCC_PREFIX}gcc${_EXE}")
set(CMAKE_AR           "${_GCC_DIR}/${_GCC_PREFIX}ar${_EXE}")
set(CMAKE_RANLIB       "${_GCC_DIR}/${_GCC_PREFIX}ranlib${_EXE}")
set(CMAKE_OBJCOPY      "${_GCC_DIR}/${_GCC_PREFIX}objcopy${_EXE}")
set(CMAKE_OBJDUMP      "${_GCC_DIR}/${_GCC_PREFIX}objdump${_EXE}")
set(CMAKE_SIZE         "${_GCC_DIR}/${_GCC_PREFIX}size${_EXE}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# On Debian/Ubuntu, gcc-riscv64-unknown-elf ships without newlib and pairs with
# picolibc-riscv64-unknown-elf. Auto-attach picolibc.specs when present and no
# sibling newlib stdlib.h exists next to the compiler.
if(NOT WIN32 AND NOT DEFINED AG32_PICOLIBC_SPECS)
    get_filename_component(_GCC_ROOT "${_GCC_DIR}" DIRECTORY)
    string(REGEX REPLACE "-$" "" _GCC_TRIPLE "${_GCC_PREFIX}")
    if(NOT EXISTS "${_GCC_ROOT}/${_GCC_TRIPLE}/include/stdlib.h"
       AND EXISTS "/usr/lib/picolibc/${_GCC_TRIPLE}/picolibc.specs")
        set(AG32_PICOLIBC_SPECS "/usr/lib/picolibc/${_GCC_TRIPLE}/picolibc.specs")
    endif()
endif()
if(AG32_PICOLIBC_SPECS)
    set(CMAKE_C_FLAGS_INIT "--specs=${AG32_PICOLIBC_SPECS}")
    set(CMAKE_ASM_FLAGS_INIT "--specs=${AG32_PICOLIBC_SPECS}")
endif()
