![ProbeX 开放 USB 调试协议与可移植固件](firmware/docs/figures/probex-header.svg)

[English](README.md) · [通信协议](firmware/docs/ProbeX-Protocol.zh-CN.md) · [移植指南](firmware/ports/template/README.md) · [固件下载](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX 是一套开放的 USB 调试探针协议，配有可移植的 C11 固件内核。** 你可以按协议编写上位机，把内核移植到自己的 MCU，或直接用已有板卡调试目标芯片。

比如，你想知道某个变量在故障发生前是怎么变化的。上位机可以把地址和采样周期交给探针，让探针在目标运行时定时读取内存，分批返回样本。读内存块、抓取寄存器快照也由探针在本地执行底层时序。需要自己控制扫描链时，同一条 USB 连接还能发送原始 JTAG 或 cJTAG 扫描命令。

## 用 13 个字节建立会话

主机发出的第一条命令是 `HELLO`。下面是一帧完整请求，关闭可选特性，并声明主机最多接收 8,180 字节的载荷。

```text
00 00 01 00 05 00 01 00   02 02 00 f4 1f
└────── 8 字节帧头 ─────┘   └─ 5 字节载荷 ─┘
```

第一个字节选择控制通道。探针在应答中原样返回标签 `01 00`，主机据此匹配请求。握手成功后，主机可以直接查询探针的能力。

| 主机命令 | 能查到什么 |
|---|---|
| `GET_FIRMWARE_INFO` | 当前固件和板型 |
| `ENUM_TUNNELS` | 支持哪些命令集，是否提供 SPI 和 GPIO 等外设通道 |
| `GET_LIMITS` | 请求和应答的长度上限、建议排队深度 |
| `ENUM_DEBUG_TRANSPORTS` | 可用的目标调试接口 |

[通信协议规格书](firmware/docs/ProbeX-Protocol.zh-CN.md)提供报文字节示例、应答格式和错误处理规则。想对照源码，可以从[帧分派](firmware/src/protocol/tunnel_dispatch.c)跟到[控制命令处理](firmware/src/protocol/tunnel_control.c)。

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
