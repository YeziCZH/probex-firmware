# ProbeX Firmware

[English](README.md) | [简体中文](README.zh-CN.md)

The [ProbeX USB protocol](docs/ProbeX-Protocol.md) defines how hosts communicate with debug probes. A portable C11 core handles sessions, command dispatch and target access. To bring it to another MCU, start with the [porting template](ports/template/README.md) and implement the platform, USB and board interfaces.

Using a Raspberry Pi Pico 2? Start with the [installation and wiring guide](ports/rp2350/README.md).  
Using an AGM AG32 (`AG32VF303` / `AG32VF407` / `AG32VH407`)? Start with the [AG32 FPGA-accelerated port guide](ports/ag32/README.md) ([简体中文](ports/ag32/README.zh-CN.md)).

This guide covers wiring, features and installation for the HPM53xx reference port. Available tunnels vary by board. Discover them at connection time.

---

## Why ProbeX

- **All-in-One Interfaces on a Single USB Cable**:
  - **Arm**: SWD & JTAG
  - **RISC-V**: 4-wire JTAG, 2-wire cJTAG (OScan1), WCH single-wire SDI & WCH 2-wire RVSWD
    - WCH SDI and RVSWD advertise ProgBuf word access. For explicit ProgBuf reads and writes, the ProbeX host uses 32-bit accesses when both address and length are multiples of four and byte accesses otherwise.
  - **Raw Scan**: Raw JTAG & Raw cJTAG for FPGAs and custom TAP chains
  - **Peripherals**: Hardware-isolated CDC ACM UART bridge, plus SPI (`0x11`) and GPIO (`0x12`) fixture tunnels
- **Measured End-to-End Throughput** (USB net payload on 360 MHz reference hardware):
  - **Arm**:
    - **Arm SWD (30 MHz)**: SRAM `2.32 / 2.31 MB/s` (R/W) · SEGGER RTT `2.01 / 1.96 MB/s` (Up/Down) · Live capture `381 kS/s`
    - **Arm JTAG (30 MHz)**: SRAM `2.00 / 1.99 MB/s` (R/W) · SEGGER RTT `1.71 / 1.68 MB/s` (Up/Down) · OpenOCD Raw JTAG `862 kB/s`
  - **RISC-V**:
    - **RISC-V 4-Wire JTAG (30 MHz)**: SBA SRAM `1.85 / 1.82 MB/s` (R/W) · SEGGER RTT `1.47 / 1.49 MB/s` (Up/Down) · Live capture `202.8 kS/s`
    - **RISC-V 2-Wire cJTAG (30 MHz TCKC)**: SBA SRAM `627 / 628 kB/s` (R/W) · SEGGER RTT `557 / 568 kB/s` (Up/Down) · Live capture `75.7 kS/s`
    - **WCH RVSWD (24 MHz)**: `700.6 kB/s` on CH32X315 · `575.1 kB/s` on CH32V407 · Single-session SDI → RVSWD switch
    - **WCH SDI (10 MHz)**: `76.6 kB/s` on CH32X315 · All 22 clock steps verified · Bypass acceleration & interface regs
  - **Raw Scan (30 MHz)**: `3.48 MB/s` (4-wire Raw JTAG) · `1.06 MB/s` (2-wire Raw cJTAG)
- **Live Observation & High-Efficiency Debugging**:
  - Hardware-timed periodic memory capture (up to 16 non-contiguous regions, non-intrusive)
  - Ordered Cortex-M & RISC-V register/CSR batches (16-register reads in ~`0.52 ms` on Arm and `0.58–0.63 ms` on RISC-V)
  - CMSIS-Pack DFP wire batching (SWDv2 `TARGETSEL`, DPv3 APv2, 64-bit MEM-AP, `__errorcontrol`)
  - Transactional hardware breakpoints, watchpoints, RAM `EBREAK`, and one-shot `STEP_PAST`
- **Effortless Deployment**:
  - Driverless WinUSB on Windows (MS OS 2.0)
  - Drag-and-drop `.uf2` firmware updates via `HPMBOOT` — no external programmer needed

---

## Typical Use Cases

| Scenario | Recommended Hardware | What You Get |
|---|---|---|
| **Multi-MCU Engineering Bench** | **HSLink Pro** (1.7–5.0 V auto-level) or **HPM5301EVK Lite** (3.3 V) | Debug Arm Cortex-M, HPM/GD32 RISC-V, and WCH CH32 targets with one probe, while viewing target UART logs over the same USB cable. |
| **Non-Intrusive Runtime Observation** | Arm SWD/JTAG or RISC-V JTAG/cJTAG | Stream **SEGGER RTT** at `1.5–2.0 MB/s` and sample up to 16 memory variables at up to `381 kS/s` without halting the CPU. |
| **FPGA & External Flash Programming** | **HPM5301EVK Lite** / **HPM5300EVK** (Raw JTAG + SPI `0x11`) | Load FPGA bitstreams via `openFPGALoader -c probex` (`3.48 MB/s`), or program SPI NOR and passive-serial FPGAs directly over phased DMA SPI + `CDONE`/reset pins. |
| **Production Test & Hardware Fixtures** | EVK boards with SPI `0x11` + GPIO `0x12` | Control reset/D-C/strap pins, capture signal edges, and execute ordered GPIO + SPI sequences over the same USB session. |
| **Onboard Eval-Kit Debugger** | **ProbeX OB** (`HPM5100EVKRevB`) | Ready-to-use onboard RISC-V JTAG/cJTAG debugger with UART2 bridge and drag-and-drop UF2 upgrades. |

---

## Core Debug Primitives (Built Into Firmware)

Rather than forcing GDB servers, IDEs, or automation scripts to micromanage dozens of low-level bus transactions over USB, ProbeX executes core-level debug operations directly on the probe — cutting round-trip latency, preventing stale-state race conditions, and exposing exact capabilities via `GET_NATIVE_DEBUG_CAPS`:

### Arm Cortex-M Primitives

| Primitive | What It Does on the Probe |
|---|---|
| **Run Control & Halt Snapshots** | Halt, wait-for-halt, and `stop_id`-guarded resume/step (rejecting stale commands if the core already moved), returning `CPUID`, `DHCSR`, `DFSR`, `PC`, and `stop_id` in one reply. |
| **Transactional FPB / DWT Points** | Query comparator slots and install/remove FPB execution breakpoints and DWT R/W/RW watchpoints with readback verification, temporary halt/auto-resume, and cached receipt lookup on lost packets. |
| **Ordered Core Register Batch** | Read or write up to 16 mixed core & FPU registers—or read up to **32 registers** in a read-only batch (`GET_DFP_CAPS` bit 14, enabled on HSLink Pro, akaLink Lite, HPM5301EVK Lite and HPM5300EVK with banked MEM-AP SWD/JTAG fast paths)—in one USB round-trip (akaLink Lite at 30 MHz, median for R0–R15: **518 µs** over SWD and **517 µs** over JTAG), with automatic FPU detection (`MVFR0`) and `DCRDR` save/restore. |
| **CMSIS-Pack DFP Wire Batching** | Execute bounded sequences with SWDv2 `TARGETSEL`, DPv3 APv2, 8/16/32/64-bit extended MEM-AP, explicit multi-TAP JTAG chains, and recoverable `__errorcontrol` fault handling. |

### RISC-V Primitives (RV32 / RV64)

| Primitive | What It Does on the Probe |
|---|---|
| **Halted RV32 capture** | JTAG and cJTAG share DM commands. A snapshot (`0x3C`) returns the cause, eight registers and up to eight CFI-authorized stack pairs. A vector read (`0x3B`) returns selected GPRs and up to 32 CPU-addressed RAM spans. A pointer walk (`0x3D`) combines root reads with up to three indirect loads per path under one save/restore. For the currently selected hart with verified RV32 width, including in a multi-hart session, `WAIT_STOP_SNAPSHOT` (`0x3E`, bit 63) returns registers and authorized stack pairs in the USB exchange that detects the halt. Repeated requests can include a bounded pointer walk when registers and stack pairs match. Each capture reads fresh target data. |
| **Hart Control & Trigger-Attributed Stop** | Multi-hart select, halt, resume, step, reset, and `WAIT_HART_STOP` returning `dpc`, `dcsr`, and matched trigger evidence while safely saving/restoring `tselect`. |
| **RV32 Trigger & RAM SW Breakpoints** | Transactional install/remove of 1–4 slot hardware trigger chains (with tamper conflict detection), candidate-slot evidence reads, and compare-and-swap 16/32-bit RAM `EBREAK` breakpoints with guarded `FENCE.I`. |
| **One-Shot `STEP_PAST` Over Breakpoints** | Temporarily disables a hit execute trigger, single-steps with interrupts masked, re-enables the trigger, and stays halted in **1 USB request instead of 8** (10–33% lower step latency), with idempotent receipt lookup. |
| **Ordered GPR & CSR Batches** | Mixed read/write batches for GPRs and up to 16 ordered CSRs across RV32/RV64 (`0.58–0.63 ms` per 16 registers), with preflight validation and `misa` ordering guards. |
| **Atomic Reset & Exact MMIO Access** | Non-blocking reset transactions (NDM / TAP / Hart / SoC-register / GPCR) with optional halt for NDM and Hart, guarded `FENCE.I`, and no-replay **Exact** memory R/W that reports exact completed item counts on fault. |

**HPM5300 RV32 snapshots.** The default build pipelines DATA0 and COMMAND on a bound packed JTAG or cJTAG scanner. The probe checks ABSTRACTCS before consuming each result. Low rates (up to 1 MHz) and unsupported chains use the regular DMI path. The build checks that the snapshot handlers and register pipeline run in ILM and that the startup routines can execute before the copy.

For USB timing diagnostics, build with `-DPROBEX_USB_STOP_TRACE=ON` (off by default). The 48-entry UST1 trace records OUT, dispatch completion, IN submission and IN completion.

---

## Supported Hardware

| Hardware | Debug Transports | Electrical & Peripherals | Firmware Format |
|---|---|---|---|
| **HSLink Pro v1.0 / v1.2.1 / v1.3.1** | All 6 (Arm SWD/JTAG, RISC-V JTAG/cJTAG, WCH SDI/RVSWD) + `nRESET` + SPI2 | External VTref sensing (`1.7–5.0 V`), `1.8/2.5/3.3/5.0 V` & `Auto` level presets, RGB status LED, UART2 CDC. | **`.uf2` (CherryUF2, required)** |
| **HPM5301EVK Lite** | All 6 | Fixed 3.3 V I/O (`3.0–3.6 V`, no VTref sense), UART3 CDC, **SPI `0x11`** (inst 0; optional ext QSPI inst 1), **GPIO `0x12`**. | `.uf2` (TinyUF2) / `flash_xip` |
| **HPM5300EVK** | All 6 | Fixed 3.3 V EVK rail, UART3 CDC, **SPI `0x11`** (inst 0), **GPIO `0x12`**. | `.uf2` (TinyUF2) / `flash_xip` |
| **ProbeX OB** (`HPM5100EVKRevB`) | RISC-V JTAG & cJTAG (OScan1) | Onboard RISC-V debugger with UART2 CDC (Arm & WCH disabled). | `.uf2` (TinyUF2) |
| **akaLink Lite** | Arm SWD/JTAG, RISC-V 4-wire JTAG & cJTAG (OScan1), raw JTAG/cJTAG, WCH SDI &amp; RVSWD | Target 20-pin `J103` via SN74LVC1T45 level translators: fixed 3.3 V A-side and target `VTref` B-side, `VTref` ADC sense (`PB10`, 5.1k/5.1k divider, `1.7–5.0 V`) with loss detection, `nSRST` via `PA26`/Q104, status LEDs (`PB11`/`PB12`), UART2 CDC (`PA08`/`PA09`) shared with TDI/TDO. No programmable target supply. | .uf2 (TinyUF2) / `flash_xip` |
| [**Raspberry Pi Pico 2 (RP2350)**](ports/rp2350/README.md) | Arm SWD / JTAG, RISC-V JTAG / cJTAG, WCH SDI / RVSWD | Fixed 3.3 V, nRESET, UART0, USB Full Speed | BOOTSEL, standalone UF2 |
| [**AGM AG32 (`AG32VF303` / `VF407` / `VH407`)**](ports/ag32/README.md) | Arm SWD / JTAG, RISC-V JTAG, WCH SDI / RVSWD | Fixed 3.3 V, nRESET, UART0, I2C0, USB Full Speed, 8-pin C `PIN_MUX` + 0-LUT GPIO fallback | Single-file `.bin` (`L100` / `L48` / `Q32`, embedded FPGA bitstream) |

**Pico 2 is the first ProbeX board with USB Full Speed.** At 30 MHz, two queued 4 KiB transfers to STM32F103ZET6 SRAM reached **1.069 MB/s read and 0.881 MB/s write** over SWD, including USB. JTAG reached **1.069 MB/s read and 0.880 MB/s write**.

HPM53xx release builds use FGPIO scans. [The release packager](scripts/package_release.sh) checks the backend recorded by CMake and includes it in the release manifest.

**HPM5300EVK and HPM5301EVK Lite** share the FGPIO sampler for four-wire RISC-V JTAG. For a single 4-byte region, short, multi-frame and open-ended captures can use GPTMR1 when the clock and period permit. Both boards default to four buffers. To emulate Lite on the HPM5300EVK's HPM5361, set both `PROBEX_BOARD` and `BOARD` to `hpm5300evk` to preserve its clock setup and board identity.

**ProbeX Lite** is the product family. HSLink Pro (`hslink_pro`, profile 3) and akaLink Lite (`akalink_lite`, profile 6) share this USB product name. Use the board profile to select firmware and check `ENUM_TUNNELS` for peripheral support.

HSLink Pro v1.0, v1.2.1 and v1.3.1 share the `hslink_pro` UF2. Firmware reads the upper 24 bits of eFuse (OTP word 70). HSLink Pro v1.3.1 requires `0x010301`. Other 1.3.x revisions keep the target port disabled. A blank version selects the v1.0 configuration.

On v1.0, R13 connects the level translators directly to `TRANS_VCC`. There is no separate `PORT_EN`. Firmware still checks VTref against the translator voltage. Closing the port stops communication but cannot electrically isolate the target pins. Target power on PA31 stays off.

On v1.3.1, `ADC_TVCC` (`PB09`) samples `TVCC_OUT` after the `P_EN` (`PY00`) switch rather than `TRANS_VCC`, while `PORT_EN` moves to `PA31` and `UART_EN` to `PA04`. Firmware enables `P_EN` after settling when a fixed preset is selected or when `Auto` detects a valid external VTref, and latches `P_EN` off on sustained voltage loss while the port is active. On v1.0 and v1.2.1, `P_EN` stays off.

After cJTAG, the first four-wire JTAG configuration that requests a TAP reset also clocks TMS high for 23 cycles and low for one cycle before discovery. This returns the target from OScan1 to four-wire operation without toggling nRESET. Releasing the pins or reopening the USB session preserves the pending synchronization.

**HSLink Pro external SPI** uses SPI2 as logical instance 0 on the debug connector. Connect TCK (PB11) to SCLK, TDI (PB13) to MOSI, TDO (PB12) to MISO and TMS (PA29) to active-low CS. Connect ground and VTref. Release the debug session before opening SPI. The default firmware supports single-lane SPI modes 0–3, DMA, full and half duplex, held CS and phased transfers. Dual/quad I/O and FPGA configuration GPIO are unavailable.

**ProbeX Lite (akaLink Lite)** shares the HSLink Pro FGPIO scan engines. Four-wire JTAG supports 100 and 500 kHz and 1, 2, 3, 4, 5, 8, 10, 12, 15, 18, 20 and 30 MHz. Arm SWD uses 100 and 500 kHz and 1, 2, 3, 4, 8, 10, 12, 15, 18, 20 and 30 MHz. Arm SWD, Arm JTAG, RISC-V JTAG and cJTAG OScan1 span 100 kHz to 30 MHz. WCH SDI reference clocks span 100 kHz to 9 MHz and short-frame RVSWD spans 100 kHz to 20 MHz. Raw JTAG and cJTAG are also available. Use J103.7 for SWIO and J103.9 for SWCLK. The default akaLink Lite build targets TinyUF2.
```sh
cmake -S . -B build/akalink-lite-uf2 -G Ninja -DCMAKE_BUILD_TYPE=Release -DTOOLCHAIN=nds-gcc \
      -DPROBEX_BOARD=akalink_lite -DBOARD=hpm5301evklite -DHPM_BUILD_TYPE=flash_uf2
cmake --build build/akalink-lite-uf2
```

akaLink Lite keeps low-speed JTAG, cJTAG and SWD scan loops in ILM. Auto loads the kernel for each actual rate attempted, including retries. Fixed rates use the same selector. One ILM slot holds one optimized kernel image at a time. SDI shares one timing kernel across rates. Unlike HPM5301EVKLite, J103 cannot expose a complete hardware SPI bus. PA27/PA28 offer SPI1 SCLK/MISO, while PA08/PA09 only offer SPI3 chip selects.

<a id="akalink-lite"></a>

**akaLink Lite indicators** (application firmware)

| Blue LED1 (PB11) | Yellow LED2 (PB12) | Meaning |
|---|---|---|
| Off | Off | USB is not configured |
| Slow blink (1 Hz) | Off | Waiting for a stable target reference |
| Solid | Off | Ready for debug |
| Solid | Pulsing | Debug scans. A short burst lights LED2 for 80 ms. Continuous scans alternate 80 ms on and off. |
| Off | Solid | ADC fault or sustained out-of-range VTref. Check J103.1 and ground. |

Below 0.5 V the indicator treats VTref as absent. The debug interlock still requires 1.7–5.0 V. CDC traffic alone does not trigger LED2.

**USB update** — In ProbeX Desktop, select the akaLink Lite board by serial number and choose **Enter UF2 Bootloader**. Check that `HPMBOOT/INFO_UF2.TXT` identifies `akalink_lite`, then copy `build/akalink-lite-uf2/output/probex.uf2` to that volume. Wait for automatic reboot. PA09 is TDO, so the EVK button procedure does not apply.

**First installation** — Use `boot/akalink_lite_bootloader.bin` from the release ZIP or build the loader separately.
```sh
cmake -S uf2_boot -B build/boot-akalink-lite -G Ninja -DUF2_BOOT_BOARD=akalink_lite -DCMAKE_BUILD_TYPE=Release
cmake --build build/boot-akalink-lite
```

Back up the probe first. Program `build/boot-akalink-lite/output/akalink_lite_bootloader.bin` at `0x80000000` and the `flash_uf2` application `probex.bin` at `0x80020000`. Without a valid application signature the loader exposes `HPMBOOT` automatically. A standalone `flash_xip` image overwrites the loader.

akaLink Lite treats three consecutive missing or out-of-range VTref samples (5 ms polling interval) as a loss of reference. It releases debug pins and reset, and requires two consecutive in-range readings before enabling debug at startup or after a loss.
The upstream `application_5301` firmware targets HPM5301, and the akaLink Lite board uses `HPM5301IEG1`, matching the SDK configuration used here. The akaLink Lite BOM has no external flash memory even though the upstream `Flash_Memory_Map.md` describes one. The upstream LED documentation also mentions a 10k/10k `VTref` divider; the schematic uses 5.1k/5.1k (`R117`/`R133`), which this port follows.

**ProbeX OB formal ceiling (FGPIO release): four-wire JTAG `30 MHz`; cJTAG OScan1 `25 MHz`.** The 30 MHz JTAG release gate is the ProbeX OB + HPM5100EVK profile: one 4 B region, 5 us period (`200 kHz`), 480 samples/frame, two independent 2,000,000-sample runs, zero late frames and all intervals within ±5%. The release packager also requires every paced-sampling hot symbol to remain in ILM/RAM.

ProbeX OB and Lite share the RV32 native debug commands and continuous JTAG/cJTAG sampler. On OB, Control `0x2A` advertises only RISC-V JTAG and cJTAG. For a single 4-byte region at 30 MHz JTAG and a 5 µs period, a finite capture of at least two samples that fits in one negotiated reply uses the timer to fill that reply. Multi-frame and open-ended captures retain the OB streaming path with eight buffers by default.

### Wiring & Safety Notes

- **HSLink Pro**: Always update via `.uf2` on `HPMBOOT` to preserve the onboard CherryUF2 bootloader. For WCH targets, wire `SWIO` to `J1.7` (a ~`1 kΩ` pull-up is recommended for SDI), `SWCLK` to `J1.9` (for RVSWD), plus `VTref` and `GND`. The 22 kΩ PA29 pull-up is on the MCU side of the translator. If the target already has a weak pull-up, the probe can detect a slow rising edge and briefly drive high during transmission. The tested CH32X315 connected without an added resistor. Target replies still require a target-side pull-up. This feature cannot support a floating line. On CH32X315 and CH32V407, all seven SDI rates (100 kHz to 9 MHz) and eight RVSWD rates (100 kHz to 20 MHz) passed attach, halt, step and resume tests.
- WCH SDI and RVSWD use the chip ID to enable SRAM batching across all 64 KiB on CH32X315 and 200 KiB on CH32V407VET6. Unknown IDs and addresses outside SRAM retain the requested access width.
- WCH SDI and RVSWD support native RV32 trigger transactions, RAM software breakpoints, stepping past an owned execution breakpoint and stop capture. Query `Control 0x2A` and `RISC-V 0x01` for firmware capabilities. The target core determines slot counts and watchpoint support.
- HSLink Pro drives SWCLK push-pull in RVSWD mode. At 20 MHz with balanced or narrow replies, SRAM streams sample SWIO during turnaround and retain the full hold if it stays low. Reads and writes check every frame ACK and read ABSTRACTCS at least every 32 bytes and at the end. Read data is released only after the group passes. On a halted CH32X315, the Release UF2 build on HSLink Pro v1.2.1 measured median throughput of 558.1 kB/s read and 571.3 kB/s write over 30 runs of eight 16 KiB transfers per direction. With the same workload and narrow reply sampling, CH32V407 measured 555.0 kB/s read and 618.9 kB/s write.
- **HSLink Pro RVSWD clocks** are 100 kHz, 500 kHz, 1 MHz, 2 MHz, 5 MHz, 10 MHz, 15 MHz, and 20 MHz.
- **HSLink Pro SDI reference clocks** are 100 kHz, 500 kHz, 1 MHz, 2 MHz, 5 MHz, 6 MHz, and 9 MHz.
- **HSLink Pro reset polarity** follows the probe hardware revision. PB15 releases `nRESET` high on v1.0 and low on v1.2.1 and v1.3.1. An unprogrammed hardware revision in OTP defaults to v1.0.
- **HPM5301EVK Lite / HPM5300EVK**: Debug I/O is fixed at 3.3 V with no VTref interlock — use external level translation for 1.8 V targets. SPI instance 0 shares debug pins (`J5.13` CS#, `J5.5` SCK, `J5.9` MISO/IO1, `J5.7` MOSI/IO0 on Lite) with automatic mutual exclusion; FPGA config reset is `J3.11` and default `CDONE` is `J3.13`.
- **akaLink Lite**: Target JTAG uses the 20-pin `J103` IDC header through SN74LVC1T45 translators: `J103.5` TDI = `PA08` (`U110`), `J103.7` TMS/SWDIO = `PA28` (`U111`, direction on `PA30`), `J103.9` TCK = `PA27` (`U112`), `J103.13` TDO = `PA09` (`U113`), `J103.15` nSRST = open-drain `Q104` driven by `PA26` (high asserts reset), and `J103.1` `VTref` feeds the translators' B-side and the `PB10` ADC0.2 divider. `J102` (`PA04–PA07`, `RESETN`) is the probe MCU's own programming/debug header, not the target interface. Debug acquisition and `nRESET` assertion require a matched `VTref` (`1.7–5.0 V`); a sustained loss releases target-facing pins and resets the session. In SWD mode, `SWCLK` stays driven low between adjacent requests and is released after 10 ms of inactivity or on teardown/emergency disable. The probe A-side is fixed at 3.3 V. The target side follows VTref in hardware. `Control 0x27` reports only read-only Auto (preset 5, mask `0x0020`), with `io_mv` derived from VTref. There is no programmable target supply. UART2 CDC shares `PA08`/`PA09` with TDI/TDO. UART2 requires both an active SWD, SDI, RVSWD or cJTAG session and asserted DTR. Otherwise CDC stays enumerated, discards host writes and leaves the pins to GPIO. TinyUF2 and ROM ISP are separate `enter_bootloader` destinations.

---

## Build and package firmware

Run from `firmware/` with Python 3.9+, Bash, CMake, Ninja and the HPM SDK dependencies. Set `HPM_SDK_BASE`, `GNURISCV_TOOLCHAIN_PATH` and `HPM_SDK_TOOLCHAIN_VARIANT=nds-gcc`.

```sh
python3 scripts/build_release.py
python3 scripts/build_release.py --list
python3 scripts/build_release.py --images-only -o dist/images.zip
python3 scripts/build_release.py hslink_pro probex_ob -j 4 -o dist/probes.zip
```

The default build produces 7 Release applications and 4 TinyUF2 bootloaders. HSLink Pro, OB and akaLink Lite use UF2. Both HPM53xx EVKs get UF2 and XIP images. Each target uses a fresh temporary directory. A successful run replaces `dist/probex-firmware.zip` unless you specify `-o`. The ZIP contains applications in `images/`, full application archives in `packages/` and `SHA256SUMS`.

For public image distribution, use `--images-only` to omit `packages/`. ELF files, linker maps and stack reports can contain absolute paths from the build machine. Both ZIP variants include the project [BSD-3-Clause license](../LICENSE), dependency license texts for the selected targets in `licenses/` and a checksum list.

Selecting a UF2 application automatically includes its loader in `boot/`. HSLink Pro keeps CherryUF2 and gets no loader. Select a `boot-*` target to build a loader alone.

Entering TinyUF2 from firmware via `enter_bootloader` requires a loader that handles software requests and a matching `.uf2` application. Updating the application alone leaves the old loader in place. Writing a `-xpi0.bin` image starts at XPI0 offset zero and overwrites TinyUF2. The script never flashes hardware.

## Getting Started: Install & Upgrade via UF2

1. **Get the matching `.uf2` file** for your board from the release package and verify its checksum (`SHA256SUMS`).
2. **Enter UF2 bootloader mode** (`HPMBOOT` USB drive appears):
   - **Via software**: Trigger bootloader entry from the ProbeX CLI/Desktop/MCP tool (`enter_bootloader`, `destination="uf2"`).
   - **Via hardware**: Hold the board boot button while plugging in or resetting (`PA10` on ProbeX OB; `PA09` low at reset on EVK Lite/5300EVK; or the bootloader button on HSLink Pro).
3. Copy the `.uf2` file matching your board and backend from `images/` to the UF2 drive and wait for automatic reboot.
4. **Verify USB enumeration**:
   - **VID / PID**: `0x34B7` / `0x8003` (driverless WinUSB on Windows).
   - **Interfaces**: `ProbeX WinUSB Tunnel` (debug & peripherals) + `ProbeX Target UART` (CDC ACM serial).
5. **Connect your toolchain**:
   - **OpenOCD**: `hpm_probex` (RISC-V / WCH) or `hpm_probex_dap` (Arm SWD / JTAG).
   - **probe-rs**: `hpmprobe` (`jtag`, `cjtag`, `armswd`, `armjtag`, `wchsdi`, `wchrvswd`).
   - **openFPGALoader**: `openFPGALoader -c probex`.
   - **Custom Host Tools / Automation**: Integrate directly over the open [ProbeX USB Protocol](docs/ProbeX-Protocol.md).

HPM boards default to 115200 8N1. Only akaLink Lite requires DTR high
for CDC traffic. Continuous UART RX is checked every millisecond, and USB sends
directly from DMA-owned receive storage. The RX buffer is finite. A sustained
host pause can cause a UART overrun when the peer keeps transmitting without
flow control.

---

## Documentation

| Document | What It Covers |
|---|---|
| **[ProbeX USB Protocol Spec](docs/ProbeX-Protocol.md)** ([简体中文](docs/ProbeX-Protocol.zh-CN.md)) | Frozen wire frame format, session state machine, Control/RISC-V/Arm/Raw/WCH/SPI commands, full hex examples, and wire timing. |
| **[GPIO/PIN Tunnel `0x12` Spec](docs/ProbeX-GPIO-Protocol.md)** | Pin leases, timed actions, edge capture, and ordered GPIO + SPI scripting. |
| **[ADC/DAC/PWM (`0x13–0x15`)](docs/ProbeX-Analog-PWM-Protocol.md) & [CAN (`0x16`)](docs/ProbeX-CAN-Protocol.md)** | Peripheral tunnel protocol drafts. |
