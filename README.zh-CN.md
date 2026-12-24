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
| **Pico 2 · USB FS · 混合区域采样** | 30 MHz | SWD **38.03 千组/秒** · JTAG **44.63 千组/秒** | 每组 4 个连续字和 1 个独立字，20 B，无压缩，5 秒内零丢组、零漏周期 |
| **RISC-V 内存与 RTT** | 30 MHz | 4 线 JTAG **1.85 / 1.82 MB/s** · cJTAG **627 / 628 kB/s** | 4 线 JTAG SEGGER RTT 达 **1.47 / 1.49 MB/s**（上/下行） |
| **WCH QingKe 调试** | 24 MHz / 10 MHz | RVSWD **700.6 kB/s**（CH32X315）· SDI **76.6 kB/s** | 支持同会话 SDI → RVSWD 切换 |
| **16 寄存器批量快照** | 30 MHz | Arm SWD **518 µs** · Arm JTAG **517 µs** · RISC-V JTAG **584–632 µs** | Arm 数据为 akaLink Lite 单批读取 Cortex-M R0–R15 的中位耗时 |
| **不停机自由采样** | 30 MHz | SWD **381,100 点/秒** · RISC-V JTAG **202,847 点/秒** | 单点 4 B。RISC-V 四段非连续内存合计 16 B 时为 **49,536 组/秒** |

## 支持硬件

当前 HPM53xx 参考移植提供以下五款板卡的固件。其他 MCU 可从[移植模板](firmware/ports/template/README.md)开始接入。

| 板卡 | 调试与外设 | 接线与升级 |
|---|---|---|
| **HSLink Pro v1.0 / v1.2.1 / v1.3.1** | 六种调试接口、nRESET、SPI、UART | VTref 1.7–5.0 V，保留 CherryUF2 |
| **HPM5301EVK Lite** | 六种调试接口、SPI、GPIO、UART | 固定 3.3 V，TinyUF2 或 XIP |
| **HPM5300EVK** | 六种调试接口、SPI、GPIO、UART | 固定 3.3 V，TinyUF2 或 XIP |
| **ProbeX OB**（`HPM5100EVKRevB`） | RISC-V JTAG / cJTAG、UART | 板载调试器，TinyUF2 |
| **akaLink Lite** | 六种调试接口、nRESET、UART | UART 与 TDI/TDO 共用引脚，TinyUF2 |
| [**Raspberry Pi Pico 2 (RP2350)**](firmware/ports/rp2350/README.md) | 实验支持，Arm SWD / JTAG、RISC-V JTAG / cJTAG、WCH SDI / RVSWD | 固定 3.3 V，nRESET、UART0，USB 全速 · BOOTSEL，独立 UF2 |

Pico 2 是 ProbeX 首款 **USB Full Speed（12 Mbit/s）** 探针。请从 [GitHub Releases](https://github.com/probex-embedded/probex-firmware/releases) 下载独立的 `ProbeX-Pico2-RP2350.uf2` 和同名 `.sha256`，校验后按住 BOOTSEL 接入 USB，将 UF2 复制到 RP2350 启动盘。HPM 压缩包仅适用于 HPM 板卡。 RISC-V 和 WCH 目标板验证仍待完成。

## HPM 快速开始

1. 对照[板型与接线说明](firmware/README.zh-CN.md)确认硬件型号、电平和引导程序。
2. 从[最新发行版](https://github.com/probex-embedded/probex-firmware/releases/latest)下载镜像包，核对校验和。
3. 已安装相应 UF2 引导程序的探针进入引导模式后，将匹配的 `.uf2` 文件复制到挂载的盘符，等待自动重启。HSLink Pro 只用 UF2 应用升级。写入 XIP 镜像会覆盖已有引导程序。

## 自动编译与打包

打开 [Build firmware](https://github.com/probex-embedded/probex-firmware/actions/workflows/firmware.yml)，选择 **Run workflow** 和要构建的分支。成功后从 **Artifacts** 下载构建产物，解压外层文件，在 ZIP 所在目录运行 `sha256sum -c *.zip.sha256`。镜像包内含 7 个应用镜像、4 个引导程序、许可文本和逐文件校验清单。

固件、工作流或许可证发生变动时，拉取请求和主分支推送会自动构建。普通构建以提交号区分。Actions 产物保留 30 天。

**发布正式版**。在要发布的提交上新建 `vMAJOR.MINOR.PATCH` 格式的 Git 标签并推送到 GitHub。工作流从标签读取应用固件版本，构建和校验通过后自动创建[正式版](https://github.com/probex-embedded/probex-firmware/releases)，生成发布说明并附上镜像 ZIP 和 `.zip.sha256` 校验文件。手动运行不会发布，重跑不会覆盖已有版本。

## 移植到自己的 MCU

[共享内核](firmware/src/)处理会话、命令分派和 Arm、RISC-V、WCH 目标访问。[平台接口](firmware/src/pal/probex_pal.h)负责计时、中断和 USB 初始化。[板级接口](firmware/boards/board_hal.h)负责引脚、电气控制和扫描时序。

先把 `CHERRYUSB_DIR` 指向本地 CherryUSB 源码目录，即可使用[移植模板](firmware/ports/template/README.md)构建内核静态库。这一步无需板卡 SDK。

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

交叉编译可参考 [Cortex-M7 示例](firmware/ports/cortex_m7/README.md)。在 `firmware/` 下运行 `./scripts/check_portability.sh` 可检查不同功能组合并执行离线测试。
