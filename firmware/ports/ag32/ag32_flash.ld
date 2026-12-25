/* Golden AgRV2K (AG32) FLASH Linker Script — compatible with both GNU ld and LLVM ld.lld */
OUTPUT_ARCH( "riscv" )
ENTRY( _start )

PROVIDE(FLASH_BASE = 0x80000000);
/* Conservative floor: 256 KiB on AG32VF303 (1 MiB on AG32VF407/VH407). */
PROVIDE(FLASH_SIZE = 256K);
PROVIDE(OPTBY_BASE = 0x81000000);
PROVIDE(OPTBY_SIZE = 256);
PROVIDE(ITIM_BASE  = 0x10000000);
PROVIDE(ITIM_SIZE  = 16K);
PROVIDE(SRAM_BASE  = 0x20000000);
PROVIDE(SRAM_SIZE  = 128K);
PROVIDE(ROM_BASE   = 0x00010000);
PROVIDE(ROM_SIZE   = 8K);

PROVIDE(__boot_addr = FLASH_BASE);
ASSERT(__boot_addr >= FLASH_BASE && __boot_addr < FLASH_BASE + FLASH_SIZE, "Wrong FLASH boot address");

MEMORY
{
  ROM   (rx)  : ORIGIN = ROM_BASE,   LENGTH = ROM_SIZE
  FLASH (rx)  : ORIGIN = FLASH_BASE, LENGTH = FLASH_SIZE
  SRAM  (rwx) : ORIGIN = SRAM_BASE,  LENGTH = SRAM_SIZE
  ITIM  (rwx) : ORIGIN = ITIM_BASE,  LENGTH = ITIM_SIZE
}

REGION_ALIAS("REGION_TEXT",   FLASH);
REGION_ALIAS("REGION_EXEC",   FLASH);
REGION_ALIAS("REGION_DATA",   SRAM);
REGION_ALIAS("REGION_RODATA", SRAM);

SECTIONS
{
  PROVIDE(__stack_pointer$ = SRAM_BASE + SRAM_SIZE);
  . = __boot_addr;

  .text.init __boot_addr : ALIGN(4) {
    KEEP(*(.text.entry))
    *(.text.init)
    *(.text.init.*)
    . = ALIGN(4);
  } >REGION_TEXT

  .text.itim : ALIGN(4) {
    *(.text.itim)
    *(.text.itim.*)
    . = ALIGN(4);
  } >ITIM AT >REGION_TEXT
  __itim_text_lma  = LOADADDR(.text.itim);
  __itim_text_vma  = ADDR(.text.itim);
  __itim_text_size = __itim_text_lma == __itim_text_vma ? 0 : SIZEOF(.text.itim);
  /* AG32 16 KiB I-Cache/ITIM is 4-way shared: keep <= 12 KiB ITIM so >= 1 way (4 KiB) remains I-Cache for Flash XIP. */
  ASSERT(__itim_text_size <= 12288, "Error: .text.itim exceeds 12 KiB safe Flash-XIP I-Cache headroom")

  .text.sram : ALIGN(4) {
    *(.text.sram)
    *(.text.sram.*)
    *wch_rvswd.c.o*(.text.wch_rvswd_data1_triple* .text.wch_rvswd_exchange* .text.wch_rvswd_batch*)
    *riscv_dtm_batch.c.o*(.text.riscv_dtm_rvswd_data1_stream* .text.riscv_dtm_direct_data0_stream*)
    *board_profile.c.o*(.text.probex_wch_rvswd_* .text.probex_swd_mem_ap_burst* .text.probex_swd_exchange* .text.probex_arm_jtag_scan* .text.probex_board_info*)
    *tunnel_arm_monitor.c.o*(.text.tunnel_arm_periodic_dump_handle* .text.arm_monitor_ticks* .text.probex_store_le*)
    *arm_dap.c.o*(.text.arm_dap_sample_* .text.dap_burst* .text.dap_word* .text.probex_store_le*)
    *arm_jtag.c.o*(.text.arm_jtag_sample_* .text.arm_jtag_exchange* .text.arm_jtag_selected* .text.arm_jtag_active* .text.dr_frame* .text.instruction*)
    *ag32_pal.c.o*(.text.probex_pal_timer_ticks* .text.probex_pal_cycles_hz* .text.probex_pal_cycles_now*)
    *probex_usb.c.o*(.text.probex_usb_protocol_reset_pending*)
    *ag32_arm_stream.c.o*(.text.drain_fpga* .text.stream_crc* .text.encode_*)
    *ag32_usb_dcd.c.o*(.text*)
    *usb_dc_chipidea.c.o*(.text*)
    . = ALIGN(4);
  } >SRAM AT >REGION_TEXT
  __sram_text_lma  = LOADADDR(.text.sram);
  __sram_text_vma  = ADDR(.text.sram);
  __sram_text_size = __sram_text_lma == __sram_text_vma ? 0 : SIZEOF(.text.sram);

  .flash : ALIGN(4) {
    *(.flash)
    *(.flash.*)
    . = ALIGN(4);
  } >FLASH

  .text : ALIGN(4) {
    *(.text*)
    . = ALIGN(4);
  } >REGION_EXEC AT >REGION_TEXT
  __exec_text_lma  = LOADADDR(.text);
  __exec_text_vma  = ADDR(.text);
  __exec_text_size = __exec_text_lma == __exec_text_vma ? 0 : SIZEOF(.text);

  .preinit_array : ALIGN(4) {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } >REGION_EXEC AT >REGION_TEXT

  .init_array : ALIGN(4) {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
  } >REGION_EXEC AT >REGION_TEXT

  .fini_array : ALIGN(4) {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } >REGION_EXEC AT >REGION_TEXT

  .data : ALIGN(4) {
    *(.data*)
    *(.got*)
    . = ALIGN(4);
  } >REGION_DATA AT >REGION_TEXT
  __data_lma  = LOADADDR(.data);
  __data_vma  = ADDR(.data);
  __data_size = __data_lma == __data_vma ? 0 : SIZEOF(.data);

  .rodata : ALIGN(4) {
    *(.rodata*)
    . = ALIGN(4);
  } >REGION_RODATA AT >REGION_TEXT
  __rodata_lma  = LOADADDR(.rodata);
  __rodata_vma  = ADDR(.rodata);
  __rodata_size = __rodata_lma == __rodata_vma ? 0 : SIZEOF(.rodata);

  .sdata : ALIGN(4) {
    __global_pointer$ = . + 0x800;
    *(.sdata* .srodata*)
    . = ALIGN(4);
  } >REGION_DATA AT >REGION_TEXT
  __sdata_lma  = LOADADDR(.sdata);
  __sdata_vma  = ADDR(.sdata);
  __sdata_size = __sdata_lma == __sdata_vma ? 0 : SIZEOF(.sdata);

  .bss (NOLOAD) : ALIGN(4) {
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
  } >REGION_DATA
  __bss_vma  = ADDR(.bss);
  __bss_size = SIZEOF(.bss);

  .sbss (NOLOAD) : ALIGN(4) {
    *(.sbss*)
    . = ALIGN(4);
  } >REGION_DATA
  __sbss_vma  = ADDR(.sbss);
  __sbss_size = SIZEOF(.sbss);

  .noinit (NOLOAD) : ALIGN(4) {
    *(.noinit*)
    . = ALIGN(4);
  } >REGION_DATA

  .tdata : ALIGN(4) {
    _tls_data = .;
    *(.tdata*)
    . = ALIGN(4);
  } >REGION_DATA AT >REGION_TEXT

  .tbss (NOLOAD) : ALIGN(4) {
    *(.tbss*)
    . = ALIGN(4);
  } >REGION_DATA

  . = ALIGN(4);
  end = .;
  __malloc_start = .;

  PROVIDE(__stack_size = 0x1000);
  .stack (NOLOAD) : {
    ASSERT((__malloc_start + __stack_size < SRAM_BASE + SRAM_SIZE), "Error: Not enough SRAM for stack");
  } >REGION_DATA
}
