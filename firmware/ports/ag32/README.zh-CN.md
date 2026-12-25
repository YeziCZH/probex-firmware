# 用 AGM AG32 做片上 FPGA 加速的 ProbeX 调试器（`ports/ag32` + `boards/ag32_fpga`）

[English](README.md) | [简体中文](README.zh-CN.md)

基于 **AGM AG32（`AG32VF303` / `AG32VF407` / `AG32VH407`，同为 `AGRV2K` die）** 的独立开源 **片上 2K-LUT FPGA 硬件加速 ProbeX V2.0 调试器**。仓库内置 **LQFP100 / LQFP48 / QFN32** 三封装预编译比特流，支持 **免 AGM Supra 纯 C 换脚** 与 **0-LUT 200 MHz ITIM GPIO 自动降级**。

一根 USB 2.0 全速线即可同时提供：**Arm SWD / JTAG**、**RISC-V 四线 JTAG**、**WCH 单线 SDI / 两线 RVSWD**、**Cortex-M 原生调试原语**、**`ARM_OP_SAMPLE_STREAM (0x10)` 200–300 kS/s 零抖动硬件定频连续采样**，以及 **CDC-ACM 虚拟串口**。

---

## 1. 支持的芯片与封装

三款主流 AG32 封装共用同一颗 `AGRV2K` die（单核 RV32IMAFC + 128 KiB SRAM + 16 KiB 共享 I-Cache/ITIM + ChipIdea USB 2.0 FS + 2,112-LUT / 4-M9K FPGA），运行**同一份 MCU 固件源码**，构建时按 `-DAG32_PACKAGE` 自动内嵌 [`fpga/ag32_fpga/prebuilt/`](../../../fpga/ag32_fpga/prebuilt/) 中对应的预编译比特流：

| 封装（`-DAG32_PACKAGE=`） | 代表型号 | Flash / SRAM | 典型形态 | 预编译 FPGA 加速流 | 预编译 0-LUT 全 GPIO |
| :--- | :--- | :---: | :--- | :--- | :--- |
| **`l100`**（`AGRV2KL100`） | `AG32VF407VET6`、`AG32VH407` | 1 MiB / 128 KiB | LQFP100 开发板 / 板载调试器 | `ag32_fpga_probex_l100.bin` | `ag32_gpio_allpins_l100.bin` |
| **`l48`**（`AGRV2KL48`） | `AG32VF303CCT6`、`AG32VF407CCT6` | 256 KiB / 1 MiB | LQFP48（BluePill 封装） | `ag32_fpga_probex_l48.bin` | `ag32_gpio_allpins_l48.bin` |
| **`q32`**（`AGRV2KQ32`） | `AG32VF303K8U6`、`AG32VF407K` | 256 KiB / 1 MiB | QFN32 迷你 USB-C 棒状调试器 | `ag32_fpga_probex_q32.bin` | `ag32_gpio_allpins_q32.bin` |

> **256 KiB Flash 底部约束**：[ag32_flash.ld](ag32_flash.ld) 强制 `FLASH_SIZE = 256K`，保证全功能固件连同内嵌的 `32.5 KB` FPGA 比特流能直接装进最小容量的 `AG32VF303`，仍余超过 45 KiB 空间。

---

## 2. 烧录固件与首次连接

构建产物为单文件镜像（`probex` ELF 与 `probex.bin`，烧录基址 `0x8000_0000`）。冷启动时 `board_profile.c` 直接从 Flash 调用 `FCB_AutoDecompress()` 配置片上 FPGA（不占 SRAM 缓冲），随后枚举为 **ProbeX AG32 FPGA**（`VID:PID = 34b7:8003`，序列号 `PXAG-<8位芯片ID>`）。

### 使用 `probe-rs` 烧录（推荐）
```bash
# 通过 CMSIS-DAP / akaLink 连接 AG32 自身的 SWD 调试口
probe-rs download --chip AG32VF407 --protocol swd --speed 2000 --verify build/ag32-gcc/probex
probe-rs reset    --chip AG32VF407 --protocol swd --speed 2000
```

### 使用 OpenOCD 烧录（AgRV SDK）
```bash
openocd -f interface/cmsis-dap.cfg -c "transport select swd; adapter speed 2000" \
  -f target/agrv2k.cfg -c "program build/ag32-gcc/probex.bin 0x80000000 verify reset exit"
```

### 检查 USB 枚举（Windows 与 Linux）
- **Windows**：Vendor 调试隧道（IF0）基于 MS OS 2.0 自动免驱挂载 WinUSB，CDC 串口（IF1/IF2）自动挂载系统原生 COM 口。
- **Linux**：Vendor Bulk IF0 免驱走 `libusb-1.0`，内核 `cdc_acm` 自动挂载 `/dev/ttyACM0`。如需普通用户免 `sudo` 访问，添加 udev 规则：
  ```udev
  SUBSYSTEM=="usb", ATTR{idVendor}=="34b7", ATTR{idProduct}=="8003", MODE="0666"
  ```
- 用最新版 [`probex-cli`](https://github.com/probex-embedded/probex-host-tools/releases/latest)（`v0.2.6+`）验证连接：
  ```bash
  probex-cli probes
  probex-cli --probe PXAG-XXXXXXXX probe-info
  probex-cli --probe PXAG-XXXXXXXX --device stm32f103ze --transport swd --clock-hz 20000000 core-info
  ```

---

## 3. 接线与默认引脚表

> **仅接 3.3 V 逻辑**：目标板须独立供电并与探针共地。芯片本身不带 VTref 检测、电平转换或过压保护（如需宽压请在外围板加电平转换）。

| 信号 / 引脚池 | 默认 `PIN_MUX` 槽位 | `AGRV2KL100`（LQFP100） | `AGRV2KL48`（LQFP48） | `AGRV2KQ32`（QFN32） | 目标板信号 |
| :--- | :---: | :--- | :--- | :--- | :--- |
| `dbg_pad[0]` | `0` | `PIN_4` | `PIN_15`（`PA5`） | `PIN_12`（`PA5`） | `SWCLK` / `JTAG TCK` / `RVSWD SWCLK` |
| `dbg_pad[1]` | `1` | `PIN_3` | `PIN_17`（`PA7`） | `PIN_14`（`PA7`） | `SWDIO` / `JTAG TMS` / `WCH SWIO` |
| `dbg_pad[2]` | `2` | `PIN_2` | `PIN_16`（`PA6`） | `PIN_13`（`PA6`） | `JTAG TDI` |
| `dbg_pad[3]` | `3` | `PIN_7` | `PIN_14`（`PA4`） | `PIN_11`（`PA4`） | `JTAG TDO` |
| `dbg_pad[4]` | `4` | `PIN_15` | `PIN_18`（`PB0`） | `PIN_15` | `nRESET`（开漏，目标侧上拉） |
| `dbg_pad[5]` | `5` | `PIN_1` | `PIN_19`（`PB1`） | `PIN_10`（`PA3`） | `nTRST` |
| `dbg_pad[6]` | `6` | `PIN_5` | `PIN_13`（`PA3`） | `PIN_9`（`PA2`） | `DIR`（可选外置方向控制） |
| `dbg_pad[7]` | `7` | `PIN_16` | `PIN_12`（`PA2`） | `PIN_8`（`PA1`） | 备用 / 软件重映射槽 |
| `UART0_UARTTXD` | 固定 | `PIN_45` | `PIN_30`（`PA9`） | `PIN_28` | 目标 `RX`（CDC 默认 115200 8N1） |
| `UART0_UARTRXD` | 固定 | `PIN_46` | `PIN_31`（`PA10`） | `PIN_29` | 目标 `TX` |
| `I2C0_SCL` / `SDA` | 固定 | `PIN_35` / `PIN_36` | `PIN_42` / `PIN_43` | *（见 `allpins`）* | 硬件 I2C0 |
| `GPIO8_0..3` | 固定 | `PIN_44/41/38/98` | `PIN_25/26/27/28` | `PIN_7/18/19/20` | 0-LUT 降级口 / 状态灯 |

三封装固定保留：**USB0 D−/D+**（`L100: PIN_70/71`，`L48: PIN_32/33`，`Q32: PIN_21/22`）及 **AG32 自调试 JTAG/SWD**（`L100: PIN_72/76/77/89/90`，`L48: PIN_34/37..40`，`Q32: PIN_23..27`）。

### 接 STM32 的 20 针调试口
- **SWD（3 根线）**：`GND` 接 4 脚，`dbg_pad[1]`（`SWDIO`）接 7 脚，`dbg_pad[0]`（`SWCLK`）接 9 脚。
- **Arm JTAG（再加 2 根）**：`dbg_pad[2]`（`TDI`）接 5 脚，`dbg_pad[3]`（`TDO`）接 13 脚。
- **可选硬件复位**：`dbg_pad[4]`（`nRESET`）接 15 脚。
- 首次调试建议先用 `1 MHz` 读出 `DPIDR = 0x1BA01477`（SWD）或 `IDCODE = 0x3BA00477`（STM32F1 JTAG），再切到 `20 MHz`。

---

## 4. 免 AGM Supra 纯 C 改引脚

1. **FPGA 硬件加速模式（`-DAG32_BITSTREAM_MODE=fpga`，默认）**：  
   直接在 [`boards/ag32_fpga/board_pins.h`](../../boards/ag32_fpga/board_pins.h)（或 CMake 传参 `-DAG32_FPGA_PAD_SWCLK=7`）修改 `AG32_FPGA_PAD_SWCLK` / `SWDIO` / `TDI` / `TDO` / `NRST` / `NTRST` / `DIR`（取值 `0..7`）。启动时固件通过写硬件 `PIN_MUX`（`0x30`）8 路交叉开关即时完成换脚。
2. **0-LUT 全 GPIO + 硬外设 AF 模式（`-DAG32_BITSTREAM_MODE=gpio-allpins`）**：  
   内嵌 `ag32_gpio_allpins_{l100,l48,q32}.inc`（`0 LUT / 0 M9K`，主频升至 **`200 MHz SYSCLK / 100 MHz BUSCLK`**）。开机检测到 `MAGIC != 0x50584147` 后自动切入 **200 MHz ITIM PL061 GPIO 引擎**，你可以在 `board_pins.h` 任选空闲 `GPIO0..GPIO9`，或直接调用 `GPIO_AF_ENABLE(...)` 启用硬核 `UART0..4` / `SPI0/1` / `I2C0/1` / `GPTIMER0..4` / `CAN0`。

各封装完整引脚对照表与硬外设 AF 速查表见 [`fpga/ag32_fpga/README.md`](../../../fpga/ag32_fpga/README.md)。

---

## 5. 实硅验证性能数据

以下数据全部在 **`AG32VF407`** 实片上通过 USB 2.0 全速测得（`PROBER_MAX_WIRE_PAYLOAD=4080`，`0` 次 USB 重试/看门狗，已在 Windows 11 与 Linux WSL `libusb-1.0 + cdc_acm` 双平台实机验证）：
- **FPGA 模式**：`160 MHz SYSCLK / 80 MHz FAB_CLK / 60 MHz USB`（`PLLVCO = 480 MHz`，`1,576/2,112 LUT (74%)`，`3/4 M9K`，`L100 / L48 / Q32` 三封装 Setup & Hold 全部正裕量收敛）。
- **0-LUT `gpio-allpins` 模式**：`200 MHz SYSCLK / 100 MHz BUSCLK / 60 MHz USB`（`PLLVCO = 600 MHz`，`0 LUT / 0 M9K`）。

### 批量内存读写吞吐（`probex-cli ram-speed`，带全量校验与恢复）

| 模式与目标芯片 | 线速时钟（ILA 实拍） | 读取（`B/s`） | 写入（`B/s`） | 说明 |
| :--- | :---: | :---: | :---: | :--- |
| **FPGA ARM-JTAG 硬件突发**（`STM32F103ZET6` @ 64 MHz） | **20.0 MHz**（50.0% 占空比） | **`1,020,103 B/s`** | **`905,257 B/s`** | 64 KiB × 16 轮（1 MiB）；写入超越 Pico 2（`880 KB/s`） |
| **FPGA ARM SWD 硬件突发**（`STM32F103ZET6` @ 64 MHz） | **20.0 MHz**（50.0% 占空比） | **`1,016,860 B/s`** | **`904,632 B/s`** | 64 KiB × 16 轮（1 MiB）；写入超越 Pico 2（`881 KB/s`） |
| **FPGA ARM SWD 硬件突发**（`STM32F103ZET6` @ 8 MHz HSI） | **20.0 MHz**（50.0% 占空比） | **`1,001,832 B/s`** | **`900,981 B/s`** | 硬件 Auto-WAIT 自动重试无感适配低速目标 |
| **FPGA WCH 两线 RVSWD**（`CH32V467VET6`，ITIM + 4-pair） | **20.0 MHz**（50.0% 占空比） | **`621,899 B/s`** | **`624,692 B/s`** | 32 KiB × 8 轮，QingKe progbuf，80 MHz ILA 验波 |
| **0-LUT ITIM GPIO WCH RVSWD**（`CH32V467VET6`，`200/100 MHz`） | **6.5–7.3 MHz 发 / 5.0 MHz 收** | **`263,161 B/s`** | **`296,034 B/s`** | 32 KiB × 6 轮，76.2% 总线利用率，零 LUT |
| **0-LUT ITIM GPIO SWD**（`STM32F103ZET6`，纯 C `GPIO0`） | **8–10 MHz** | `231,510 B/s` | `240,404 B/s` | 免 Supra 纯 C 降级后端 |

### 连续硬件定频采样（`ARM_OP_SAMPLE_STREAM 0x10`，`STM32F103ZET6` `DWT->CYCCNT @ 64 MHz`）

| 协议与编码 @ 20 MHz | 目标采样率 | 采样点数 | USB FS 速率 | 80 MHz 硬件网格（`min/med/max`） | 目标 `64 MHz DWT` 标准差 | 完整性 |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| **SWD Enc 5**（无压缩 `256×u32`） | **`200.000 kS/s`** | **524,288**（`2.626 s`） | **`818.2 KB/s`** | **`400 / 400 / 400`**（`5.0000 µs`，**`0.00 ns`**） | **`12.5 ns`**（<1 个目标周期） | `dropped=0`、`missed=0`、`2048/2048` CRC32 PASS |
| **SWD Enc 4**（自适应压缩） | **`200.000 kS/s`** | **65,536**（`0.328 s`） | `126.1 KB/s` | **`400 / 400 / 400`**（`5.0000 µs`，**`0.00 ns`**） | **`12.9 ns`** | `dropped=0`、`missed=0`、`256/256` CRC32 PASS |
| **SWD Enc 4**（自适应压缩） | **`250.000 kS/s`** | **65,536**（`0.262 s`） | `157.4 KB/s` | **`320 / 320 / 320`**（`4.0000 µs`，**`0.00 ns`**） | **`11.2 ns`** | `dropped=0`、`missed=0`、`256/256` CRC32 PASS |
| **SWD Enc 4**（自适应，`code=1`） | **`300.000 kS/s`** | **65,536**（`0.221 s`） | `187.8 KB/s` | **`267 / 267 / 267`**（`3.3375 µs`，**`0.00 ns`**） | **`18.5 ns`** | `dropped=0`、`missed=0`、`256/256` CRC32 PASS |
| **ARM-JTAG Enc 5**（无压缩） | **`200.000 kS/s`** | **65,536**（`0.332 s`） | **`808.9 KB/s`** | **`400 / 400 / 400`**（`5.0000 µs`，**`0.00 ns`**） | 实测通过 | `dropped=0`、`missed=0`、`256/256` CRC32 PASS |
| **ARM-JTAG Enc 4**（自适应） | **`250.000 kS/s`** | **65,536**（`0.264 s`） | `28.3 KB/s` | **`320 / 320 / 320`**（`4.0000 µs`，**`0.00 ns`**） | 实测通过 | `dropped=0`、`missed=0`、`256/256` CRC32 PASS |

### 单帧周期采样（`ARM_OP_PERIODIC_DUMP 0x07`，`STM32F103ZET6` @ 64 MHz）

| 协议 @ 20 MHz | 自由跑极限（`period=0 µs`） | `5 µs`（200 kHz） | `10 µs`（100 kHz） | `20 µs`（50 kHz） |
| :--- | :---: | :---: | :---: | :---: |
| **FPGA ARM SWD**（`zero-stat` ITIM 快路径） | **`217.4 kHz`**（中位 `4.600 µs`，最快 `4.162 µs`，均值 `214.2 kHz`） | **`193.2 kHz`**（`48.3 ns` 标准差） | `99.0 kHz`（`43.8 ns`） | `49.6 kHz`（`44.2 ns`，0 毛刺） |
| **FPGA ARM-JTAG**（流水 ITIM `scan35`） | **`212.2 kHz`**（中位 `4.713 µs`，目标标准差 `36 ns`） | **`193.7 kHz`**（中位 `5.162 µs`） | `98.6 kHz`（`118 ns`） | `49.7 kHz`（探针 `17 ns` / 目标 `29 ns`） |

---

## 6. 架构设计与硅片级工程约束

### 单核 RV32 + 80 MHz FPGA 自主采样架构
相比 RP2350 靠双核（Core 0 USB + Core 1 采样），AG32 只有**单颗 RV32 内核**，因此我们把 **80 MHz 片上 FPGA 硬件流处理器做成真正的硬实时采样协核**：
- **零抖动晶振级采样网格**：TX 侧 M9K 硬件回放循环（`sync_fifo_sdp.v`，4-bit `loop_len` `1..15`，8-bit `loop_rem` `0=无限`）自主循环执行 `OP_PACE_MARK` + `OP_SWD_XFER` / `OP_ARM_JTAG_DRW(stream_emit_all=1)`，硬件定时分辨率 **`12.5 ns`**，彻底隔离 CPU 中断与 USB 帧调度抖动，零累计漂移。
- **双级硬件+软件深缓冲**：FPGA 片内 **`512×32` 双 M9K RX FIFO** 可缓冲 **`1.28 ms @ 200 kS/s`**（256 对 `(ts, val)`）；发生总线不可恢复错误或 `RX_OVF` 时，硬件自动锁存 `STAT[16]` 并**立刻停住循环**，杜绝 `(ts, val)` 错位。RV32 侧批量抽干到 **16 块（`32 KiB`）SRAM 环形队列**（`20.5 ms @ 200 kS/s`），实时计算 IEEE CRC32 与自适应压缩，并通过 ChipIdea USB FS（`0x81/0x02` Vendor、`0x83/0x04/0x85` CDC）多块合并链式发送。

### `ARM_OP_SAMPLE_STREAM (0x10)` 在 AG32 上的协议实现
- 通过上游标准 `PROBEX_ARM_WORKER=1` 钩子在 [`boards/ag32_fpga/ag32_arm_stream.c`](../../boards/ag32_fpga/ag32_arm_stream.c) 中完整实现 Encodings **`0`（原始）、`1`（时间残差）、`2`（时间+ZigZag/XOR）、`3`（1–4 通道 banked + 步进预测）、`4`（网格+自适应+多块 USB 合并）、`5`（网格+无压缩 `256×u32`+IEEE CRC32）**，对 `firmware/src/` 零侵入。
- **时间戳基准**：24-bit 硬件周期计数器按 **`FAB_CLK = 80 MHz`（`12.5 ns/tick`）** 递增（`200 kS/s = 400 ticks`，`250 kS/s = 320 ticks`，`300 kS/s = 267 ticks`），名义间隔写入块头/终端回执。
- **单通道流水对齐与无毛刺停流**：SWD 与 ARM-JTAG 单通道均执行 1 次循环前 priming read 与停流后 `RDBUFF` 尾读，保证样本 `i` 与时间戳 `i` 严格 1:1 对应；停止时 `ag32_dbg_fpga_paced_stop()` 先写 `CTRL = 0U` 等待在途帧结束，再经 `RAW_EN` 锁低时钟 → `SOFT_RST` → 恢复 `OP_CFG` → 释放 `RAW_EN`，杜绝总线毛刺。

### 已永久固化的硅片避坑约束
1. **16 KiB 四路共享 I-Cache/ITIM**：Flash-XIP 启动阶段代码在 `0x8000_0000` 运行，`.text.itim` 必须 **`<= 12,288 B`**（最多占 3 路），至少留 1 路（4 KiB）作 Flash I-Cache，已通过 `ASSERT(__itim_text_size <= 12288)` 固化在 [ag32_flash.ld](ag32_flash.ld)。
2. **Linux / Windows 跨平台 `.text.sram` 匹配**：[ag32_flash.ld](ag32_flash.ld) 使用 `*.c.o*` 通配符，保证 USB DCD、ChipIdea 驱动与调试热路径在 Linux（`.c.o`）和 Windows（`.c.obj`）下同样全部落入零等待 SRAM。
3. **PLL 锁定与信号完整性**：`PLLVCO` 严格低于 1200 MHz（FPGA 模式 `480 MHz`、0-LUT 模式 `600 MHz`），确保秒锁与精确 `60.000 MHz` USB 时钟；`dbg_pad` 维持默认 8 mA 驱动强度（`CFG_PDRCTRL=4'b0100`），适配 100 Ω 阻抗走线避免振铃。

---

## 7. Linux 与 Windows 双平台构建（GCC / Clang 均支持）

无需安装 AGM Supra，标准 RISC-V GCC 在 **Linux** 和 **Windows** 下均开箱即编。

### 第一步：拉取开源依赖
```bash
mkdir -p firmware/build/deps
git clone https://github.com/OS-Q/framework-agrv_sdk.git firmware/build/deps/agrv_sdk
git -C firmware/build/deps/agrv_sdk checkout 3c729cb4745330e8cd1c9aac48c73bdf997fc9b0
git clone https://github.com/cherry-embedded/CherryUSB.git firmware/build/deps/CherryUSB
git -C firmware/build/deps/CherryUSB checkout b6076abe8b1ebd38416ceed27b30d9533f870970
```

### 第二步：准备 RISC-V GCC 工具链
- **Ubuntu / Debian / WSL（Linux）**：
  ```bash
  sudo apt-get update && sudo apt-get install -y cmake ninja-build gcc-riscv64-unknown-elf picolibc-riscv64-unknown-elf
  ```
  [gcc-ag32.cmake](gcc-ag32.cmake) 会自动识别 Ubuntu 的 `/usr/lib/picolibc/riscv64-unknown-elf/picolibc.specs`，无需手工附加参数。
- **Windows**：安装 [xPack RISC-V GCC（`riscv-none-elf-gcc`）](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases) 或使用 `AgRV_pio` 自带 GCC（设置 `AGRV_SDK_DIR` 或将 `bin/` 加入 `PATH`）。

### 第三步：配置并编译（可选 `-DAG32_PACKAGE=l100|l48|q32`、`-DAG32_BITSTREAM_MODE=fpga|gpio-allpins|none`）

**方式 A — RISC-V GCC（推荐）**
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

**方式 B — RISC-V Clang / LLD**
```bash
cmake -S firmware -B firmware/build/ag32-clang -G Ninja \
  -DPROBEX_PORT=ag32 \
  -DCMAKE_TOOLCHAIN_FILE=ports/ag32/clang-ag32.cmake \
  -DRISCV_CLANG_ROOT=/path/to/riscv-clang \
  -DAG32_SDK_DIR="$PWD/firmware/build/deps/agrv_sdk" \
  -DPROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB"
cmake --build firmware/build/ag32-clang
```

### 双平台实测体积表（`l100/fpga`，全协议 + `0x10` 32 KiB 环缓 + 内嵌 `32.5 KB` 比特流）

| 工具链与平台 | `probex.bin` / Flash（`<= 256 KiB`） | `.text.itim`（`<= 12 KiB`） | `.text.sram` | 总 SRAM（`<= 128 KiB`） |
| :--- | :---: | :---: | :---: | :---: |
| **Linux GCC 14.2.0 + picolibc 1.8.10** | `205.4 KiB`（`210,376 B`） | `9,944 B` | `11,572 B` | `101.2 KiB` |
| **Windows GCC 11.1.0** | `204.5 KiB`（`209,432 B`） | `9,596 B` | `11,448 B` | `101.1 KiB` |
| **Windows Clang 23.1.7 + LLD** | `219.0 KiB`（`224,268 B`） | `11,216 B` | `11,724 B` | `102.8 KiB` |
| **Linux GCC 14.2.0（`gpio-allpins` 0-LUT）** | `179.3 KiB`（`183,564 B`） | `9,944 B` | `11,572 B` | `101.2 KiB` |

---

## 8. 测试与验证手册

1. **宿主机 C11 单元测试（Linux & Windows，`-Wall -Wextra -Werror`）**：
   ```bash
   cc -std=c11 -Wall -Wextra -Werror -DPROBEX_AG32_HOST_TEST=1 \
     -Ifirmware/boards/ag32_fpga -Ifirmware/src \
     firmware/tests/ag32_fpga_stream_test.c firmware/boards/ag32_fpga/ag32_dbg_fpga.c \
     -o /tmp/ag32_fpga_stream_test && /tmp/ag32_fpga_stream_test
   ```
2. **上游可移植性门禁（Linux / WSL）**：
   ```bash
   PROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB" firmware/scripts/check_portability.sh
   ```
3. **实板 `0x10` 连续采样回归（Linux & Windows，PyUSB + libusb）**：
   ```bash
   python3 firmware/tests/ag32_0x10_stream_test.py --serial PXAG-XXXXXXXX --target-mhz 64
   ```
4. **自定义 FPGA 仿真与 Supra 重编比特流**：详见 [`fpga/ag32_fpga/README.md`](../../../fpga/ag32_fpga/README.md)（Vivado `xsim` 与 `build_ag32_fpga.py`）。
