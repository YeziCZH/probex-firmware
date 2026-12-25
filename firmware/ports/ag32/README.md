# AG32 Port for ProbeX (`ports/ag32` + `boards/ag32_fpga`)

Open-source standalone **AG32 (`AG32VF303` / `AG32VF407` / `AG32VH407`) + On-Chip 2K-LUT FPGA Hardware-Accelerated ProbeX Debugger** with automatic 0-LUT ITIM GPIO bit-bang fallback.

## Supported Chip Packages

All three mainstream AG32 packages share the same `AGRV2K` die (RV32IMAFC + 128 KiB SRAM + 16 KiB ITIM + ChipIdea USB 2.0 FS + 2K-LUT / 4-M9K FPGA) and run the **exact same MCU firmware binary** (`probex.bin`):

| Package | Example Part Numbers | Form Factor | Prebuilt FPGA Streamer | Prebuilt 0-LUT All-GPIO+AF |
| :--- | :--- | :--- | :--- | :--- |
| **`AGRV2KL100`** | `AG32VF407VET6`, `AG32VH407` | LQFP100 dev boards / onboard debugger | `ag32_fpga_probex_l100.bin` | `ag32_gpio_allpins_l100.bin` |
| **`AGRV2KL48`** | `AG32VF303CCT6`, `AG32VF407CCT6` | LQFP48 (STM32F103C8T6 / BluePill footprint) | `ag32_fpga_probex_l48.bin` | `ag32_gpio_allpins_l48.bin` |
| **`AGRV2KQ32`** | `AG32VF303K8U6`, `AG32VF407K` | QFN32 ultra-compact USB-C stick probe | `ag32_fpga_probex_q32.bin` | `ag32_gpio_allpins_q32.bin` |

Prebuilt bitstreams live in [`fpga/ag32_fpga/prebuilt/`](../../../fpga/ag32_fpga/prebuilt/).

---

## Building Firmware (RISC-V GCC or Clang)

Users do **not** need AGM Supra or Clang — standard **RISC-V GCC** (`riscv-none-elf-gcc` / `riscv64-unknown-elf-gcc` / `riscv32-unknown-elf-gcc` / `riscv-none-embed-gcc`, including the GCC bundled in `AgRV_pio`) works out of the box.

### Option A — Standard RISC-V GCC (Recommended)

```bash
cmake -S firmware -B build/ag32-gcc -G Ninja \
  -DPROBEX_PORT=ag32 \
  -DCMAKE_TOOLCHAIN_FILE=ports/ag32/gcc-ag32.cmake \
  -DAG32_SDK_DIR=/path/to/ag32_sdk \
  -DPROBEX_CHERRYUSB_DIR=/path/to/CherryUSB
cmake --build build/ag32-gcc
```

### Option B — RISC-V Clang / LLD

```bash
cmake -S firmware -B build/ag32-clang -G Ninja \
  -DPROBEX_PORT=ag32 \
  -DCMAKE_TOOLCHAIN_FILE=ports/ag32/clang-ag32.cmake \
  -DAG32_SDK_DIR=/path/to/ag32_sdk \
  -DPROBEX_CHERRYUSB_DIR=/path/to/CherryUSB
cmake --build build/ag32-clang
```

Outputs: `build/ag32-*/probex` (ELF) and `build/ag32-*/probex.bin` (single-file flash image @ `0x8000_0000`, with the selected prebuilt FPGA bitstream embedded in `.flash` and auto-loaded via `FCB_AutoDecompress()` on cold boot — zero SRAM cost).  
Measured footprint (full ARM SWD + ARM JTAG + RISC-V JTAG + WCH RVSWD/SDI + `0x10` hardware-paced stream + 16-block 32 KiB SRAM ring + CDC-UART + embedded `32.5 KB` FPGA bitstream):
- **GCC 11.1 (`-Os`, hot loops `-O2`)**: `203.9 KiB` Flash (`208.8 KB`, fits `256 KiB` `AG32VF303` with >50 KiB free!), `9,596 B` ITIM (`<= 12 KiB`), `101.1 KiB` SRAM (79% of 128 KiB SRAM)
- **Clang 23.1 (`-Os`, hot loops `-O2`)**: `218.6 KiB` Flash (`223.8 KB`), `11,216 B` ITIM (`<= 12 KiB`), `102.8 KiB` SRAM (80% of 128 KiB SRAM)

---

## Live-Silicon Verified Performance (AG32VF407, USB 2.0 FS, `probex-cli v0.2.6 ram-speed`)

Measured on real `AG32VF407` silicon (FPGA mode: `160 MHz SYSCLK / 80 MHz FAB_CLK / 60 MHz USB`, `PLLVCO=480 MHz`, `1,576 LUT / 3 M9K` with `ENABLE_PACED=1` + 512-word RX FIFO; 0-LUT `gpio-allpins` mode: `200 MHz SYSCLK / 100 MHz BUSCLK / 60 MHz USB`, `PLLVCO=600 MHz`, `0 LUT / 0 M9K`; `PROBER_MAX_WIRE_PAYLOAD=4080`, Windows 11 xHCI via USB 2.0 Hub TT, `0` USB retries/watchdogs, `Verified: true`, `Restored: true`):

| Mode & Target | Wire Clock (ILA-verified) | Read (`B/s`) | Write (`B/s`) | Notes |
| :--- | :---: | :---: | :---: | :--- |
| **FPGA ARM-JTAG HW-Burst** (`STM32F103ZET6` @ 64 MHz) | **20.0 MHz** (50.0% duty) | **`1,020,103 B/s`** | **`905,257 B/s`** | 64 KiB × 16 runs (1 MiB); beats Pico 2 Write (`880 KB/s`) & hits 99.6% of USB Hub TT ceiling |
| **FPGA ARM SWD HW-Burst** (`STM32F103ZET6` @ 64 MHz) | **20.0 MHz** (50.0% duty) | **`1,016,860 B/s`** | **`904,632 B/s`** | 64 KiB × 16 runs (1 MiB); beats Pico 2 Write (`881 KB/s`) |
| **FPGA ARM SWD HW-Burst** (`STM32F103ZET6` @ 8 MHz HSI) | **20.0 MHz** (50.0% duty) | **`1,001,832 B/s`** | **`900,981 B/s`** | Hardware Auto-WAIT retry handles 8 MHz target seamlessly |
| **FPGA WCH 2-Wire RVSWD** (`CH32V467VET6`, ITIM + 4-pair batch) | **20.0 MHz** (50.0% duty) | **`621,899 B/s`** | **`624,692 B/s`** | 32 KiB × 8 runs via QingKe progbuf, 80 MHz ILA verified |
| **0-LUT ITIM GPIO WCH RVSWD** (`CH32V467VET6`, `GPIO8`, `200/100 MHz`) | **6.5–7.3 MHz TX / 5.0 MHz RX** | **`263,161 B/s`** | **`296,034 B/s`** | 32 KiB × 6 runs, 76.2% bus util., 4-pair batch + `.text.sram`, zero LUT |
| **0-LUT ITIM GPIO SWD** (`STM32F103ZET6`, pure-C `GPIO0`) | **8–10 MHz** | `231,510 B/s` | `240,404 B/s` | Zero-Supra pure-C pin remap fallback |

### Continuous Hardware-Paced Sampling (`ARM_OP_SAMPLE_STREAM 0x10`, 80 MHz FPGA `OP_PACE_MARK` + 512-Word Dual-M9K RX FIFO)

Uses the on-chip 80 MHz FPGA hardware loop as an autonomous real-time sampling core (`12.5 ns` crystal-locked grid, zero CPU/USB-ISR jitter, `0` cumulative drift) while the single-core RV32 CPU drains M9K batches into a 16-block (`32 KiB`) SRAM ring queue, encodes ProbeX `0x10` Encodings `0..5` with IEEE CRC32, and chains multi-block USB FS Bulk IN transfers (`STM32F103ZET6` `DWT->CYCCNT @ 64 MHz`):

| Protocol & Encoding @ 20 MHz | Target Rate | Samples Captured | USB FS Rate | 80 MHz HW Grid (`min/med/max`) | Target `64 MHz DWT` Stdev | Integrity |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| **SWD Enc 5** (Uncompressed `256×u32`) | **`200.000 kS/s`** | **524,288** (`2.626 s`) | **`818.2 KB/s`** | **`400 / 400 / 400`** (`5.0000 us`, **`0.00 ns`**) | **`12.5 ns`** (<1 target clk) | `dropped=0`, `missed=0`, `2048/2048` CRC32 PASS |
| **SWD Enc 4** (Adaptive) | **`200.000 kS/s`** | **65,536** (`0.328 s`) | `126.1 KB/s` | **`400 / 400 / 400`** (`5.0000 us`, **`0.00 ns`**) | **`12.9 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **SWD Enc 4** (Adaptive) | **`250.000 kS/s`** | **65,536** (`0.262 s`) | `157.4 KB/s` | **`320 / 320 / 320`** (`4.0000 us`, **`0.00 ns`**) | **`11.2 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **SWD Enc 4** (Adaptive, `code=1`) | **`300.000 kS/s`** | **65,536** (`0.221 s`) | `187.8 KB/s` | **`267 / 267 / 267`** (`3.3375 us`, **`0.00 ns`**) | **`18.5 ns`** | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **ARM-JTAG Enc 5** (Uncompressed) | **`200.000 kS/s`** | **65,536** (`0.332 s`) | **`808.9 KB/s`** | **`400 / 400 / 400`** (`5.0000 us`, **`0.00 ns`**) | verified | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |
| **ARM-JTAG Enc 4** (Adaptive) | **`250.000 kS/s`** | **65,536** (`0.264 s`) | `28.3 KB/s` | **`320 / 320 / 320`** (`4.0000 us`, **`0.00 ns`**) | verified | `dropped=0`, `missed=0`, `256/256` CRC32 PASS |

### Single-Frame Periodic Sampling (`ARM_OP_PERIODIC_DUMP 0x07`, `STM32F103ZET6` `DWT->CYCCNT @ 64 MHz`)

| Protocol @ 20 MHz | Free-Run Max (`period=0 us`) | `5 us` (200 kHz) | `10 us` (100 kHz) | `20 us` (50 kHz) |
| :--- | :---: | :---: | :---: | :---: |
| **FPGA ARM SWD** (`zero-stat` ITIM fast path) | **`217.4 kHz`** (`4.600 us` med, `4.162 us` min, `214.2 kHz` avg incl. 64-word flush) | **`193.2 kHz`** (`48.3 ns` stdev) | `99.0 kHz` (`43.8 ns` stdev) | `49.6 kHz` (`44.2 ns` stdev, 0 spikes) |
| **FPGA ARM-JTAG** (pipelined ITIM `scan35`) | **`212.2 kHz`** (`4.713 us` med, `36 ns` target stdev) | **`193.7 kHz`** (`5.162 us` med) | `98.6 kHz` (`118 ns` stdev) | `49.7 kHz` (`17 ns` probe / `29 ns` target stdev) |

> **Silicon Note (12 KiB ITIM Ceiling)**: AG32's 16 KiB I-Cache/ITIM is 4-way shared (`4 × 4 KiB`). Under Flash-XIP boot, `ag32_flash.ld` enforces `ASSERT(__itim_text_size <= 12288)` so at least 1 full 4 KiB way remains available as Flash I-Cache.

---

## Pure-C Pin Remapping (No AGM Supra Required!)

1. **FPGA-Accelerated Mode (`ag32_fpga_probex_*.bin`)**:
   Override any of `AG32_FPGA_PAD_SWCLK`, `SWDIO`, `TDI`, `TDO`, `NRST`, `NTRST`, `DIR` (`0..7`) in [`boards/ag32_fpga/board_pins.h`](../../boards/ag32_fpga/board_pins.h) (or `-DAG32_FPGA_PAD_SWCLK=7`). On boot, firmware writes the hardware 8-pin Crossbar (`PIN_MUX @ 0x30`) in pure C.
2. **Arbitrary Board / 0-LUT GPIO + Hard-AF Mode (`ag32_gpio_allpins_*.bin`)**:
   Flash `ag32_gpio_allpins_{l100,l48,q32}.bin` once. Because `MAGIC != 0x50584147`, firmware automatically engages the **0-LUT ITIM PL061 GPIO bit-bang backend**, and you can pick **any** free `GPIO0..GPIO9` pin in `board_pins.h` (or enable hard `UART/SPI/I2C/GPTIMER` via `GPIO_AF_ENABLE`) in pure C without installing AGM Supra.

See [`fpga/ag32_fpga/README.md`](../../../fpga/ag32_fpga/README.md) for full pin tables per package, peripheral PinMux status (implemented vs TBD), and custom Supra rebuild instructions.
