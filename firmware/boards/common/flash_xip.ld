/*
 * Copyright (c) 2023,2025,2026 HPMicro
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Project-owned ProbeX Lite linker layout for HPM5301 and the HPM5361 simulation. Keep
 * this file independent from the HPM SDK linker tree.
 */

ENTRY(_start)

STACK_SIZE = _stack_size;
/* The firmware uses static storage only; reserve the minimum heap ABI space. */
HEAP_SIZE = 0x200;

FLASH_BASE = 0x80000000;
UF2_BUILD = DEFINED(_probex_uf2_address);
FLASH_ORIGIN = UF2_BUILD ? _probex_uf2_address : FLASH_BASE;
HSLINK_BUILD = DEFINED(_probex_hslink_pro);
HSLINK_BOOT_RESERVATION = HSLINK_BUILD ? 512 : 0;

MEMORY
{
    FLASH (rx) : ORIGIN = FLASH_ORIGIN, LENGTH = UF2_BUILD ? _probex_uf2_capacity : _flash_size
    ILM (wx) : ORIGIN = 0x00000000, LENGTH = 128K
    DLM (w) : ORIGIN = 0x00080300, LENGTH = 128K - 768
    HSLINK_STATE (w) : ORIGIN = 0xf0400000, LENGTH = HSLINK_BOOT_RESERVATION
    AHB_SRAM (w) : ORIGIN = 0xf0400000 + HSLINK_BOOT_RESERVATION, LENGTH = 32K - HSLINK_BOOT_RESERVATION
}

__nor_cfg_option_load_addr__ = ORIGIN(FLASH) + 0x400;
__boot_header_load_addr__ = ORIGIN(FLASH) + 0x1000;
__app_load_addr__ = ORIGIN(FLASH) + (UF2_BUILD ? 0 : 0x3000);
__boot_header_length__ = __boot_header_end__ - __boot_header_start__;
__app_offset__ = __app_load_addr__ - __boot_header_load_addr__;


SECTIONS
{
    .nor_cfg_option __nor_cfg_option_load_addr__ : {
        KEEP(*(.nor_cfg_option))
    } > FLASH

    .boot_header __boot_header_load_addr__ : {
        __boot_header_start__ = .;
        KEEP(*(.boot_header))
        KEEP(*(.fw_info_table))
        KEEP(*(.dc_info))
        __boot_header_end__ = .;
    } > FLASH

    .start __app_load_addr__ : {
        . = ALIGN(8);
        KEEP(*(.uf2_signature))
        KEEP(*(.start))
        . = ALIGN(8);
    } > FLASH

    __vector_load_addr__ = ADDR(.start) + SIZEOF(.start);
    .vectors ORIGIN(ILM) : AT(__vector_load_addr__) ALIGN(8) {
        __vector_ram_start__ = .;
        KEEP(*(.vector_table))
        KEEP(*(.isr_vector))
        KEEP(*(.isr_vector.*))
        . = ALIGN(8);
        __vector_ram_end__ = .;
    } > ILM

    .fast : AT(__fast_load_addr__) ALIGN(8) {
        PROVIDE(__ramfunc_start__ = .);
@PROBEX_HOT_SECTIONS@
        *(.fast)
        *(.fast.*)
        /* The DM pipeline calls these prologues and epilogues for each scan. */
        *save-restore.o(.text .text.*)
        . = ALIGN(8);
        PROVIDE(__ramfunc_end__ = .);
    } > ILM

    .text (__vector_load_addr__ + SIZEOF(.vectors)) : {
        . = ALIGN(8);
        *(EXCLUDE_FILE (*save-restore.o) .text)
        *(EXCLUDE_FILE (*save-restore.o) .text*)
        *(.rodata)
        *(.rodata*)
        *(.srodata)
        *(.srodata*)

        *(.hash)
        *(.dyn*)
        *(.gnu*)
        *(.pl*)

        KEEP (*(.init))
        KEEP (*(.fini))

        . = ALIGN(8);
    } > FLASH

    .eh_frame :
    {
        __eh_frame_start = .;
        KEEP(*(.eh_frame))
        __eh_frame_end = .;
    }  > FLASH

    .eh_frame_hdr :
    {
        KEEP(*(.eh_frame_hdr))
    }  > FLASH
    __eh_frame_hdr_start = SIZEOF(.eh_frame_hdr) > 0 ? ADDR(.eh_frame_hdr) : 0;
    __eh_frame_hdr_end = SIZEOF(.eh_frame_hdr) > 0 ? . : 0;

    .rel : {
        KEEP(*(.rel*))
    } > FLASH

    . = ALIGN(8);
    PROVIDE (__etext = .);
    PROVIDE (_etext = .);
    PROVIDE (etext = .);

    __data_load_addr__ = etext;
    .data : AT(__data_load_addr__) ALIGN(8) {
        __data_start__ = .;
        __global_pointer$ = . + 0x800;
        *(.data)
        *(.data*)
        *(.sdata)
        *(.sdata*)

        KEEP(*(.jcr))
        KEEP(*(.dynamic))
        KEEP(*(.got*))
        KEEP(*(.got))
        KEEP(*(.gcc_except_table))
        KEEP(*(.gcc_except_table.*))

        . = ALIGN(8);
        PROVIDE(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE(__preinit_array_end = .);

        . = ALIGN(8);
        PROVIDE(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE(__init_array_end = .);

        . = ALIGN(8);
        PROVIDE(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        PROVIDE(__fini_array_end = .);

        . = ALIGN(8);
        KEEP(*crtbegin*.o(.ctors))
        KEEP(*(EXCLUDE_FILE (*crtend*.o) .ctors))
        KEEP(*(SORT(.ctors.*)))
        KEEP(*(.ctors))

        . = ALIGN(8);
        KEEP(*crtbegin*.o(.dtors))
        KEEP(*(EXCLUDE_FILE (*crtend*.o) .dtors))
        KEEP(*(SORT(.dtors.*)))
        KEEP(*(.dtors))
        . = ALIGN(8);
        __data_end__ = .;
        PROVIDE (__edata = .);
        PROVIDE (_edata = .);
        PROVIDE (edata = .);
    } > DLM

    __fast_load_addr__ = etext + SIZEOF(.data);
    __tdata_load_addr__ = etext + SIZEOF(.data) + SIZEOF(.fast);
    .tdata : AT(__tdata_load_addr__) ALIGN(8) {
        PROVIDE(__tdata_start__ = .);
        *(.tdata)
        *(.tdata.*)
        *(.gnu.linkonce.td.*)
        . = ALIGN(8);
        PROVIDE(__tdata_end__ = .);
    } > DLM

    .tbss (NOLOAD) : {
        . = ALIGN(8);
        PROVIDE(__tbss_start__ = .);
        __thread_pointer$ = .;
        *(.tbss)
        *(.tbss.*)
        *(.gnu.linkonce.tb.*)
        *(.tcommon)
        . = ALIGN(8);
        PROVIDE(__tbss_end__ = .);
    } > DLM

    __noncacheable_init_load_addr__ = etext + SIZEOF(.data) + SIZEOF(.fast) + SIZEOF(.tdata);
    .noncacheable.init : AT(__noncacheable_init_load_addr__) ALIGN(8) {
        __noncacheable_init_start__ = .;
        KEEP(*(.noncacheable.init))
        KEEP(*(.noncacheable.init.*))
        . = ALIGN(8);
        __noncacheable_init_end__ = .;
    } > DLM

    __fast_ram_init_load_addr__ = etext + SIZEOF(.data) + SIZEOF(.fast) + SIZEOF(.tdata) + SIZEOF(.noncacheable.init);
    .fast_ram.init : AT(__fast_ram_init_load_addr__) ALIGN(8) {
        __fast_ram_init_start__ = .;
        KEEP(*(.fast_ram.init))
        KEEP(*(.fast_ram.init.*))
        . = ALIGN(8);
        __fast_ram_init_end__ = .;
    } > DLM

    .bss (NOLOAD) : {
        . = ALIGN(8);
        __bss_start__ = .;
        *(.bss)
        *(.bss*)
        *(.sbss*)
        *(.scommon)
        *(.scommon*)
        *(.dynsbss*)
        *(COMMON)
        . = ALIGN(8);
        _end = .;
        __bss_end__ = .;
    } > DLM

    .noncacheable (NOLOAD) : {
        . = ALIGN(8);
        KEEP(*(.noncacheable))  /* Legacy sections, kept for backwards compatibility */
        KEEP(*(.noncacheable.non_init))
        KEEP(*(.noncacheable.non_init.*))
        . = ALIGN(8);
        __noncacheable_bss_start__ = .;
        KEEP(*(.noncacheable.bss))
        KEEP(*(.noncacheable.bss.*))
        . = ALIGN(8);
        __noncacheable_bss_end__ = .;
    } > DLM

    .fast_ram (NOLOAD) : {
        . = ALIGN(8);
        KEEP(*(.fast_ram))  /* Legacy sections, kept for backwards compatibility */
        KEEP(*(.fast_ram.non_init))
        KEEP(*(.fast_ram.non_init.*))
        . = ALIGN(8);
        __fast_ram_bss_start__ = .;
        KEEP(*(.fast_ram.bss))
        KEEP(*(.fast_ram.bss.*))
        . = ALIGN(8);
        __fast_ram_bss_end__ = .;
    } > DLM

    .heap (NOLOAD) : {
        . = ALIGN(8);
        __heap_start__ = .;
        . += HEAP_SIZE;
        . = ALIGN(8);
        __heap_end__ = .;
    } > DLM

    .stack (NOLOAD) : {
        . = ALIGN(16);
        __stack_base__ = .;
        . += STACK_SIZE;
        . = ALIGN(16);
        PROVIDE (_stack = .);
        PROVIDE (_stack_safe = .);
    } > DLM

    __scan_overlay_start = ALIGN(ADDR(.fast) + SIZEOF(.fast), @PROBEX_SCAN_OVERLAY_ALIGNMENT@);
    __scan_overlay_load = ALIGN(__fast_ram_init_load_addr__ + SIZEOF(.fast_ram.init), 8);
    OVERLAY __scan_overlay_start : NOCROSSREFS AT(__scan_overlay_load) {
        .scan_arm_swd { *(.scan_overlay.arm_swd) . = ALIGN(8); }
        .scan_arm_jtag { *(.scan_overlay.arm_jtag) . = ALIGN(8); }
        .scan_riscv { *(.scan_overlay.riscv) . = ALIGN(8); }
        .scan_cjtag { *(.scan_overlay.cjtag) . = ALIGN(8); }
        .scan_hslink { *(.scan_overlay.hslink) . = ALIGN(8); }
        .scan_hslink_swd { *(.scan_overlay.hslink_swd) . = ALIGN(8); }
        .scan_wch_sdi { *(.scan_overlay.wch_sdi) . = ALIGN(8); }
@PROBEX_SCAN_OVERLAY_SECTIONS@        .scan_wch_rvswd {
            /* Match the qualified RVSWD instruction fetch phase without
             * shifting the shared overlay base or any other scan engine. */
            . = (DEFINED(_probex_hslink_pro) && SIZEOF(.scan_hslink) != 0) ? ((24 - (__scan_overlay_start & 31)) & 31) : 0;
            *(.scan_overlay.wch_rvswd)
            . = ALIGN(8);
        }
    } > ILM

    .scan_unmapped (NOLOAD) : { KEEP(*(.scan_overlay.*)) } > ILM
    ASSERT(SIZEOF(.scan_unmapped) == 0, "Scan kernel missing an Overlay image")

    __overlay_size__ = MAX(MAX(MAX(SIZEOF(.scan_arm_swd), SIZEOF(.scan_arm_jtag)),
                               MAX(SIZEOF(.scan_riscv), SIZEOF(.scan_cjtag))),
                          MAX(MAX(SIZEOF(.scan_wch_sdi), SIZEOF(.scan_wch_rvswd)),
                              MAX(SIZEOF(.scan_hslink), SIZEOF(.scan_hslink_swd))));
@PROBEX_SCAN_OVERLAY_SIZES@    /* An empty final member has no Flash load address. Sum the image
     * sizes from the common load base, as OVERLAY packs them back to back. */
    __scan_flash_end = __scan_overlay_load
        + SIZEOF(.scan_arm_swd) + SIZEOF(.scan_arm_jtag) + SIZEOF(.scan_riscv) + SIZEOF(.scan_cjtag)
        + SIZEOF(.scan_hslink) + SIZEOF(.scan_hslink_swd) + SIZEOF(.scan_wch_sdi) + SIZEOF(.scan_wch_rvswd)
        @PROBEX_SCAN_OVERLAY_LOAD_SIZE@;
    __scan_ilm_end = ALIGN(__scan_overlay_start + __overlay_size__, 8);

    .hslink_boot_state (NOLOAD) : {
        KEEP(*(.hslink_boot_state))
    } > HSLINK_STATE

    .ahb_sram (NOLOAD) : {
        KEEP(*(.ahb_sram))
        KEEP(*(.ahb_sram.*))
    } > AHB_SRAM

    __last_addr__ = __scan_flash_end;
    __fw_size__ = __last_addr__ - __app_load_addr__;
    ASSERT((__last_addr__ - ORIGIN(FLASH)) <= LENGTH(FLASH), "ProbeX Lite exceeds Flash region")
    ASSERT(!UF2_BUILD || _start == ORIGIN(FLASH) + 4, "TinyUF2 entry must follow the four-byte signature")
    ASSERT(!UF2_BUILD || (SIZEOF(.nor_cfg_option) == 0 && SIZEOF(.boot_header) == 0),
           "TinyUF2 application must not contain ROM boot headers")

    ASSERT(__scan_ilm_end <= ORIGIN(ILM) + LENGTH(ILM) - 1K,
           "ProbeX Lite requires 1 KiB of ILM headroom")
    ASSERT(ADDR(.stack) + SIZEOF(.stack) <= ORIGIN(DLM) + LENGTH(DLM) - 1K,
           "ProbeX Lite requires 1 KiB of DLM headroom")
    ASSERT(ADDR(.ahb_sram) + SIZEOF(.ahb_sram) <= ORIGIN(AHB_SRAM) + LENGTH(AHB_SRAM) - 1K,
           "ProbeX Lite requires 1 KiB of AHB SRAM headroom")
}
