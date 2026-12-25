# ProbeX on AGM AG32 (`ports/ag32` + `boards/ag32_fpga`)

[English](README.md) | [简体中文](README.zh-CN.md)

Open-source standalone **AG32 (`AG32VF303` / `AG32VF407` / `AG32VH407`, `AGRV2K` die) + On-Chip 2K-LUT FPGA Hardware-Accelerated ProbeX V2.0 Debugger**, with automatic **0-LUT 200 MHz ITIM GPIO bit-bang fallback** and pure-C pin remapping — **no AGM Supra installation required**.

A single USB 2.0 Full-Speed cable provides **Arm SWD / JTAG**, **RISC-V 4-wire JTAG**, **WCH single-wire SDI & 2-wire RVSWD**, **Cortex-M native debug primitives**, **`ARM_OP_SAMPLE_STREAM (0x10)` zero-jitter 200–300 kS/s hardware-paced sampling**, and a **CDC-ACM UART** bridge.

---

## 1. Supported Chips & Packages

All three mainstream AG32 packages share the same `AGRV2K` die (RV32IMAFC + 128 KiB SRAM + 16 KiB shared I-Cache/ITIM + ChipIdea USB 2.0 FS + 2,112-LUT / 4-M9K FPGA) and run the **exact same MCU firmware**, embedding the matching prebuilt FPGA bitstream from [`fpga/ag32_fpga/prebuilt/`](../../../fpga/ag32_fpga/prebuilt/):

| Package (`-DAG32_PACKAGE=`) | Representative Part Numbers | Flash / SRAM | Form Factor | Prebuilt FPGA Streamer | Prebuilt 0-LUT All-GPIO |
| :--- | :--- | :---: | :--- | :--- | :--- |
| **`l100`** (`AGRV2KL100`) | `AG32VF407VET6`, `AG32VH407` | 1 MiB / 128 KiB | LQFP100 dev boards / onboard probe | `ag32_fpga_probex_l100.bin` | `ag32_gpio_allpins_l100.bin` |
| **`l48`** (`AGRV2KL48`) | `AG32VF303CCT6`, `AG32VF407CCT6` | 256 KiB / 1 MiB | LQFP48 (BluePill footprint) | `ag32_fpga_probex_l48.bin` | `ag32_gpio_allpins_l48.bin` |
| **`q32`** (`AGRV2KQ32`) | `AG32VF303K8U6`, `AG32VF407K` | 256 KiB / 1 MiB | QFN32 compact USB-C stick probe | `ag32_fpga_probex_q32.bin` | `ag32_gpio_allpins_q32.bin` |

> **256 KiB Flash Floor**: `ag32_flash.ld` enforces `FLASH_SIZE = 256K` so every build (including the embedded `32.5 KB` FPGA bitstream) is guaranteed to fit inside the smallest `AG32VF303` with >45 KiB to spare.

---

## 2. Flashing & First-Time Bring-Up

The build produces a single self-contained image (`probex` ELF and `probex.bin` @ `0x8000_0000`). On cold boot, `board_profile.c` calls `FCB_AutoDecompress()` directly from Flash to configure the on-chip FPGA (zero SRAM buffer cost) and enumerates as **ProbeX AG32 FPGA** (`VID:PID = 34b7:8003`, serial `PXAG-<8-hex-chip-id>`).

### Flash with `probe-rs` (Recommended)
```bash
# Example using a CMSIS-DAP / akaLink probe attached to AG32's self-debug SWD port
probe-rs download --chip AG32VF407 --protocol swd --speed 2000 --verify build/ag32-gcc/probex
probe-rs reset    --chip AG32VF407 --protocol swd --speed 2000
```

### Flash with OpenOCD (AgRV SDK)
```bash
openocd -f interface/cmsis-dap.cfg -c "transport select swd; adapter speed 2000" \
  -f target/agrv2k.cfg -c "program build/ag32-gcc/probex.bin 0x80000000 verify reset exit"
```

### Verify USB Enumeration (Windows & Linux)
- **Windows**: Driverless WinUSB (MS OS 2.0) for Vendor Tunnel IF0 + native USB Serial (COMx) for CDC-UART IF1/IF2.
- **Linux**: Vendor Bulk IF0 requires no kernel driver (`libusb-1.0`); `cdc_acm` binds IF1/IF2 as `/dev/ttyACM0`. For non-root access, add a udev rule:
  ```udev
  SUBSYSTEM=="usb", ATTR{idVendor}=="34b7", ATTR{idProduct}=="8003", MODE="0666"
  ```
- Confirm with [`probex-cli`](https://github.com/probex-embedded/probex-host-tools/releases/latest) (`v0.2.6+`):
  ```bash
  probex-cli probes
  probex-cli --probe PXAG-XXXXXXXX probe-info
  probex-cli --probe PXAG-XXXXXXXX --device stm32f103ze --transport swd --clock-hz 20000000 core-info
  ```

---

## 3. Wiring & Default Pinout Tables

> **3.3 V Logic Only**: Connect only to **3.3 V** targets with a shared GND and independent target power. There is no onboard VTref sensing, level translator, or over-voltage protection unless added externally.

| Signal / Pool | Default `PIN_MUX` Pad | `AGRV2KL100` (LQFP100) | `AGRV2KL48` (LQFP48) | `AGRV2KQ32` (QFN32) | Target Signal |
| :--- | :---: | :--- | :--- | :--- | :--- |
| `dbg_pad[0]` | `0` | `PIN_4` | `PIN_15` (`PA5`) | `PIN_12` (`PA5`) | `SWCLK` / `JTAG TCK` / `RVSWD SWCLK` |
| `dbg_pad[1]` | `1` | `PIN_3` | `PIN_17` (`PA7`) | `PIN_14` (`PA7`) | `SWDIO` / `JTAG TMS` / `WCH SWIO` |
| `dbg_pad[2]` | `2` | `PIN_2` | `PIN_16` (`PA6`) | `PIN_13` (`PA6`) | `JTAG TDI` |
| `dbg_pad[3]` | `3` | `PIN_7` | `PIN_14` (`PA4`) | `PIN_11` (`PA4`) | `JTAG TDO` |
| `dbg_pad[4]` | `4` | `PIN_15` | `PIN_18` (`PB0`) | `PIN_15` | `nRESET` (open-drain, target pull-up) |
| `dbg_pad[5]` | `5` | `PIN_1` | `PIN_19` (`PB1`) | `PIN_10` (`PA3`) | `nTRST` |
| `dbg_pad[6]` | `6` | `PIN_5` | `PIN_13` (`PA3`) | `PIN_9` (`PA2`) | `DIR` (optional external buffer direction) |
| `dbg_pad[7]` | `7` | `PIN_16` | `PIN_12` (`PA2`) | `PIN_8` (`PA1`) | Spare / software-remappable |
| `UART0_UARTTXD` | Fixed | `PIN_45` | `PIN_30` (`PA9`) | `PIN_28` | Target `RX` (CDC-ACM, 115200 8N1 default) |
| `UART0_UARTRXD` | Fixed | `PIN_46` | `PIN_31` (`PA10`) | `PIN_29` | Target `TX` |
| `I2C0_SCL` / `SDA` | Fixed | `PIN_35` / `PIN_36` | `PIN_42` / `PIN_43` | *(use `allpins`)* | Hard-IP I2C0 |
| `GPIO8_0..3` | Fixed | `PIN_44/41/38/98` | `PIN_25/26/27/28` | `PIN_7/18/19/20` | 0-LUT fallback / status LED |

Reserved on every package: **USB0 D−/D+** (`L100: PIN_70/71`, `L48: PIN_32/33`, `Q32: PIN_21/22`) and **AG32 self-debug JTAG/SWD** (`L100: PIN_72/76/77/89/90`, `L48: PIN_34/37..40`, `Q32: PIN_23..27`).

### Connecting to a 20-Pin Cortex-M Header (STM32)
- **SWD (3 wires)**: `GND` → pin 4, `dbg_pad[1]` (`SWDIO`) → pin 7, `dbg_pad[0]` (`SWCLK`) → pin 9.
- **Arm JTAG (add 2 wires)**: `dbg_pad[2]` (`TDI`) → pin 5, `dbg_pad[3]` (`TDO`) → pin 13.
- **Optional Reset**: `dbg_pad[4]` (`nRESET`) → pin 15.
- Start at `1 MHz` to verify `DPIDR = 0x1BA01477` (SWD) or `IDCODE = 0x3BA00477` (STM32F1 JTAG), then raise up to `20 MHz`.

---

## 4. Changing Pins in Pure C (No AGM Supra Required!)

1. **FPGA-Accelerated Mode (`-DAG32_BITSTREAM_MODE=fpga`, default)**:
   Override any of `AG32_FPGA_PAD_SWCLK`, `SWDIO`, `TDI`, `TDO`, `NRST`, `NTRST`, `DIR` (`0..7`) in [`boards/ag32_fpga/board_pins.h`](../../boards/ag32_fpga/board_pins.h) (or via CMake `-DAG32_FPGA_PAD_SWCLK=7`). On boot, firmware configures the hardware 8-pin Crossbar (`PIN_MUX @ 0x30`) in pure C.
2. **0-LUT All-GPIO + Hard-AF Mode (`-DAG32_BITSTREAM_MODE=gpio-allpins`)**:
   Embeds `ag32_gpio_allpins_{l100,l48,q32}.inc` (`0 LUT / 0 M9K`, running at **`200 MHz SYSCLK / 100 MHz BUSCLK`**). Because `MAGIC != 0x50584147`, `board_profile.c` automatically engages the **200 MHz ITIM PL061 GPIO bit-bang backend**, allowing you to assign **any** free `GPIO0..GPIO9` pin in `board_pins.h` or enable AG32 hard peripherals (`UART0..4`, `SPI0/1`, `I2C0/1`, `GPTIMER0..4`, `CAN0`) via `GPIO_AF_ENABLE(...)` in pure C.

Full per-package pin maps and peripheral PinMux status (implemented vs TBD) are documented in [`fpga/ag32_fpga/README.md`](../../../fpga/ag32_fpga/README.md).

---

## 5. Live-Silicon Verified Performance

Measured on real **`AG32VF407`** silicon over USB 2.0 Full-Speed (`PROBER_MAX_WIRE_PAYLOAD=4080`, `0` USB retries/watchdogs, verified on both Windows 11 xHCI and Linux WSL `libusb-1.0` + `cdc_acm`):
- **FPGA mode**: `160 MHz SYSCLK / 80 MHz FAB_CLK / 60 MHz USB` (`PLLVCO = 480 MHz`, `1,576/2,112 LUT (74%)`, `3/4 M9K`, positive setup & hold slack on all 3 packages).
- **0-LUT `gpio-allpins` mode**: `200 MHz SYSCLK / 100 MHz BUSCLK / 60 MHz USB` (`PLLVCO = 600 MHz`, `0 LUT / 0 M9K`).

### Bulk Memory Throughput (`probex-cli ram-speed`, Verified & Restored)

| Mode & Target | Wire Clock (ILA-verified) | Read (`B/s`) | Write (`B/s`) | Notes |
| :--- | :---: | :---: | :---: | :--- |
| **FPGA ARM-JTAG HW-Burst** (`STM32F103ZET6` @ 64 MHz) | **20.0 MHz** (50.0% duty) | **`1,020,103 B/s`** | **`905,257 B/s`** | 64 KiB × 16 runs (1 MiB); beats Pico 2 Write (`880 KB/s`) |
| **FPGA ARM SWD HW-Burst** (`STM32F103ZET6` @ 64 MHz) | **20.0 MHz** (50.0% duty) | **`1,016,860 B/s`** | **`904,632 B/s`** | 64 KiB × 16 runs (1 MiB); beats Pico 2 Write (`881 KB/s`) |
| **FPGA ARM SWD HW-Burst** (`STM32F103ZET6` @ 8 MHz HSI) | **20.0 MHz** (50.0% duty) | **`1,001,832 B/s`** | **`900,981 B/s`** | Hardware Auto-WAIT retry handles slow target seamlessly |
| **FPGA WCH 2-Wire RVSWD** (`CH32V467VET6`, ITIM + 4-pair) | **20.0 MHz** (50.0% duty) | **`621,899 B/s`** | **`624,692 B/s`** | 32 KiB × 8 runs via QingKe progbuf, 80 MHz ILA verified |
| **0-LUT ITIM GPIO WCH RVSWD** (`CH32V467VET6`, `200/100 MHz`) | **6.5–7.3 MHz TX / 5.0 MHz RX** | **`263,161 B/s`** | **`296,034 B/s`** | 32 KiB × 6 runs, 76.2% bus util., zero LUT |
| **0-LUT ITIM GPIO SWD** (`STM32F103ZET6`, pure-C `GPIO0`) | **8–10 MHz** | `231,510 B/s` | `240,404 B/s` | Zero-Supra pure-C pin remap fallback |

### Continuous Hardware-Paced Sampling (`ARM_OP_SAMPLE_STREAM 0x10`, `STM32F103ZET6` `DWT->CYCCNT @ 64 MHz`)

| Protocol & Encoding @ 20 MHz | Target Rate | Samples Captured | USB FS Rate | 80 MHz HW Grid (`min/med/max`) | Target `64 MHz DWT` Stdev | Integrity |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| **SWD Enc 5** (Uncompressed `256×u32`) | **`200.000 kS/s`** | **524,288** (`2.626 s`) | **`818.2 KB/s`** | **`400 / 400 / 400`** (`5.0000 µs`, **`0.00 ns`**) | **`12.5 ns`** (<1 target clk) | `dropped=0`, `missed=0`, `2048/2048` CRC32 PASS |
| **SWD Enc 4** (Adaptive) | **`200.000 kS/s`** | **65,536** (`0.328 s`) | `126.1 KB/s` | **`400 / 400 / 400`** (`5.0000 µs`, **`0.00 ns`**) | **`12.9 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **SWD Enc 4** (Adaptive) | **`250.000 kS/s`** | **65,536** (`0.262 s`) | `157.4 KB/s` | **`320 / 320 / 320`** (`4.0000 µs`, **`0.00 ns`**) | **`11.2 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **SWD Enc 4** (Adaptive, `code=1`) | **`300.000 kS/s`** | **65,536** (`0.221 s`) | `187.8 KB/s` | **`267 / 267 / 267`** (`3.3375 µs`, **`0.00 ns`**) | **`18.5 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **ARM-JTAG Enc 5** (Uncompressed) | **`200.000 kS/s`** | **65,536** (`0.332 s`) | **`808.9 KB/s`** | **`400 / 400 / 400`** (`5.0000 µs`, **`0.00 ns`**) | verified | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **ARM-JTAG Enc 4** (Adaptive) | **`250.000 kS/s`** | **65,536** (`0.264 s`) | `28.3 KB/s` | **`320 / 320 / 320`** (`4.0000 µs`, **`0.00 ns`**) | verified | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |

### Single-Frame Periodic Sampling (`ARM_OP_PERIODIC_DUMP 0x07`, `STM32F103ZET6` @ 64 MHz)

| Protocol @ 20 MHz | Free-Run Max (`period=0 µs`) | `5 µs` (200 kHz) | `10 µs` (100 kHz) | `20 µs` (50 kHz) |
| :--- | :---: | :---: | :---: | :---: |
| **FPGA ARM SWD** (`zero-stat` ITIM fast path) | **`217.4 kHz`** (`4.600 µs` med, `4.162 µs` min, `214.2 kHz` avg) | **`193.2 kHz`** (`48.3 ns` stdev) | `99.0 kHz` (`43.8 ns`) | `49.6 kHz` (`44.2 ns`, 0 spikes) |
| **FPGA ARM-JTAG** (pipelined ITIM `scan35`) | **`212.2 kHz`** (`4.713 µs` med, `36 ns` target stdev) | **`193.7 kHz`** (`5.162 µs` med) | `98.6 kHz` (`118 ns`) | `49.7 kHz` (`17 ns` probe / `29 ns` target) |

---

## 6. Architecture & Silicon Engineering Notes

### Single-Core RV32 + 80 MHz FPGA Autonomous Sampling Engine
Unlike dual-core MCUs (e.g., RP2350 Core 0 + Core 1), AG32 has a **single RV32 core** paired with an **80 MHz on-chip FPGA**. For continuous `ARM_OP_SAMPLE_STREAM (0x10)`:
- The **FPGA (`ENABLE_PACED=1`) acts as the hard real-time sampling core**: a TX hardware replay loop (`sync_fifo_sdp.v`, 4-bit `loop_len` `1..15`, 8-bit `loop_rem` `0=infinite`) repeatedly executes `OP_PACE_MARK` + `OP_SWD_XFER` / `OP_ARM_JTAG_DRW(stream_emit_all=1)` on an exact **12.5 ns crystal-locked 80 MHz grid** (zero CPU/USB-ISR jitter, zero cumulative drift).
- A **512×32 dual-M9K RX FIFO** buffers up to **`1.28 ms` at `200 kS/s`** (256 `(timestamp, value)` pairs), decoupling USB FS 1 ms frame bursts. If an unrecoverable bus error or `RX_OVF` ever occurs, `ag32_ahb_probex_top.v` latches `STAT[16]` and **auto-halts the hardware loop** so `(timestamp, value)` words never desynchronize.
- The **RV32 CPU** drains M9K batches into a **16-block (`32 KiB`) SRAM ring queue** (`20.5 ms` @ `200 kS/s`), runs IEEE CRC32 + adaptive ZigZag/XOR/step encoding (Encodings `0..5`), and chains multi-block USB Bulk IN transfers (`s_vendor_next_slot`) via ChipIdea USB FS (`EP 0x81/0x02` Vendor, `EP 0x83/0x04/0x85` CDC).

### `ARM_OP_SAMPLE_STREAM (0x10)` Protocol Notes on AG32
- Implements upstream ProbeX `ARM_OP_SAMPLE_STREAM (0x10)` Encodings **`0` (raw), `1` (timing residuals), `2` (timing + ZigZag/XOR), `3` (banked 1–4 lanes + step predictor), `4` (grid + adaptive + multi-block USB coalescing), and `5` (grid + uncompressed `256×u32` + IEEE CRC32)** through the standard `PROBEX_ARM_WORKER=1` hook (`boards/ag32_fpga/ag32_arm_stream.c`, zero edits to `firmware/src/`).
- **Timestamp clock**: 24-bit hardware cycle counter ticking at **`FAB_CLK = 80 MHz` (`12.5 ns/tick`)** — `200 kS/s = 400 ticks`, `250 kS/s = 320 ticks`, `300 kS/s = 267 ticks`. The exact nominal tick interval is reported in the block header / terminal receipt.
- **1-lane posted-read alignment**: On both SWD (`DRW`) and ARM-JTAG (`AP DRW`), the FPGA issues one pre-loop priming read and captures the final trailing read via `RDBUFF` after stopping the loop, guaranteeing exact 1-to-1 alignment between sample `i` and timestamp `i`.
- **Clean stop sequence**: `ag32_dbg_fpga_paced_stop()` writes `CTRL = 0U` (stopping TX loop fetch cleanly after the in-flight frame), holds `SWCLK/TCK=0` via `RAW_EN`, pulses `SOFT_RST`, restores `OP_CFG`, and releases `RAW_EN` with zero pin glitches.

### Silicon Pitfalls Guarded Permanently
1. **16 KiB 4-Way Shared I-Cache/ITIM**: Under Flash-XIP boot (`_init` executes from `0x8000_0000`), `.text.itim` must stay **`<= 12,288 B`** (`3/4` ways) so at least 1 way (`4 KiB`) remains I-Cache for Flash execution. Enforced permanently via `ASSERT(__itim_text_size <= 12288)` in [`ag32_flash.ld`](ag32_flash.ld).
2. **Cross-OS `.text.sram` Placement (`*.c.o*`)**: `ag32_flash.ld` matches `*.c.o*` so all 11 hot-path SRAM rules (USB DCD, ChipIdea driver, SWD/JTAG/RVSWD/stream hot loops) match identically on both Linux (`.c.o`) and Windows (`.c.obj`).
3. **PLL & Signal Integrity**: `PLLVCO` stays well below 1200 MHz (`480 MHz` in FPGA mode, `600 MHz` in 0-LUT mode) for instant silicon lock and exact `60.000 MHz` USB clock; `dbg_pad` keeps default 8 mA drive (`CFG_PDRCTRL=4'b0100`) to avoid ringing on 100 Ω traces.

---

## 7. Building Firmware (Linux & Windows, GCC or Clang)

Users do **not** need AGM Supra or Clang — standard RISC-V GCC works out of the box on both **Linux** and **Windows**.

### Step 1 — Fetch Open-Source Dependencies
```bash
mkdir -p firmware/build/deps
git clone https://github.com/OS-Q/framework-agrv_sdk.git firmware/build/deps/agrv_sdk
git -C firmware/build/deps/agrv_sdk checkout 3c729cb4745330e8cd1c9aac48c73bdf997fc9b0
git clone https://github.com/cherry-embedded/CherryUSB.git firmware/build/deps/CherryUSB
git -C firmware/build/deps/CherryUSB checkout b6076abe8b1ebd38416ceed27b30d9533f870970
```

### Step 2 — Install RISC-V GCC
- **Ubuntu / Debian / WSL (Linux)**:
  ```bash
  sudo apt-get update && sudo apt-get install -y cmake ninja-build gcc-riscv64-unknown-elf picolibc-riscv64-unknown-elf
  ```
  `gcc-ag32.cmake` automatically detects `/usr/lib/picolibc/riscv64-unknown-elf/picolibc.specs` when no sibling newlib is present — zero extra flags needed.
- **Windows**: Install [xPack RISC-V GCC (`riscv-none-elf-gcc`)](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases) or use the GCC bundled with `AgRV_pio` (`set AGRV_SDK_DIR=C:\AgRV_pio` or add `bin/` to `PATH`).

### Step 3 — Configure & Build (`-DAG32_PACKAGE=l100|l48|q32`, `-DAG32_BITSTREAM_MODE=fpga|gpio-allpins|none`)

**Option A — RISC-V GCC (Recommended)**
```bash
cmake -S firmware -B firmware/build/ag32-gcc -G Ninja \
  -DPROBEX_PORT=ag32 \
  -DCMAKE_TOOLCHAIN_FILE=ports/ag32/gcc-ag32.cmake \
  -DAG32_SDK_DIR="$PWD/firmware/build/deps/agrv_sdk" \
  -DPROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB" \
  -DAG32_PACKAGE=l100 \
  -DAG32_BITSTREAM_MODE=fpga
cmake --build firmware/build/ag32-gcc
```

**Option B — RISC-V Clang / LLD**
```bash
cmake -S firmware -B firmware/build/ag32-clang -G Ninja \
  -DPROBEX_PORT=ag32 \
  -DCMAKE_TOOLCHAIN_FILE=ports/ag32/clang-ag32.cmake \
  -DRISCV_CLANG_ROOT=/path/to/riscv-clang \
  -DAG32_SDK_DIR="$PWD/firmware/build/deps/agrv_sdk" \
  -DPROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB"
cmake --build firmware/build/ag32-clang
```

### Verified Footprint (`l100/fpga`, full protocols + `0x10` 32 KiB ring + embedded `32.5 KB` bitstream)

| Toolchain & OS | `probex.bin` / Flash (`<= 256 KiB`) | `.text.itim` (`<= 12 KiB`) | `.text.sram` | Total SRAM (`<= 128 KiB`) |
| :--- | :---: | :---: | :---: | :---: |
| **Linux GCC 14.2.0 + picolibc 1.8.10** | `205.4 KiB` (`210,376 B`) | `9,944 B` | `11,572 B` | `101.2 KiB` |
| **Windows GCC 11.1.0** | `204.5 KiB` (`209,432 B`) | `9,596 B` | `11,448 B` | `101.1 KiB` |
| **Windows Clang 23.1.7 + LLD** | `219.0 KiB` (`224,268 B`) | `11,216 B` | `11,724 B` | `102.8 KiB` |
| **Linux GCC 14.2.0 (`gpio-allpins` 0-LUT)** | `179.3 KiB` (`183,564 B`) | `9,944 B` | `11,572 B` | `101.2 KiB` |

---

## 8. Testing & Verification Runbook

1. **Host C11 Unit Test (Linux & Windows, `-Wall -Wextra -Werror`)**:
   ```bash
   cc -std=c11 -Wall -Wextra -Werror -DPROBEX_AG32_HOST_TEST=1 \
     -Ifirmware/boards/ag32_fpga -Ifirmware/src \
     firmware/tests/ag32_fpga_stream_test.c firmware/boards/ag32_fpga/ag32_dbg_fpga.c \
     -o /tmp/ag32_fpga_stream_test && /tmp/ag32_fpga_stream_test
   ```
2. **Upstream Portability Suite (Linux / WSL)**:
   ```bash
   PROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB" firmware/scripts/check_portability.sh
   ```
3. **Live-Silicon `0x10` Continuous Sampling Test (Linux & Windows, PyUSB + libusb)**:
   ```bash
   python3 firmware/tests/ag32_0x10_stream_test.py --serial PXAG-XXXXXXXX --target-mhz 64
   ```
4. **FPGA RTL Simulation & Custom Supra Rebuild**: See [`fpga/ag32_fpga/README.md`](../../../fpga/ag32_fpga/README.md) (Vivado `xsim` + `build_ag32_fpga.py`).
