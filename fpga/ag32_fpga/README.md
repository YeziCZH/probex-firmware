# AG32 On-Chip FPGA Accelerator & Multi-Package Prebuilt Bitstreams (`ag32_fpga`)

> **Target Silicon**: AGM `AGRV2K` die (`AG32VF303` 256 KiB Flash / `AG32VF407` & `AG32VH407` 1 MiB Flash — RV32IMAFC + 128 KiB SRAM + 16 KiB I-Cache/ITIM + ChipIdea USB 2.0 FS + 2,112-LUT / 4-M9K FPGA)  
> **Packages Supported**: **`AGRV2KL100` (LQFP100)**, **`AGRV2KL48` (LQFP48)**, **`AGRV2KQ32` (QFN32)**  
> **License**: BSD-3-Clause (Full open-source Verilog RTL, Vivado `xsim` testbench, AGM Supra build script, and 6 prebuilt bitstreams)

---

## 1. Prebuilt Bitstreams (No AGM Supra Required!)

Most users can flash one of the **6 bundled bitstreams** in [`prebuilt/`](prebuilt/) directly — **zero FPGA toolchain installation needed**:

| Bitstream (`prebuilt/`) | Package | Mode | LUTs | M9K | `SYSCLK` 160 MHz Setup / Fmax | `FAB_CLK` 80 MHz Setup / Fmax | Hold Slack | Size |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `ag32_fpga_probex_l100.bin` | **LQFP100** (`AGRV2KL100`) | FPGA Streamer + Paced Loop + `PIN_MUX` | `1576/2112` (74%) | `3/4` (75%) | `+1.168 ns` (`196.8 MHz`) | `+0.269 ns` (`81.8 MHz`) | `+0.359 ns` | 32.5 KB |
| `ag32_fpga_probex_l48.bin` | **LQFP48** (`AGRV2KL48`) | FPGA Streamer + Paced Loop + `PIN_MUX` | `1576/2112` (74%) | `3/4` (75%) | `+0.842 ns` (`184.9 MHz`) | `+0.563 ns` (`83.8 MHz`) | `+0.615 ns` | 32.3 KB |
| `ag32_fpga_probex_q32.bin` | **QFN32** (`AGRV2KQ32`) | FPGA Streamer + Paced Loop + `PIN_MUX` | `1576/2112` (74%) | `3/4` (75%) | `+1.175 ns` (`197.0 MHz`) | `+0.841 ns` (`85.8 MHz`) | `+0.359 ns` | 32.3 KB |
| `ag32_gpio_allpins_l100.bin` | **LQFP100** (`AGRV2KL100`) | 0-LUT All-GPIO + Hard-AF (`200/100 MHz`) | `0/2112` (0%) | `0/4` (0%) | — | — | — | 6.3 KB |
| `ag32_gpio_allpins_l48.bin` | **LQFP48** (`AGRV2KL48`) | 0-LUT All-GPIO + Hard-AF (`200/100 MHz`) | `0/2112` (0%) | `0/4` (0%) | — | — | — | 4.4 KB |
| `ag32_gpio_allpins_q32.bin` | **QFN32** (`AGRV2KQ32`) | 0-LUT All-GPIO + Hard-AF (`200/100 MHz`) | `0/2112` (0%) | `0/4` (0%) | — | — | — | 4.1 KB |

*Each `.bin` also ships with a matching `.inc` C byte-array file.*

- **Why `SYSCLK 160 MHz / BUSCLK 80 MHz` (`PLLPFD 8.0 / PLLVCO 480.0`) for FPGA mode & `200/100 MHz` (`PLLVCO 600.0`) for 0-LUT mode?**
  1. Silicon-verified instant PLL lock on `AGRV2K` with exact `60.000 MHz` USB 2.0 FS clock (`480 / 8` or `600 / 10`), strictly within spec on **both** `AG32VF303` (200 MHz max, 256 KiB Flash) and `AG32VF407/VH407` (240 MHz max, 1 MiB Flash).
  2. Uses `74%` LUTs and `3/4` M9K BRAMs (`256×32` TX + `512×32` RX = `1.28 ms` hardware FIFO headroom @ `200 kS/s`), closing timing with positive setup & hold slack across all 3 packages.
  3. Delivers **20 MHz (50% duty) & 26.67 MHz (3-cycle fast mode) hardware SWD + hardware `OP_ARM_JTAG_DRW` burst**, **20 MHz WCH 2-wire RVSWD**, and **`ENABLE_PACED=1` hardware-paced `ARM_OP_SAMPLE_STREAM (0x10)`** (**exact `200.000 kS/s` `0.00 ns` hardware grid jitter**, up to `300 kS/s` Enc4 on SWD and `250 kS/s` on ARM-JTAG), plus USB FS saturation (**`1.020 MB/s` Read / `0.905 MB/s` Write** verified on STM32F103ZET6 via `probex-cli ram-speed`).
- **Automatic 0-LUT Fallback**: If you flash `ag32_gpio_allpins_*.bin` (or bare MCU firmware without `AGPX`), `board_profile.c` detects `MAGIC != 0x50584147` at `0x6000_0000` and seamlessly switches to the **200 MHz ITIM PL061 GPIO bit-bang engine** (SWD + JTAG + WCH RVSWD + WCH SDI).

---

## 2. Changing Pins in Pure C (No AGM Supra) & Peripheral PinMux Status

On AG32 (`AGRV2K`), physical chip pins are wired to the RV32 MCU's hard peripherals (`GPIO0..9`, `UART0..4`, `SPI0/1`, `I2C0/1`, `GPTIMER0..4`, `CAN0`) through the FPGA I/O fabric at bitstream compile time (`.ve` -> `gen_vlog` -> Supra). To let open-source users customize pins in **pure C without installing AGM Supra**, this port provides two runtime/C mechanisms and documents the remaining peripherals clearly:

| Subsystem | Zero-Supra C PinMux Status | How It Works |
| :--- | :--- | :--- |
| **Debug Port (`SWCLK`, `SWDIO`, `TDI`, `TDO`, `nRST`, `nTRST`, `DIR`)** | **Implemented** (`PIN_MUX` @ `0x30`) | Hardware 8-pin Crossbar inside `ag32_fpga_probex_*.bin`. Edit `AG32_FPGA_PAD_*` (`0..7`) in [`board_pins.h`](../../firmware/boards/ag32_fpga/board_pins.h) or pass `-DAG32_FPGA_PAD_SWCLK=7` in CMake. |
| **Arbitrary Board GPIO (`GPIO0..9`)** | **Implemented** (`ag32_gpio_allpins_*.bin`) | Flash the 0-LUT all-GPIO bitstream for your package; pick any free `GPIOx_y` in `board_pins.h` for bit-bang SWD/JTAG/RVSWD/LED/Reset. |
| **CDC-UART (`UART0`) & `I2C0` & `GPIO8`** | **Pre-wired (0 LUTs)** | Fixed onto standard package pins inside `ag32_fpga_probex_*.bin` (and accessible via `GPIO_AF_ENABLE` in `ag32_gpio_allpins_*.bin`). |
| **AG32 Hard-IP AFs (`SPI0/1`, `UART0..4`, `I2C0/1`, `GPTIMER0..4`, `CAN0`)** | **Fixed-GPIO AF in `allpins` / Custom `.ve`** | AG32 hard-IP peripherals are internally hard-muxed onto specific `GPIOx_y` bits inside the RV32 silicon macro (see cheat sheet below). With `ag32_gpio_allpins_*.bin`, call `PERIPHERAL_ENABLE(...)` / `GPIO_AF_ENABLE(...)` in pure C with no Supra! |
| **Full-Duplex Soft-SPI / Multi-UART / Arbitrary Cross-Chip Hard-AF Matrix** | **TBD (Use custom `.ve`)** | AG32's hard `SPI0/1` is QSPI/half-duplex flash-oriented; full-duplex soft-SPI or extra soft-UART IP requires ~400–600 extra LUTs, which does not fit alongside the 1,626-LUT ProbeX streamer in a 2,112-LUT die. For custom peripheral pinouts or standalone soft-SPI, edit `.ve` and rebuild in ~50 s (Section 5). |

### AG32 Silicon Hard-IP ↔ `GPIOx_y` Alternate-Function Cheat Sheet

When using `ag32_gpio_allpins_*.bin`, enabling any hard peripheral in C (`GPIO_AF_ENABLE(...)`) routes it to these silicon-fixed `GPIOx_y` pins:

| Hard Peripheral | Silicon `GPIOx_y` Mapping |
| :--- | :--- |
| **`SPI0`** (QSPI / Half-Duplex) | `SI_IO0=GPIO0_0`, `SO_IO1=GPIO0_1`, `WPN_IO2=GPIO0_2`, `HOLDN_IO3=GPIO0_3`, `SCK=GPIO4_5`, `CSN=GPIO4_6` |
| **`SPI1`** | `SI_IO0=GPIO0_4`, `SO_IO1=GPIO0_5`, `WPN_IO2=GPIO0_6`, `HOLDN_IO3=GPIO0_7`, `SCK=GPIO4_7`, `CSN=GPIO5_0` |
| **`I2C0` / `I2C1`** | `I2C0: SCL=GPIO3_4, SDA=GPIO3_5` · `I2C1: SCL=GPIO3_6, SDA=GPIO3_7` |
| **`UART0`** (CDC-UART) | `RXD=GPIO6_1`, `TXD=GPIO7_6`, `CTS=GPIO6_0`, `RTS=GPIO7_5` |
| **`UART1..4`** | `UART1: RX=GPIO6_3, TX=GPIO8_0` · `UART2: RX=GPIO6_5, TX=GPIO8_2` · `UART3: RX=GPIO6_7, TX=GPIO8_4` · `UART4: RX=GPIO7_1, TX=GPIO8_6` |
| **`CAN0`** | `RX0=GPIO7_3`, `TX0=GPIO8_7`, `INT_IN=GPIO7_2` |
| **`GPTIMER0..4` CH0..3** | `TIM0=GPIO1_0..3`, `TIM1=GPIO1_4..7`, `TIM2=GPIO2_0..3`, `TIM3=GPIO2_4..7`, `TIM4=GPIO3_0..3` |

---

## 3. Prebuilt Pinout Tables (`ag32_fpga_probex_*.bin`)

Reserved on every package: **USB0 D-/D+** (`L100: PIN_70/71`, `L48: PIN_32/33`, `Q32: PIN_21/22`) and **AG32 self-debug JTAG/SWD** (`L100: PIN_72/76/77/89/90`, `L48: PIN_34/37/38/39/40`, `Q32: PIN_23..27`).

| Signal / Pool | Default `PIN_MUX` Pad | `AGRV2KL100` (LQFP100) | `AGRV2KL48` (LQFP48) | `AGRV2KQ32` (QFN32) |
| :--- | :---: | :--- | :--- | :--- |
| `dbg_pad[0]` (Default `SWCLK/TCK`) | `0` | `PIN_4` | `PIN_15` (`PA5`) | `PIN_12` (`PA5`) |
| `dbg_pad[1]` (Default `SWDIO/TMS`) | `1` | `PIN_3` | `PIN_17` (`PA7`) | `PIN_14` (`PA7`) |
| `dbg_pad[2]` (Default `TDI`) | `2` | `PIN_2` | `PIN_16` (`PA6`) | `PIN_13` (`PA6`) |
| `dbg_pad[3]` (Default `TDO`) | `3` | `PIN_7` | `PIN_14` (`PA4`) | `PIN_11` (`PA4`) |
| `dbg_pad[4]` (Default `nRST`) | `4` | `PIN_15` | `PIN_18` (`PB0`) | `PIN_15` |
| `dbg_pad[5]` (Default `nTRST`) | `5` | `PIN_1` | `PIN_19` (`PB1`) | `PIN_10` (`PA3`) |
| `dbg_pad[6]` (Default `DIR`) | `6` | `PIN_5` | `PIN_13` (`PA3`) | `PIN_9` (`PA2`) |
| `dbg_pad[7]` (Spare / Remappable) | `7` | `PIN_16` | `PIN_12` (`PA2`) | `PIN_8` (`PA1`) |
| `UART0_UARTTXD` (CDC-UART TX) | Fixed | `PIN_45` | `PIN_30` (`PA9`) | `PIN_28` |
| `UART0_UARTRXD` (CDC-UART RX) | Fixed | `PIN_46` | `PIN_31` (`PA10`) | `PIN_29` |
| `I2C0_SCL` / `I2C0_SDA` | Fixed | `PIN_35` / `PIN_36` | `PIN_42` / `PIN_43` | *(use `allpins`)* |
| `GPIO8_0..3` (Fallback / LED) | Fixed | `PIN_44/41/38/98` | `PIN_25/26/27/28` + `PIN_2` (`GPIO4_0`) | `PIN_7/18/19/20` + `PIN_1` (`GPIO4_0`) |

---

## 4. RTL Architecture Overview

| File | Description |
| :--- | :--- |
| [`rtl/sync_fifo_sdp.v`](rtl/sync_fifo_sdp.v) | Ultra-lean single-clock Simple Dual-Port M9K FIFO with 1-FF hazard guard (zero 32-bit bypass mux overhead) and TX hardware replay loop (`ENABLE_LOOP=1`, 4-bit `loop_len` `1..15`, 8-bit `loop_rem` `0=infinite`) |
| [`rtl/dbg_cmd_streamer.v`](rtl/dbg_cmd_streamer.v) | Bus-agnostic Glasgow-style async micro-instruction engine: SWD (1..4096w burst + Auto-WAIT retry), JTAG (Shift / 23-bit inline TMS / packed 2b-pair + hardware WAIT-safe `OP_ARM_JTAG_DRW` burst & `stream_emit_all` mode), WCH 2-wire RVSWD, `clk_div=0` 3-cycle fast mode (`26.67 MHz` @ 80 MHz), and `ENABLE_PACED=1` hardware-paced 16-bit period + 24-bit cycle-counter sampler |
| [`rtl/ag32_ahb_probex_top.v`](rtl/ag32_ahb_probex_top.v) | 15-LUT `SYSCLK -> FAB_CLK` 2-phase AHB-Lite bridge + single-clock M9K FIFOs (`256×32` TX + `512×32` RX = `3/4` M9K) + latched `RX_OVF` loop auto-halt + 8-pin software-routable `PIN_MUX` (`0x30`) Crossbar (`MAGIC = 0x50584147` @ `0x6000_0000`) |
| [`sim/tb_dbg_cmd_streamer.v`](sim/tb_dbg_cmd_streamer.v) | Self-checking Vivado `xsim` testbench verifying AHB, `PIN_MUX` pad remapping, SWD burst + 3×WAIT auto-retry, JTAG IDCODE & pair scan, WCH RVSWD, and exact `400/400/400`-cycle (`200.000 kHz`) zero-jitter paced SWD & ARM-JTAG stream loops with `ACK=WAIT` injection |

---

## 5. Rebuilding Bitstreams Yourself (Custom `.ve` / RTL Edits)

### Prerequisites
- **AGM Supra + Yosys SDK** (`AgRV_pio`; set `AGRV_SDK_DIR` if not in `~/.platformio` or `C:\AgRV_pio`)
- **Python 3.9+**
- *(Optional)* **Xilinx Vivado `xsim`** for behavioral RTL verification

### Step A — Run Vivado `xsim` Simulation
```bash
# Run from repo root (Linux/macOS bash; on Windows PowerShell use $env:TEMP\ag32_xsim)
SIM_DIR="$(mktemp -d)"
(cd "$SIM_DIR" && \
  xvlog "$OLDPWD/fpga/ag32_fpga/rtl/sync_fifo_sdp.v" \
        "$OLDPWD/fpga/ag32_fpga/rtl/dbg_cmd_streamer.v" \
        "$OLDPWD/fpga/ag32_fpga/rtl/ag32_ahb_probex_top.v" \
        "$OLDPWD/fpga/ag32_fpga/sim/tb_dbg_cmd_streamer.v" && \
  xelab tb_dbg_cmd_streamer -s sim_top && \
  xsim sim_top -R)
rm -rf "$SIM_DIR"
```
Expected final line: `=== TB_DBG_CMD_STREAMER ALL TESTS PASS ===`.

### Step B — Build Single or All Packages with AGM Supra
```bash
# Build all 6 bitstreams (L100 + L48 + Q32, both FPGA Streamer and 0-LUT All-GPIO)
python fpga/ag32_fpga/build_ag32_fpga.py --package all --mode both --out-dir fpga/ag32_fpga/prebuilt

# Or build just one package (e.g. QFN32 FPGA streamer after editing PACKAGE_SPECS["q32"]["fpga_ve"])
python fpga/ag32_fpga/build_ag32_fpga.py --package q32 --mode fpga --out-dir fpga/ag32_fpga/prebuilt
```
