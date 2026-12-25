![ProbeX 开放 USB 调试协议与可移植固件](firmware/docs/figures/probex-header.svg)

[English](README.md) · [通信协议](firmware/docs/ProbeX-Protocol.zh-CN.md) · [移植指南](firmware/ports/template/README.md) · [固件下载](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**一把 USB 调试器，连接 Arm、RISC-V、WCH、FPGA 和外设测试夹具。**

ProbeX 是一套开放的 USB 调试协议，配有可移植的 C11 固件内核。上位机开发者可以用同一套通信逻辑接入不同探针，硬件开发者可以把内核移植到自己的 MCU。

## 为什么选择 ProbeX？

在芯片 Bring-up、嵌入式研发与自动化在板测试（HIL）中，开发者常常需要在桌面同时准备多个单功能工具：Arm 调试器、RISC-V 仿真器、沁恒（WCH）专用下载器、FPGA 烧录线以及 USB 转串口模块。

ProbeX 把这些能力集成到一台探针上，通过一根 USB 线连接上位机。具体支持哪些功能取决于板型。

- **六种调试接口和原始扫描**。支持 Arm SWD / JTAG、RISC-V JTAG / 两线 cJTAG（OScan1）、WCH 单线 SDI / 两线 RVSWD。FPGA 工具和自定义 TAP 链可以直接使用 Raw JTAG / Raw cJTAG。
- **外设与测试夹具**。通过 USB 虚拟串口读取目标日志，用 SPI 访问外部 NOR Flash，或用 GPIO 控制引脚、产生定时脉冲、捕获边沿。需要按顺序控制引脚和传输数据时，可以使用 [GPIO 与 SPI 联动](firmware/docs/ProbeX-GPIO-Protocol.md)。
- **高效的批量访问**。上位机提交一次任务，探针在本地执行连续的底层访问，减少 USB 往返。内存块读写、寄存器快照、双向 SEGGER RTT 和不停机采样都能利用这套机制。

## 同一套协议，如何适配不同硬件？

**按能力选择功能。** 上位机查询探针支持的接口、时钟和传输限制。板载探针可以只提供 RISC-V 调试，通用探针可以同时提供多种目标接口和外设。二者共用会话管理、请求匹配和错误处理。

**按通道扩展功能。** 每个逻辑通道有独立的标识、版本和命令集。新增外设时，固件通过[扩展接口](firmware/src/protocol/tunnel_dispatch.c)公布通道并注册处理函数。已有客户端可以继续使用原有通道。开发上位机请参阅[通信协议规格书](firmware/docs/ProbeX-Protocol.zh-CN.md)。

## 实测性能亮点

以下为参考硬件的实测值。吞吐量按 USB 净载荷计算，实际结果取决于探针、目标芯片、时钟和访问方式。WCH 数据来自参考 EVK，SDI 频率为时序参考。

![ProbeX USB 实测端到端吞吐对比图](firmware/docs/figures/probex-throughput-zh-CN.svg)

| 测试场景 | 调试接口与时钟 | 实测性能 | 说明 |
|---|---|---|---|
| **原始位流扫描（Raw Bitstream Scan）** | 30 MHz | **3.48 MB/s**（4 线 JTAG）· **1.06 MB/s**（2 线 cJTAG） | 适合 FPGA 比特流下载与高速链路扫描 |
| **Arm SRAM 读写与 RTT** | 30 MHz | SWD **2.32 / 2.31 MB/s** · JTAG **2.00 / 1.99 MB/s** | SWD SEGGER RTT 达 **2.01 / 1.96 MB/s**（上/下行） |
| **Pico 2 · USB FS · SRAM 读 / 写** | 30 MHz | SWD **1.069 / 0.881 MB/s** · JTAG **1.069 / 0.880 MB/s** | STM32F103ZET6，4 KiB，双请求队列，含 USB 往返 |
| **Pico 2 · USB FS · 定时采样** | 30 MHz | SWD **200 kSa/s** · JTAG **250 kSa/s** | 单个 32 位变量，每档近 600 万点，零丢样 |
| **AG32 FPGA · USB FS · SRAM 读 / 写** | 20 MHz | SWD **1.017 / 0.905 MB/s** · JTAG **1.020 / 0.905 MB/s** · RVSWD **622 / 625 kB/s** | 单核 `AG32VF407` + 片上 1,576-LUT FPGA（`STM32F103ZET6` / `CH32V467`），含 USB 往返 |
| **AG32 FPGA · USB FS · 硬件定频采样（`0x10`）** | 20 MHz | SWD **200 kSa/s** 无损未压缩（**0.00 ns** 硬件网格抖动）· 自适应可达 **300 kSa/s** | 80 MHz FPGA 硬件自主循环 + 512w M9K FIFO（目标 64 MHz DWT 实测标准差 `12.5 ns`，零丢样） |
| **RISC-V 内存与 RTT** | 30 MHz | 4 线 JTAG **1.85 / 1.82 MB/s** · cJTAG **627 / 628 kB/s** | 4 线 JTAG SEGGER RTT 达 **1.47 / 1.49 MB/s**（上/下行） |
| **WCH QingKe 调试** | 24 MHz / 10 MHz | RVSWD **700.6 kB/s**（CH32X315）· SDI **76.6 kB/s** | 支持同会话 SDI → RVSWD 切换 |
| **16 寄存器批量快照** | 30 MHz | Arm SWD **518 µs** · Arm JTAG **517 µs** · RISC-V JTAG **584–632 µs** | Arm 数据为 akaLink Lite 单批读取 Cortex-M R0–R15 的中位耗时 |
| **不停机自由采样** | 30 MHz | SWD **381,100 点/秒** · RISC-V JTAG **202,847 点/秒** | 单点 4 B。RISC-V 四段非连续内存合计 16 B 时为 **49,536 组/秒** |

## 支持硬件

| 板卡 | 调试与外设 | 接线与升级 |
|---|---|---|
| **HSLink Pro v1.0 / v1.2.1 / v1.3.1** | 六种调试接口、nRESET、SPI、UART | VTref 1.7–5.0 V，保留 CherryUF2 |
| **HPM5301EVK Lite** | 六种调试接口、SPI、GPIO、UART | 固定 3.3 V，TinyUF2 或 XIP |
| **HPM5300EVK** | 六种调试接口、SPI、GPIO、UART | 固定 3.3 V，TinyUF2 或 XIP |
| **ProbeX OB**（`HPM5100EVKRevB`） | RISC-V JTAG / cJTAG、UART | 板载调试器，TinyUF2 |
| **akaLink Lite** | 六种调试接口、nRESET、UART | UART 与 TDI/TDO 共用引脚，TinyUF2 |
| [**Raspberry Pi Pico 2 (RP2350)**](firmware/ports/rp2350/README.md) | Arm SWD / JTAG、RISC-V JTAG / cJTAG、WCH SDI / RVSWD | 固定 3.3 V，nRESET、UART0，USB 全速 · BOOTSEL，独立 UF2 |
| [**AGM AG32（`AG32VF303` / `VF407` / `VH407`）**](firmware/ports/ag32/README.zh-CN.md) | Arm SWD / JTAG、RISC-V JTAG、WCH SDI / RVSWD | 固定 3.3 V，nRESET、UART0、I2C0，USB 全速 · 片上 2K-LUT FPGA（支持 0-LUT GPIO 自动降级），`L100`/`L48`/`Q32` 单文件 `.bin` |

## 用 Pico 2 做调试器

Pico 2 是 ProbeX 首款 **USB 全速（12 Mbit/s）** 探针。调试一块 3.3 V 的 STM32，只需三根线。

1. 从[发布页](https://github.com/probex-embedded/probex-firmware/releases)下载 `ProbeX-Pico2-RP2350.uf2` 和同名的 `.sha256` 校验文件。
2. 按住 BOOTSEL 接入 USB，松开按键，把 UF2 拖到新出现的启动盘。重启后，电脑会识别出 **ProbeX Pico 2**。
3. 给目标板单独供电，接好共地线，GP3 接 SWDIO，GP4 接 SWCLK。[查看 JTAG、WCH 和串口接线](firmware/ports/rp2350/README.md#接线)。

## 用 AG32 做片上 FPGA 加速调试器

AG32（`AG32VF303` / `AG32VF407` / `AG32VH407`，同为 `AGRV2K` die）将单核 RV32IMAFC MCU 与 2,112-LUT / 4-M9K 片上 FPGA 合封一体。仓库已内置 **LQFP100（`L100`）**、**LQFP48（`L48`）**、**QFN32（`Q32`）** 三封装预编译比特流并直接打包进单文件 `probex.bin`——**无需安装 AGM Supra**。

1. 按芯片封装下载或编译对应 `probex.bin`（`-DAG32_PACKAGE=l100|l48|q32`，体积约 204 KiB，可直接装入 `256 KiB` Flash 的 `AG32VF303`）。
2. 用 `probe-rs` 或 `openocd` 烧写至 `0x80000000`。冷启动后 MCU 自动解压加载片上 FPGA 比特流，电脑即识别出 **ProbeX AG32 FPGA**（序列号 `PXAG-...`）。
3. 无需安装 Supra 即可在纯 C 中通过 `PIN_MUX` 任意重映射 8 个调试引脚，或切换 `-DAG32_BITSTREAM_MODE=gpio-allpins` 启用 0-LUT 200 MHz ITIM GPIO 降级引擎。详见 [AG32 接线、构建、换脚与 `0x10` 指南](firmware/ports/ag32/README.zh-CN.md)（[English](firmware/ports/ag32/README.md)）及 [开源 FPGA RTL 说明](fpga/ag32_fpga/README.md)。

## HPM 快速开始

1. 对照[板型与接线说明](firmware/README.zh-CN.md)确认硬件型号、电平和引导程序。
2. 从[最新发行版](https://github.com/probex-embedded/probex-firmware/releases/latest)下载镜像包，核对校验和。
3. 已安装相应 UF2 引导程序的探针进入引导模式后，将匹配的 `.uf2` 文件复制到挂载的盘符，等待自动重启。HSLink Pro 只用 UF2 应用升级。写入 XIP 镜像会覆盖已有引导程序。

## 自动编译与打包

在 [Build firmware](https://github.com/probex-embedded/probex-firmware/actions/workflows/firmware.yml) 里选择分支，点击 **Run workflow**。构建完成后，在 **Artifacts** 里按板型下载，解压后运行 `sha256sum -c *.sha256`。

- **Pico 2** 选 `ProbeX-Pico2-RP2350`，里面是可直接刷写的 UF2 和校验文件。
- **AG32（Linux + Windows 双平台 CI）** 选 `ProbeX-AG32-*`，在 `ubuntu-24.04` 与 `windows-latest` 上同步构建 `l100`、`l48`、`q32`（FPGA 模式）与 `l100`（`gpio-allpins` 0-LUT 模式）并校验 `<= 256 KiB` Flash、`<= 12 KiB` ITIM 与 `.text.sram` 映射。
- **HPM53xx** 选 `ProbeX-HPM53xx-…-images`，镜像包内有 7 个应用镜像、4 个引导程序和逐文件校验清单。

PR 和主分支上的固件改动会自动构建，产物保留 30 天。推送新的 `vMAJOR.MINOR.PATCH` 标签后，工作流会用标签中的版本号构建固件，并将 Pico 2 UF2、HPM 镜像包和各自的校验文件发布到 GitHub Releases。

## 移植到自己的 MCU

[共享内核](firmware/src/)处理会话、命令分派和 Arm、RISC-V、WCH 目标访问。[平台接口](firmware/src/pal/probex_pal.h)负责计时、中断和 USB 初始化。[板级接口](firmware/boards/board_hal.h)负责引脚、电气控制和扫描时序。

先把 `CHERRYUSB_DIR` 指向本地 CherryUSB 源码目录，即可使用[移植模板](firmware/ports/template/README.md)构建内核静态库。这一步无需板卡 SDK。

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

交叉编译可参考 [Cortex-M7 示例](firmware/ports/cortex_m7/README.md)。在 `firmware/` 下运行 `./scripts/check_portability.sh` 可检查不同功能组合并执行离线测试。
