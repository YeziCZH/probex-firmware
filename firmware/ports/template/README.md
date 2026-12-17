# ProbeX MCU Porting Template (`ports/template/`)

This directory provides the minimal porting skeleton for bringing the portable ProbeX V2.0 firmware kernel ([`cmake/probex_core.cmake`](../../cmake/probex_core.cmake) + [`src/pal/probex_pal.h`](../../src/pal/probex_pal.h) + [`boards/board_hal.h`](../../boards/board_hal.h)) onto a new MCU family.

## Required Components for a New Port (`ports/<mcu>/`)

1. **`probex_pal_port.h`**:
   - Inline `probex_pal_irq_lock()` / `probex_pal_irq_unlock(state)`
   - Inline `probex_pal_cycles32_now()` / `probex_pal_cycles_now()` / `probex_pal_delay_us(us)`
   - Optional fast-RAM / non-cacheable section attributes (`PROBER_DEBUG_RAMFUNC`, `PROBER_NONCACHEABLE_BSS`)
2. **`<mcu>_pal.c`**:
   - Implements the 11 lifecycle functions declared in [`src/pal/probex_pal.h`](../../src/pal/probex_pal.h): cycle & timer frequencies, monotonic timer ticks, reset flags, optional fault-record persistence, silicon UID words, watchdog start/kick, USB peripheral init, and fatal reset.
3. **CherryUSB Device Port + `<mcu>_cdc_uart.c`**:
   - CherryUSB DCD driver matching the MCU's USB controller (High-Speed `512 B` or Full-Speed `64 B`).
   - Supply a port header (for example `probex_usb_port_config.h` passed via `-DPROBEX_USB_PORT_CONFIG_HEADER='"probex_usb_port_config.h"'`) and optionally override `PROBER_USB_VID`, `PROBER_USB_PID`, `PROBER_USB_MANUFACTURER`, `PROBER_USB_PRODUCT`, or `PROBER_USB_SERIAL_PREFIX`.
   - Implementation of [`src/usb/cdc_uart_bridge.h`](../../src/usb/cdc_uart_bridge.h) (may be a no-op stub if no target UART is exposed).
4. **Board Profile (`boards/<board>/board_profile.c`)**:
   - Implements [`boards/board_hal.h`](../../boards/board_hal.h) (`probex_board_info()`, pin acquire/park/release, SWD/`probex_wire_jtag_*` primitives, nRESET, and optional `Control 0x27` VTref/presets).
   - If the board omits 2-wire cJTAG or WCH SDI/RVSWD, pass `-DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0` (see [`src/core/probex_features.h`](../../src/core/probex_features.h)) — no stub functions are required.
5. **Memory Primitives & Build Info**:
   - Include [`src/core/probex_memory.c`](../../src/core/probex_memory.c) (portable C) or an architecture-optimized `.S` variant.
   - Provide a generated or static `probex_build_info.h` matching [`cmake/probex_build_info.h.in`](../../cmake/probex_build_info.h.in) (note `PROBER_FIRMWARE_PROFILE_ID` is encoded as a `uint8_t` field in `GET_FIRMWARE_INFO`).

## Resource & Architecture Checklist

- **CPU / Endianness**: Standard C11 with `<stdatomic.h>` (`_Atomic uint32_t`). Compiler-independent struct layout checks no longer assume 4-byte enums (`jtag_tap_context_t`).
- **USB Full-Speed (`64 B`) vs High-Speed (`512 B`)**: Both descriptors live in [`src/usb/probex_usb_descriptors.c`](../../src/usb/probex_usb_descriptors.c), and [`src/usb/probex_usb.c`](../../src/usb/probex_usb.c) dynamically inspects `usbd_get_ep_mps()` for ZLP injection.
- **SRAM Budget**: Out-of-the-box buffers (`PROBER_MAX_WIRE_PAYLOAD=8180`, `PROBER_USB_RX_QUEUE_BUFFER_COUNT=3`, `PROBER_VENDOR_TX_SLOT_COUNT=2`) use ~`60 KiB` `.bss`; small-SRAM MCUs can compile with e.g. `-DPROBER_MAX_WIRE_PAYLOAD=2044 -DPROBER_USB_RX_QUEUE_BUFFER_COUNT=2 -DPROBER_VENDOR_TX_SLOT_COUNT=2` to bring `.bss` down to ~`20 KiB` without protocol changes.
- **Extensible Tunnels (`0x06+`)**: Define `-DPROBEX_ENABLE_CUSTOM_TUNNELS=1` and implement `probex_custom_tunnel_find()` / `probex_custom_tunnel_enum()` to attach peripheral tunnels (UART/SPI/I2C/CAN/PWM/ADC/DAC) alongside `0x00–0x05`.
