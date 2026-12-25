![ProbeX — Open USB protocol and portable debug firmware](firmware/docs/figures/probex-header.svg)

[简体中文](README.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [Porting guide](firmware/ports/template/README.md) · [Downloads](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**One USB debug probe for Arm, RISC-V, WCH, FPGAs and peripheral fixtures.**

ProbeX is an open USB debug protocol with a portable C11 firmware core. Host developers can reuse one communication layer across probes. Hardware developers can bring the core to their own MCU.

## Why ProbeX?

Embedded engineers, silicon bring-up teams, and hardware test benches often end up juggling a desk full of single-purpose tools: an Arm SWD dongle, a RISC-V JTAG/cJTAG probe, a proprietary WCH adapter, an FTDI cable for FPGAs, and a separate USB-to-UART converter.

ProbeX brings these tools together over one USB connection. The probe tells the host which features are available when it connects.

- **Six debug transports and raw scans.** Use Arm SWD / JTAG, RISC-V JTAG / two-wire cJTAG (OScan1), or WCH single-wire SDI / two-wire RVSWD. FPGA tools and custom TAP chains can use raw JTAG and cJTAG scans directly.
- **Peripherals and test fixtures.** Read target logs over USB CDC, access external NOR flash over SPI, or use GPIO for pin control, timed pulses and edge capture. [Ordered GPIO and SPI operations](firmware/docs/ProbeX-GPIO-Protocol.md) let a fixture coordinate pin changes with data transfers.
- **Efficient bulk access.** The host submits a task and the probe executes the individual bus transactions locally, reducing USB round trips for memory transfers, register snapshots, bidirectional SEGGER RTT and live sampling.

## How one protocol serves different probes

**Discover capabilities at connection time.** The host queries available interfaces, clock rates and transfer limits. An onboard RISC-V probe and a general-purpose probe with peripheral interfaces share session management, request matching and error handling.

**Extend the protocol through tunnels.** Each logical tunnel has its own identifier, version and command set. Firmware can [advertise a custom tunnel and provide a handler](firmware/src/protocol/tunnel_dispatch.c) for a new peripheral. Existing clients can keep using the tunnels they know. See the [wire specification](firmware/docs/ProbeX-Protocol.md) to build a host client.

## Measured Performance Highlights

These measurements use reference hardware and report USB payload throughput. Results vary by probe, target, clock and access method. WCH figures use a reference EVK. The SDI frequency is a timing reference.

![ProbeX USB Measured Throughput Benchmarks](firmware/docs/figures/probex-throughput-en.svg)

| Workload | Interface & Clock | Measured Result | Notes |
|---|---|---|---|
| **Raw Bitstream Scan** | 30 MHz | **3.48 MB/s** (4-wire JTAG) · **1.06 MB/s** (2-wire cJTAG) | High-speed FPGA bitstream loading and raw TAP scanning |
| **Arm SRAM & SEGGER RTT** | 30 MHz | SWD **2.32 / 2.31 MB/s** · JTAG **2.00 / 1.99 MB/s** | SWD SEGGER RTT reaches **2.01 / 1.96 MB/s** (Up/Down) |
| **Pico 2 · USB FS · SRAM read / write** | 30 MHz | SWD **1.069 / 0.881 MB/s** · JTAG **1.069 / 0.880 MB/s** | STM32F103ZET6, two queued 4 KiB requests, including USB |
| **Pico 2 · USB FS · Periodic sampling** | 30 MHz | SWD **200 kSa/s** · JTAG **250 kSa/s** | One 32-bit variable, nearly 6 million samples per run with zero loss |
| **AG32 FPGA · USB FS · SRAM read / write** | 20 MHz | SWD **1.017 / 0.905 MB/s** · JTAG **1.020 / 0.905 MB/s** · RVSWD **622 / 625 kB/s** | Single-core `AG32VF407` + 1,576-LUT on-chip FPGA (`STM32F103ZET6` / `CH32V467`), including USB |
| **AG32 FPGA · USB FS · Paced sampling (`0x10`)** | 20 MHz | SWD **200 kSa/s** uncompressed (**0.00 ns** HW grid jitter) · up to **300 kSa/s** adaptive | 80 MHz FPGA hardware loop + 512w M9K FIFO (`12.5 ns` STM32 64 MHz DWT stdev, zero loss) |
| **RISC-V Memory & SEGGER RTT** | 30 MHz | 4-wire JTAG **1.85 / 1.82 MB/s** · cJTAG **627 / 628 kB/s** | 4-wire JTAG SEGGER RTT reaches **1.47 / 1.49 MB/s** (Up/Down) |
| **WCH QingKe Debug** | 24 MHz / 10 MHz | RVSWD **700.6 kB/s** (CH32X315) · SDI **76.6 kB/s** | Supports live in-session SDI → RVSWD switch |
| **16-register snapshots** | 30 MHz | Arm SWD **518 µs** · Arm JTAG **517 µs** · RISC-V JTAG **584–632 µs** | Arm results are median times for one batch of Cortex-M R0–R15 reads on akaLink Lite |
| **Free-running capture** | 30 MHz | SWD **381,100 samples/s** · RISC-V JTAG **202,847 samples/s** | One 4 B word per sample. Four discontiguous RISC-V regions totaling 16 B reached **49,536 sets/s** |

## Supported hardware

| Board | Debug and peripherals | Wiring and updates |
|---|---|---|
| **HSLink Pro v1.0 / v1.2.1 / v1.3.1** | All six transports, nRESET, SPI, UART | VTref 1.7–5.0 V. Keep CherryUF2 |
| **HPM5301EVK Lite** | All six transports, SPI, GPIO, UART | Fixed 3.3 V, TinyUF2 or XIP |
| **HPM5300EVK** | All six transports, SPI, GPIO, UART | Fixed 3.3 V, TinyUF2 or XIP |
| **ProbeX OB** (`HPM5100EVKRevB`) | RISC-V JTAG / cJTAG, UART | Onboard probe, TinyUF2 |
| **akaLink Lite** | All six transports, nRESET, UART | UART shares TDI/TDO pins, TinyUF2 |
| [**Raspberry Pi Pico 2 (RP2350)**](firmware/ports/rp2350/README.md) | Arm SWD / JTAG, RISC-V JTAG / cJTAG, WCH SDI / RVSWD | Fixed 3.3 V, nRESET, UART0, USB Full Speed · BOOTSEL, standalone UF2 |
| [**AGM AG32 (`AG32VF303` / `VF407` / `VH407`)**](firmware/ports/ag32/README.md) | Arm SWD / JTAG, RISC-V JTAG, WCH SDI / RVSWD | Fixed 3.3 V, nRESET, UART0, I2C0, USB Full Speed · 2K-LUT on-chip FPGA (or 0-LUT GPIO fallback), `L100` / `L48` / `Q32` single-file `.bin` |

## Turn a Pico 2 into a debug probe

Pico 2 is the first ProbeX board with **USB Full Speed (12 Mbit/s)**. Three wires are enough for SWD on a 3.3 V STM32 board.

1. Download `ProbeX-Pico2-RP2350.uf2` and its `.sha256` file from [Releases](https://github.com/probex-embedded/probex-firmware/releases).
2. Hold BOOTSEL while plugging in USB, release the button and drag the UF2 onto the new drive. The board reboots as **ProbeX Pico 2**.
3. Power the target separately. Connect GND to GND, GP3 to SWDIO and GP4 to SWCLK. See the [pinout for JTAG, WCH and UART](firmware/ports/rp2350/README.md#接线).

## Turn an AG32 into an FPGA-accelerated debug probe

AG32 (`AG32VF303` / `AG32VF407` / `AG32VH407`, `AGRV2K` die) pairs a single-core RV32IMAFC MCU with a 2,112-LUT / 4-M9K on-chip FPGA. Prebuilt bitstreams for **LQFP100 (`L100`)**, **LQFP48 (`L48`)**, and **QFN32 (`Q32`)** are embedded directly into `probex.bin` — **no AGM Supra install required**.

1. Download or build `probex.bin` for your package (`-DAG32_PACKAGE=l100|l48|q32`, fits inside `256 KiB` `AG32VF303` Flash).
2. Flash to `0x80000000` with `probe-rs` or `openocd`. On cold boot the MCU auto-loads the embedded FPGA bitstream and enumerates as **ProbeX AG32 FPGA** (`PXAG-...`).
3. Need custom pins without Supra? Remap all 8 debug pads in pure C via `PIN_MUX`, or select `-DAG32_BITSTREAM_MODE=gpio-allpins` for the 0-LUT 200 MHz ITIM GPIO bit-bang backend. See the [AG32 setup, wiring, pin-remapping and `0x10` guide](firmware/ports/ag32/README.md) ([简体中文](firmware/ports/ag32/README.zh-CN.md)) and [open-source FPGA RTL](fpga/ag32_fpga/README.md).

## HPM quick start

1. Check your model, voltage levels and bootloader in the [board and wiring guide](firmware/README.md).
2. Download the image bundle from the [latest release](https://github.com/probex-embedded/probex-firmware/releases/latest) and verify its checksum.
3. If the matching UF2 loader is installed, enter bootloader mode, copy the correct `.uf2` file to the mounted drive and wait for reboot. Use only UF2 application updates on HSLink Pro. Writing an XIP image overwrites the existing bootloader.

## Automated builds

Choose a branch in [Build firmware](https://github.com/probex-embedded/probex-firmware/actions/workflows/firmware.yml) and select **Run workflow**. Download the artifact for your board, extract it and run `sha256sum -c *.sha256`.

- **Pico 2** — `ProbeX-Pico2-RP2350` contains the UF2 and its checksum.
- **AG32 (Linux & Windows CI)** — `ProbeX-AG32-*` builds `l100`, `l48`, `q32` (FPGA mode) and `l100` (`gpio-allpins` 0-LUT mode) on both `ubuntu-24.04` and `windows-latest`, verifying `<= 256 KiB` Flash, `<= 12 KiB` ITIM and `.text.sram` placement.
- **HPM53xx** — `ProbeX-HPM53xx-…-images` contains the image ZIP and its checksum. The ZIP includes seven applications, four bootloaders and per-file checksums.

Firmware changes on pull requests and the default branch trigger builds. Artifacts expire after 30 days. Pushing a new `vMAJOR.MINOR.PATCH` tag sets the firmware version and publishes the Pico 2 UF2, HPM ZIP and their checksums to GitHub Releases.

## Bring ProbeX to another MCU

The [shared core](firmware/src/) handles sessions, command routing and target operations for Arm, RISC-V and WCH. A port supplies timing, interrupts and USB support through the [platform interface](firmware/src/pal/probex_pal.h). The [board interface](firmware/boards/board_hal.h) controls pins, electrical capabilities and scan operations.

Build the core as a static library with the [template port](firmware/ports/template/README.md). Set `CHERRYUSB_DIR` to a local CherryUSB checkout. This build needs no board SDK.

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

See the [Cortex-M7 example](firmware/ports/cortex_m7/README.md) for a cross-build. Run `./scripts/check_portability.sh` from `firmware/` to check feature combinations and run offline tests.
