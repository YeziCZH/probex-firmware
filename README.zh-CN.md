![ProbeX 开放 USB 调试协议与可移植固件](firmware/docs/figures/probex-header.svg)

[English](README.md) · [通信协议](firmware/docs/ProbeX-Protocol.zh-CN.md) · [移植指南](firmware/ports/template/README.md) · [固件下载](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX 是一套连接上位机与调试探针的开放 USB 协议。** 调试器、烧录工具和自动化测试程序可以共用一套通信逻辑，按需访问不同架构的目标芯片、扫描链和板载外设。本仓库提供协议规范和可移植的 C11 固件内核。

## ProbeX 的设计理念

### 通用性 · 换探针，复用上位机

建立连接时，上位机向探针查询可用的调试接口、命令集和传输限制。换一块探针后，工具可以根据实际能力选择操作方式，无需为每个板型维护一份功能清单。

不同目标可以保留各自的调试方式。上位机既可以通过 Arm、RISC-V 或 WCH 对应的命令访问目标，也可以直接提交原始 JTAG 或 cJTAG 扫描序列。它们共用会话管理、请求匹配和错误处理机制。

### 可扩展性 · 按功能增加通道

ProbeX 把相关命令组织成独立的逻辑通道。每个通道有自己的标识、版本和命令集。板卡可以按需提供 SPI、GPIO 等外设通道，已有调试通道的命令含义保持不变。

要增加自定义功能，固件通过[通道扩展接口](firmware/src/protocol/tunnel_dispatch.c)公布新通道并提供处理函数。支持该功能的上位机在发现通道后即可调用，其他客户端仍可使用原有通道。

### 高效性 · 把连续操作交给探针

读取一段内存或获取一组寄存器，底层可能需要多次总线访问。上位机一次提交任务，探针在本地执行这些访问并汇总结果，减少等待 USB 往返的时间。对于 RTT 日志、定时采样等持续产生的数据，探针可以分批回传，主机按协商的接收能力处理。

## 从哪里开始

- **开发上位机**　阅读[通信协议规格书](firmware/docs/ProbeX-Protocol.zh-CN.md)，了解能力发现、报文格式、命令示例和错误处理。
- **扩展外设**　参考 [GPIO 与 SPI 联动](firmware/docs/ProbeX-GPIO-Protocol.md)，了解如何组织操作序列和管理共享引脚。
- **使用现有探针**　查看[板型与接线](firmware/README.zh-CN.md)，选择[匹配的固件](https://github.com/probex-embedded/probex-firmware/releases/latest)。

## 移植到自己的 MCU

[共享内核](firmware/src/)处理会话、命令分派和 Arm、RISC-V、WCH 目标访问。[平台接口](firmware/src/pal/probex_pal.h)负责计时、中断和 USB 初始化。[板级接口](firmware/boards/board_hal.h)负责引脚、电气控制和扫描时序。

先把 `CHERRYUSB_DIR` 指向本地 CherryUSB 源码目录，即可使用[移植模板](firmware/ports/template/README.md)构建内核静态库。这一步无需板卡 SDK。

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

交叉编译可参考 [Cortex-M7 示例](firmware/ports/cortex_m7/README.md)。在 `firmware/` 下运行 `./scripts/check_portability.sh` 可检查不同功能组合并执行离线测试。

## 使用已有板卡

当前 HPM53xx 参考移植覆盖 HSLink Pro、akaLink Lite、ProbeX OB、HPM5300EVK 和 HPM5301EVK Lite。请先核对[板型与接线](firmware/README.zh-CN.md)，再[下载对应镜像](https://github.com/probex-embedded/probex-firmware/releases/latest)。HSLink Pro 只使用匹配的 UF2 应用，以保留 CherryUF2。
