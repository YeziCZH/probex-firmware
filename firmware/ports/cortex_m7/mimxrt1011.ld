/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/*
 * MIMXRT1011 (ARM Cortex-M7 @ 500 MHz, 128 KiB total FlexRAM) linker blueprint.
 *
 * FlexRAM partition programmed by IOMUXC_GPR17 = 0x55AAFFF0:
 *   - ITCM     (0x00000000, 32 KiB): .itcm.func critical wire routines
 *   - DTCM     (0x20000000, 32 KiB): .data + cacheable .bss + MSP stack
 *   - OCRAM_NC (0x20200000, 64 KiB): MPU Non-Cacheable USB DMA (.noncacheable.bss)
 *   - FLASH    (0x60002000, ~16 MiB): FlexSPI QSPI XIP after 8 KiB boot header
 */
MEMORY
{
    FLASH    (rx)  : ORIGIN = 0x60002000, LENGTH = 16M - 8K
    ITCM     (rwx) : ORIGIN = 0x00000000, LENGTH = 32K
    DTCM     (rwx) : ORIGIN = 0x20000000, LENGTH = 32K
    OCRAM_NC (rw)  : ORIGIN = 0x20200000, LENGTH = 64K
}

ENTRY(Reset_Handler)

SECTIONS
{
    .isr_vector : ALIGN(256)
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text : ALIGN(4)
    {
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
        __etext = .;
    } > FLASH

    .itcm.func : ALIGN(16)
    {
        __itcm_func_start__ = .;
        *(.itcm.func*)
        *(.fast*)
        . = ALIGN(4);
        __itcm_func_end__ = .;
    } > ITCM AT > FLASH
    __itcm_func_load__ = LOADADDR(.itcm.func);

    .data : ALIGN(4)
    {
        __data_start__ = .;
        *(.data*)
        . = ALIGN(4);
        __data_end__ = .;
    } > DTCM AT > FLASH
    __data_load__ = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(8)
    {
        __bss_start__ = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end__ = .;
    } > DTCM

    .noncacheable.bss (NOLOAD) : ALIGN(2048)
    {
        __nc_bss_start__ = .;
        *(.noncacheable.bss*)
        *(.ahb_sram.dma*)
        . = ALIGN(32);
        __nc_bss_end__ = .;
    } > OCRAM_NC

    __StackTop = ORIGIN(DTCM) + LENGTH(DTCM);

    ASSERT((__itcm_func_end__ <= (ORIGIN(ITCM) + LENGTH(ITCM))), "ITCM overflow (32 KiB limit on RT1011)")
    ASSERT((__bss_end__ <= (__StackTop - 4096)), "DTCM must retain at least 4 KiB stack headroom")
    ASSERT((__nc_bss_end__ <= (ORIGIN(OCRAM_NC) + LENGTH(OCRAM_NC))), "Non-cacheable OCRAM overflow (64 KiB limit)")
}
