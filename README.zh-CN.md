![ProbeX 开放 USB 调试协议与可移植固件](firmware/docs/figures/probex-header.svg)

[English](README.md) · [通信协议](firmware/docs/ProbeX-Protocol.zh-CN.md) · [移植指南](firmware/ports/template/README.md) · [固件下载](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX 是一套开放的 USB 调试协议。它让上位机描述要完成的调试任务，由探针在目标芯片旁执行对时序敏感的操作。** 仓库提供协议规范和可移植的 C11 固件内核。

## 为什么把调试任务交给探针？

假设电机控制器偶尔丢失一次反馈。打断点会改变控制循环的时序，而上位机逐次通过 USB 读取变量，采样间隔又会受到系统调度和通信延迟的影响。

在支持定时采样的探针和目标上，上位机只需指定内存地址、采样周期和样本数。探针按本地时钟读取变量，分批传回样本。目标可以继续运行，上位机则能把反馈值画成曲线，查看异常发生前后的变化。

## 一套协议如何适配不同的调试器？

- **减少 USB 往返。** 读取一段内存或抓取一组寄存器时，探针在本地完成连续的底层访问。上位机可以直接处理成组返回的数据。
- **连接时发现能力。** 探针报告支持的调试接口、传输限制和可选外设。上位机可以据此启用功能，同一套工具也能适配资源不同的探针。
- **保留对扫描链的控制。** 常规调试可以使用内存和寄存器操作。已有的 FPGA 工具或自定义调试流程也可以直接提交原始 JTAG 或 cJTAG 扫描序列。

开发上位机时，从[通信协议规格书](firmware/docs/ProbeX-Protocol.zh-CN.md)查看会话建立、报文格式、完整示例和错误处理。要对照固件实现，可以从[命令分派](firmware/src/protocol/tunnel_dispatch.c)进入各个通道。

## 移植到自己的 MCU

不同探针可以共用同一套上位机协议。[共享内核](firmware/src/)处理会话、命令分派和 Arm、RISC-V、WCH 目标访问。[平台接口](firmware/src/pal/probex_pal.h)负责计时、中断和 USB 初始化。[板级接口](firmware/boards/board_hal.h)负责引脚、电气控制和扫描时序。

先把 `CHERRYUSB_DIR` 指向本地 CherryUSB 源码目录，即可使用[移植模板](firmware/ports/template/README.md)构建内核静态库。这一步无需板卡 SDK。

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

交叉编译可参考 [Cortex-M7 示例](firmware/ports/cortex_m7/README.md)。在 `firmware/` 下运行 `./scripts/check_portability.sh` 可检查不同功能组合并执行离线测试。

## 使用已有板卡

当前 HPM53xx 参考移植覆盖 HSLink Pro、akaLink Lite、ProbeX OB、HPM5300EVK 和 HPM5301EVK Lite。请先核对[板型与接线](firmware/README.zh-CN.md)，再[下载对应镜像](https://github.com/probex-embedded/probex-firmware/releases/latest)。HSLink Pro 只使用匹配的 UF2 应用，以保留 CherryUF2。
