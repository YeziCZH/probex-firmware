# ProbeX Cortex-M7 Port Layer (`ports/cortex_m7/`, MIMXRT1011 Blueprint)

This directory provides a complete ARMv7E-M (Cortex-M7) Platform Abstraction Layer modeled on the **NXP MIMXRT1011** (`500 MHz` Cortex-M7, `16 KiB I-Cache + 16 KiB D-Cache`, `128 KiB` FlexRAM, High-Speed `480 Mbps` USB OTG PHY).

## Why MIMXRT1011 Is the Reference Cortex-M7 Blueprint

Compared with simpler Cortex-M4 microcontrollers, i.MX RT1011 exercises every hardware feature expected on high-speed debug probes:

1. **Tight 128 KiB FlexRAM + TCM / Non-Cacheable Split ([`mimxrt1011.ld`](mimxrt1011.ld))**:
   - `ITCM (32 KiB @ 0x00000000)`: Holds critical wire routines (`PROBER_EXECUTABLE_ILM`), while bulk protocol handlers (`PROBER_DEBUG_RAMFUNC`) default to QSPI FlexSPI XIP backed by CM7's `16 KiB` L1 I-Cache (`-DPROBEX_CM7_RAMFUNC_ITCM=1` relocates everything into ITCM on `>= 256 KiB` ITCM parts such as i.MX RT1060 or STM32H7).
   - `DTCM (32 KiB @ 0x20000000)`: Holds cacheable `.data`, `tunnel_parser_t`, `g_tunnel_workspace`, and >= `4 KiB` stack headroom.
   - `OCRAM_NC (64 KiB @ 0x20200000)`: Configured Shareable Non-Cacheable via Cortex-M7 MPU region 0 inside `imxrt1011_cortex_m7_init()`, holding `32 B`-aligned CherryUSB OUT/TX buffers (`USB_NOCACHE_RAM_SECTION`) and `2048 B`-aligned ChipIdea `dQH`/`dTD` descriptor rings.
2. **USB 2.0 High-Speed `512 B` OTG + L1 D-Cache Coherency ([`imxrt1011_usb_dcd.c`](imxrt1011_usb_dcd.c), [`probex_usb_port_config.h`](probex_usb_port_config.h))**:
   - Implements the ChipIdea / FSL EHCI device controller register and `dQH`/`dTD` model natively calling `probex_usb_on_hw_bus_reset()` and `probex_usb_on_ep0_setup_precheck()`, plus `usb_dcache_clean()` / `invalidate()` / `flush()` via Cortex-M7 `SCB->DCCMVAC` / `DCIMVAC` / `DCCIMVAC`.
3. **Architecture-Generic SCS Primitives ([`probex_pal_port.h`](probex_pal_port.h), [`imxrt1011_pal.c`](imxrt1011_pal.c))**:
   - `PRIMASK` interrupt guards (`cpsid i; dsb; isb`), `DWT->CYCCNT` 500 MHz cycle timing, `GPT1` 24 MHz monotonic counter, `SRC->SRSR` W1C reset flags, `SNVS_LP->LPGPR` fault retention, `OCOTP` Unique ID, and `WDOG1` hardware watchdog.
4. **`LPUART1` CDC-ACM Bridge ([`imxrt1011_cdc_uart.c`](imxrt1011_cdc_uart.c))**:
   - Interrupt-safe polled ring-buffer implementation of [`src/usb/cdc_uart_bridge.h`](../../src/usb/cdc_uart_bridge.h) driven from the 24 MHz OSC UART root clock.

## Adapting to Other Cortex-M7 MCUs (RT1020 / RT1060 / STM32H7)

- Keep [`probex_pal_port.h`](probex_pal_port.h) as-is (all `DWT`, `SCB`, and `PRIMASK` addresses are standard ARMv7E-M CoreSight SCS registers); enable `-DPROBEX_CM7_RAMFUNC_ITCM=1` if your MCU has >= `256 KiB` ITCM.
- Replace `GPT1` / `OCOTP` / `WDOG1` / `LPUART1` in [`imxrt1011_pal.c`](imxrt1011_pal.c) and [`imxrt1011_cdc_uart.c`](imxrt1011_cdc_uart.c) with your SoC's timer, OTP UID, watchdog, and UART peripherals, and swap [`imxrt1011_usb_dcd.c`](imxrt1011_usb_dcd.c) if using Synopsys DWC2 instead of ChipIdea HS.
- Supply your board profile implementing [`boards/board_hal.h`](../../boards/board_hal.h) (GPIO SWD & JTAG scan primitives, nRESET, LED, and `probex_board_info()`).
