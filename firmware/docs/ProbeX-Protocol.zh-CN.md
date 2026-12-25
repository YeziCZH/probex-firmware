# ProbeX V2.0 通信协议规格书（USB & TCP）

> **协议基线**：ProbeX Wire V2.0（`PROBER_PROTOCOL_MAJOR = 2, MINOR = 0`）· **文档版本**：v2.2（2026-12-25）· **语言**：[English](ProbeX-Protocol.md)<br>

---

## 目录

- [1. 协议概览与通道索引](#1-协议概览与通道索引)
  - [1.1 冻结范围与扩展策略](#11-冻结范围与扩展策略)
  - [1.2 逻辑通道（Tunnel）索引](#12-逻辑通道tunnel索引)
- [2. 传输绑定（USB & TCP）与通用帧格式](#2-传输绑定usb--tcp与通用帧格式)
  - [2.1 USB Bulk 传输绑定](#21-usb-bulk-传输绑定)
  - [2.2 TCP 流传输与双传输仲裁绑定](#22-tcp-流传输与双传输仲裁绑定)
  - [2.3 通用应用层帧格式](#23-通用应用层帧格式)
  - [2.4 协议状态码与错误响应规则](#24-协议状态码与错误响应规则)
- [3. 会话生命周期与资源仲裁](#3-会话生命周期与资源仲裁)
  - [3.1 会话阶段与握手前豁免命令](#31-会话阶段与握手前豁免命令)
  - [3.2 调试传输启用、互斥与释放路径](#32-调试传输启用互斥与释放路径)
  - [3.3 并发流、外设与状态重置矩阵](#33-并发流外设与状态重置矩阵)
- [4. Control 通道（`0x00` v2.0）](#4-control-通道0x00-v20)
  - [4.1 命令总表](#41-命令总表)
  - [4.2 握手、限流与诊断字段](#42-握手限流与诊断字段)
  - [4.3 调试传输枚举与能力位](#43-调试传输枚举与能力位)
  - [4.4 电气控制、状态灯与原生调试能力](#44-电气控制状态灯与原生调试能力)
- [5. 典型附接与读写完整报文示例](#5-典型附接与读写完整报文示例)
  - [5.1 RISC-V JTAG / cJTAG](#51-risc-v-jtag--cjtag)
  - [5.2 Arm SWD](#52-arm-swd)
  - [5.3 Arm JTAG](#53-arm-jtag)
  - [5.4 WCH RVSWD](#54-wch-rvswd)
  - [5.5 WCH SDI](#55-wch-sdi)
- [6. RISC-V Debug 通道（`0x01` v1.31）](#6-risc-v-debug-通道0x01-v131)
  - [6.1 命令总表](#61-命令总表)
  - [6.2 接口发现（`0x01`）与 128 位能力掩码](#62-接口发现0x01与-128-位能力掩码)
  - [6.3 DM（`0x05`）、Hart 状态、触发器（`0x18–0x1B`）、复位事务（`0x2C`）与 `FENCE.I`（`0x30`）](#63-dm0x05hart-状态触发器0x180x1b复位事务0x2c与-fencei0x30)
  - [6.4 内存访问扩展：Exact、流式读写（`0x15–0x17`）、批量与 Ring（`0x29–0x2A`）](#64-内存访问扩展exact流式读写0x150x17批量与-ring0x290x2a)
  - [6.5 有序 CSR 批量读写（`0x39`）](#65-有序-csr-批量读写0x39)
  - [6.6 RV32 原生调试事务（`0x3A`）](#66-rv32-原生调试事务0x3a)
  - [6.7 SEGGER RTT（`0x31` / `0x38`）与多区域周期采样（`0x2D`）](#67-segger-rtt0x31--0x38与多区域周期采样0x2d)
- [7. Arm CoreSight 通道（`0x03` v1.1）](#7-arm-coresight-通道0x03-v11)
  - [7.1 命令总表](#71-命令总表)
  - [7.2 Cortex-M 核心寄存器批量读写（`0x09`）](#72-cortex-m-核心寄存器批量读写0x09)
  - [7.3 Arm DFP 线上操作批处理（`0x0A` / `0x0B`）与 SWJ 引脚（`0x0D`）](#73-arm-dfp-线上操作批处理0x0a--0x0b与-swj-引脚0x0d)
  - [7.4 Cortex-M 原生调试事务（`0x0E`）](#74-cortex-m-原生调试事务0x0e)
  - [7.5 周期内存读取（`0x07`）、SEGGER RTT（`0x08`）与严格周期采样（`0x0F`）](#75-周期内存读取0x07segger-rtt0x08与严格周期采样0x0f)
- [8. 原始扫描与外设通道（`0x02` / `0x04` / `0x05` / `0x11`–`0x16`）](#8-原始扫描与外设通道0x02--0x04--0x05--0x110x16)
  - [8.1 Raw JTAG（`0x02`）与 Raw cJTAG（`0x05`）](#81-raw-jtag0x02与-raw-cjtag0x05)
  - [8.2 WCH Direct 通道（`0x04` v1.0）](#82-wch-direct-通道0x04-v10)
  - [8.3 SPI 通道（`0x11` v1.3）](#83-spi-通道0x11-v13)
  - [8.4 GPIO、模拟/PWM 与 CAN 通道索引](#84-gpio模拟pwm-与-can-通道索引)
- [附录 A：时钟频率档位与实际分频说明](#附录-a时钟频率档位与实际分频说明)
- [附录 B：物理层线端时序规格](#附录-b物理层线端时序规格)
- [附录 C：参考板型能力对照矩阵](#附录-c参考板型能力对照矩阵)

---

## 1. 协议概览与通道索引

### 1.1 冻结范围与扩展策略

**ProbeX V2.0 线协议已冻结。** 主机从首条 `HELLO` 起全程使用 V2.0 帧格式：

- **冻结内容**：8 字节小端序公共帧头、最长 `8,180 B` 载荷（总帧 `8,188 B`）、已发布的通道号、操作码、字段偏移、状态码与流式应答语义。
- **向后兼容扩展**：新增功能通过独立操作码、新通道号或能力位图公布，由主机在握手后动态发现；未声明或保留字段必须填 `0`；若响应体在未来次版本末尾追加新字段，主机应接受更长应答并忽略未知尾部，旧固件缺少尾部时按 `0` 处理。
- **破坏性变更**：仅在提升协议主版本（`PROBER_PROTOCOL_MAJOR`）时允许修改既有字段或语义。
- **传输无关性**：应用层帧与通道命令不绑定特定物理承载。[2.1 节](#21-usb-bulk-传输绑定)定义 USB Bulk 绑定，[2.2 节](#22-tcp-流传输与双传输仲裁绑定)定义 Ethernet / Wi‑Fi 探针和本地 Unix 代理共用的流式帧格式，以及 TCP 特有行为。所有传输复用同一应用帧与命令集，并由 `HELLO` 与 `GET_LIMITS` 协商载荷上限和并发深度。

### 1.2 逻辑通道（Tunnel）索引

实际可用通道取决于固件编译特性与板型，主机须以 `Control 0x02 (ENUM_TUNNELS)` 返回为准。

| `tunnel_id` | 通道名称 | 当前版本 | 规格位置 / 用途 |
|---:|---|---:|---|
| `0x00` | Control | `2.0` | [第 4 章](#4-control-通道0x00-v20)：会话握手、能力枚举、调试传输配置、电气与诊断 |
| `0x01` | RISC-V Debug | `1.31` | [第 6 章](#6-risc-v-debug-通道0x01-v131)：DTM/DMI、DM、寄存器/CSR 批量、多路径/流式内存、触发器、RTT、周期采样 |
| `0x02` | Raw JTAG | `1.4` | [8.1 节](#81-raw-jtag0x02与-raw-cjtag0x05)：IEEE 1149.1 四线 JTAG 打包扫描与序列扫描 |
| `0x03` | Arm CoreSight | `1.1` | [第 7 章](#7-arm-coresight-通道0x03-v11)：SWD/JTAG DP/AP、MEM-AP、核心寄存器批量、DFP 批处理、原生调试、观测 |
| `0x04` | WCH Direct | `1.0` | [8.2 节](#82-wch-direct-通道0x04-v10)：WCH SDI 专用接口寄存器（`CPBR` / `CFGR` / `SHDWCFGR`）读写 |
| `0x05` | Raw cJTAG | `1.4` | [8.1 节](#81-raw-jtag0x02与-raw-cjtag0x05)：IEEE 1149.7 两线 OScan1 扫描与 cJTAG 原语 |
| `0x11` | SPI | `1.3` | [8.3 节](#83-spi-通道0x11-v13)：多实例 SPI 主机、DMA 收发、分阶段读写与 FPGA 配置引脚 |
| `0x12` | GPIO/PIN | `1.1` | 独立规格：[ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md) |
| `0x13` | ADC | `1.0`（草案） | 独立规格：[ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#adc0x13) |
| `0x14` | DAC | `1.0`（草案） | 独立规格：[ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#dac0x14) |
| `0x15` | PWM | `1.0`（草案） | 独立规格：[ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#pwm0x15) |
| `0x16` | CAN | `1.0`（草案） | 独立规格：[ProbeX-CAN-Protocol.md](ProbeX-CAN-Protocol.md) |

---

<a id="2-usb-传输绑定与通用帧格式"></a>

## 2. 传输绑定（USB & TCP）与通用帧格式

<a id="21-usb-枚举与端点分配"></a>

### 2.1 USB Bulk 传输绑定

设备以 USB 2.1 复合设备（IAD `0xEF/0x02/0x01`，VID `0x34B7`，PID `0x8003`；主机端可保留对旧版过渡 PID `0xE001` 的识别）枚举，通过 BOS 与 MS OS 2.0 描述符实现 Windows WinUSB 免驱。不含目标串口的以太网/双传输构建仅暴露 Interface `0`。

| USB 接口 | 类别与接口字符串 | 端点方向与地址 | 最大包长（HS / FS） | 说明 |
|---|---|---|---|---|
| Interface `0` | Vendor Specific（`0xFF/0x00/0x00`）<br>`ProbeX WinUSB Tunnel` | Bulk OUT `0x02`<br>Bulk IN `0x81` | 512 B / 64 B | 承载全部 ProbeX 应用层帧 |
| Interface `1–2` | CDC ACM 虚拟串口<br>`ProbeX Target UART` | Interrupt IN `0x85`<br>Bulk OUT `0x04`<br>Bulk IN `0x83` | 512 B / 64 B | 独立串口通道，与调试通道端点隔离（无 CDC 构建省略） |

- **消息边界与零拷贝**：应用帧允许跨 USB 包或在单次 Bulk OUT 中合并；但**强烈建议主机按完整单帧边界提交 Bulk OUT**。完整单帧提交时固件直接从 RX 环零拷贝借用缓冲区；拆包跨传输会回退到复制组装路径并递增诊断计数器 `rx_copy_fallbacks`。
- **ZLP 规则**：Bulk OUT 总长度恰为端点最大包长（HS 512 B / FS 64 B）整数倍时，主机须追加 ZLP 结束传输。**`8,188 B` 满帧恰好为 16 个 USB HS 包且末包 508 B，天然免除 ZLP**。Bulk IN 侧的 ZLP 仅作传输终止标记。
- **并发排队深度**：以 `Control 0x05 (GET_LIMITS)` 返回为准（当前硬件在飞 IN 为 `1`，推荐主机并发请求深度为 `2`）。未应答请求须使用互不相同的非零 `tag`。
- **单次 Bulk IN 多帧合包**：
  - *可选的 OScan1 回执合包*：支持在一次 Bulk IN 中解析多个独立帧的主机可在 `HELLO.options` 中设置 `0x01`，仅当探针回显该位时生效。同一次 OUT 内相邻且完整的 OScan1 EXECUTE 请求（通道 `0x05`、操作码 `0x02`、每条 1–256 拍）可共用一次 IN。每条回执都有独立的帧头、标签、长度和状态，按 `8 + body_length` 字节前进，无填充。探针不等待第二条请求，主机仍须兼容低频等情况下的单条回执。流式传输格式不变。
  - *高速 Arm 采样流（`Arm 0x10`）*：在双核全速探针（如 Pico 2 RP2350）上，`Arm 0x10` 编码 4 于 ≥ 250 kS/s 时可将最多 5 个独立成帧的 `STREAM` 数据块合并进同一次 Bulk IN 传输。主机应始终按 `8 + payload_length` 步进解析，不可假定一次 USB 传输仅含单帧。
- **EP0 保护**：USB 栈前端校验标准 `SET_CONFIGURATION` 的方向、配置值、索引与长度；畸形控制请求直接返回 EP0 STALL，不破坏已建立的调试会话。

![USB 包与 ProbeX 应用帧的边界](figures/usb-packets.svg)

### 2.2 TCP 流传输与双传输仲裁绑定

支持网络的探针（以太网 `probex-firmware-eth`、Wi‑Fi `probex-firmware-esp`）与本地流代理（`unix://`）直接在字节流上承载原始 **ProbeX V2.0** 应用帧，**不附加任何外层长度前缀或额外封装**：

- **端口与套接字选项**：
  - 默认 IPv4 TCP 端口为 **`7799`**（主机连接 URI 为 `tcp://<host>:<port>`）。
  - 探针与主机两端**均须关闭 Nagle 算法（`TCP_NODELAY`）**，避免短控制帧或 SWD/DMI 请求被延迟 ACK 阻塞。
  - **流式定界**：单次 `read()`/`recv()` 可能返回半截帧头、半截载荷或粘连的多帧。主机须先读满 8 字节帧头，解析偏移 4 处的小端 `u16` `payload_length`（不超过协商载荷上限），再读满 `payload_length` 字节 Body。
  - **载荷上限协商**：资源受限芯片可在 `HELLO` 与 `GET_LIMITS` 中通告更小的 `probe_payload_max`（例如 ESP32-C6 默认 `4,092 B`，HPM5E00EVK 为 `8,180 B`）。主机须始终以 `min(host_rx_max, probe_payload_max)` 为准。
- **单客户端独占与超时看门狗**：
  - 同一时刻仅允许**一个** TCP 客户端占用调试会话；在会话活动、清理复位或 USB 占用期间，新的 TCP 连接会被直接拒绝（`tcp_abort`）。
  - **握手与停滞看门狗（`5 s`）**：TCP 建连后（以及成功执行 `Control 0x09 RESET_SESSION` 后），客户端须在 **5 秒**内完成 `Control 0x01 HELLO`。若半帧请求 5 秒无后续数据、发送数据 5 秒未被对端 ACK/停滞或网络链路断开，固件会主动断开连接并重置会话状态。
  - **TCP Keepalive**：固件侧启用 Keepalive（空闲 `10 s`、间隔 `3 s`、探测 `3` 次），异常掉线后自动清理会话并释放目标引脚。
- **TCP 特定命令限制与合包行为**：
  - **`Control 0x0A (ENTER_BOOTLOADER)`**：TCP 会话不支持触发重启进入 Bootloader（TCP 传输层会拒绝提交带重启标记的响应）。
  - **ESP32-C6 的 RISC-V 读原语合批发送**：在 `probex-firmware-esp` 中，如果 TCP RX 环已缓冲下一条完整且操作码相同的请求（`0x03 DMI_READ`、`0x07 GET_HART_STATUS`、`0x10 READ_REGISTER` 或 `0x1C READ_REGISTERS_BATCH`），固件可用 `TCP_WRITE_FLAG_MORE` 暂缓发送当前不超过 128 B 的完整应答，并在等待约 `2 ms` 后刷新待发数据。主机仍须按应用帧头解析字节流。
- **双传输所有权仲裁（USB + TCP 共存）**：
  - 同时暴露 USB Bulk 与 TCP 的探针共用同一协议引擎与目标调试引脚，实行严格互斥：
    1. **抢占规则**：仅 USB 枚举**不会**占用探针；先建连的 TCP 客户端或先发出的 USB Bulk OUT 请求获得所有权。
    2. **互斥隔离**：TCP 占用期间，固件丢弃 USB Bulk OUT 完成包，并在 TCP 清理完成后先清空 USB RX 队列再开放 USB；USB 占用期间，新接入的 TCP 连接会被直接拒绝。
    3. **USB 释放条件**：因 USB 无套接字关闭通知，USB 在满足以下任一条件时释放所有权（重置协议引擎并清空残留 USB RX）：(a) 成功发送 `Control 0x09 RESET_SESSION` 应答并排空；(b) USB 总线复位或断开；(c) 在无活动流与复位事务状态下 **30 秒无 USB 流量**。主机识别到双传输 USB 探针（如 `PXETH-` / `ProbeX Ethernet`）时，关闭会话应主动发送 `RESET_SESSION` 立即归还所有权。
    4. **切换后重新握手**：任一侧切换主机或传输后，须重新执行 `HELLO`。
- **安全提示**：TCP `7799` 端口传输的是**未加密、未认证**的 ProbeX 原始帧，仅限隔离实验网使用，严禁暴露在不可信网络或做公网映射。

<a id="22-通用应用层帧格式"></a>
<a id="52-应用层帧格式与状态码"></a>

### 2.3 通用应用层帧格式

每条应用帧由 **8 字节固定帧头** + **0–8,180 字节载荷（Body）**组成，总长不超过 **8,188 字节**。除明确标注线序的字段（如 SPI 地址字节）外，所有多字节整数均为**小端序（Little-Endian）**。

| 帧偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 1 | `tunnel_id` | 目标逻辑通道号，见 [1.2 节](#12-逻辑通道tunnel索引) |
| `1` | 1 | `flags` | `bits[1:0]` 帧类：`0`=REQ、`1`=RESP、`2`=EVENT、`3`=STREAM；`bit[2] (0x04)`=ERROR；`bit[3] (0x08)`=MORE；`bits[7:4]` **必须为 0**（非零保留位会被拒绝） |
| `2` | 2 | `tag` | 请求关联标签（`1–65535`，禁止为 `0`）。RESP 与 STREAM 回显对应请求的 `tunnel_id`、`opcode` 和 `tag` |
| `4` | 2 | `payload_length` | 8 B 帧头之后的 Body 字节数（`0–8,180`） |
| `6` | 1 | `opcode` | 通道内操作码 |
| `7` | 1 | `aux` | **REQ**：SPI（`0x11`）与 GPIO（`0x12`）通道填逻辑实例号 `instance`，其余通道必须填 `0`。<br>**主机 STREAM / EVENT**：填 `0`。<br>**RESP / 设备 STREAM**：填状态码 `probex_status_t`（成功为 `0x00`） |

#### 常用 `flags` 组合

| `flags` | 符号组合 | 方向与用途 |
|---:|---|---|
| `0x00` | `REQ` | 主机发起的普通请求，以及流式写（`0x17`）的启动帧 |
| `0x01` | `RESP` | 设备返回的成功应答 |
| `0x05` | `RESP \| ERROR` | 设备返回的失败应答（`aux` 携带非零状态码） |
| `0x0B` | `STREAM \| MORE` | 设备流式读/周期采样的中间数据分片 |
| `0x03` | `STREAM` | 设备流的正常结束分片；或主机发送的流式写（`0x17`）后续分片 |
| `0x07` | `STREAM \| ERROR` | 设备流的异常终止帧（`aux` 携带错误状态码） |

#### 载荷数据对齐约定

为便于 MCU 侧直接按 32 位/64 位零拷贝搬运，几类高频内存写命令在元数据后保留对齐填充：

| 命令 | 帧体（Body）元数据 | 写数据起始（整帧偏移） |
|---|---|---:|
| RISC-V 普通/显式路径写（`0x13`/`0x1F`/`0x28`/`0x2F`） | 11 B 元数据 + 1 B 零填充（`body[11]=0`） | `+20` |
| Arm MEM-AP 块写（`Arm 0x04`） | 12 B 自然对齐请求头 | `+20` |
| RISC-V 流式写（`0x17`） | 分片元数据末尾 1 B 零填充 | `+40` |

<a id="23-协议状态码与错误响应规则"></a>

### 2.4 协议状态码与错误响应规则

#### 状态码定义（`probex_status_t`）

| 值 | 枚举名 | 含义说明 |
|---:|---|---|
| `0x00` | `OK` | 执行成功 |
| `0x01` | `UNSUPPORTED_OPCODE` | 通道不支持该操作码，或当前传输模式不支持此操作 |
| `0x02` | `INVALID_ARGUMENT` | 参数无效（时钟档位不支持、地址未对齐、范围越界、保留位非零等） |
| `0x03` | `INVALID_STATE` | 会话或目标状态不允许（如未完成 `HELLO`、核心未停核、RTT 描述符被篡改） |
| `0x04` | `BUSY` | 调试器或目标忙（活动流/采样/复位事务占线，或 SWD 返回 `WAIT`） |
| `0x05` | `TIMEOUT` | 目标事务、线端等待或采样节拍超时 |
| `0x06` | `CANCELLED` | 操作被取消（主机取消、会话/总线复位或前置项失败导致后续项取消） |
| `0x07` | `RESOURCE_CONFLICT` | 引脚或共享外设资源冲突 |
| `0x08` | `IO_FAULT` | 底层线端 I/O 错误（校验失败、SWD `FAULT`、目标无应答） |
| `0x09` | `LENGTH_MISMATCH` | 请求 Body 长度与命令定义不符，或帧头 `payload_length > 8,180` |
| `0x0A` | `NOT_CONFIGURED` | 调试传输尚未配置或未有效附接 |
| `0x0B` | `SAFETY_INTERLOCK` | 安全互锁拒绝（如 VTref 掉压或电平未匹配） |
| `0x0C` | `OVERFLOW` | 响应超过协商上限或设备发送缓冲耗尽 |
| `0x0D` | `UNAVAILABLE` | 通道、板级硬件功能或目标资源（如 FPU）不可用 |
| `0x0E` | `VERSION_MISMATCH` | 协议主版本不兼容 |
| `0x0F` | `INTERNAL_FAULT` | 固件内部故障 |

#### 错误响应 Body 与会话级错帧处理

多数错误响应的 Body 为空，但以下几类场景会携带结构化诊断信息，主机解析器须正确处理：

1. **会话级畸形帧反馈（`SESSION_FAULT`）**：当主机发出 `payload_length > 8,180` 等破坏帧边界的非法数据导致解析器故障时，固件会在重置会话前主动回发一帧会话级错误反馈：
   - 帧头：`tunnel_id = 0x00`, `flags = 0x05 (RESP | ERROR)`, `tag = 0x0000`, `payload_length = 0`, `opcode = 0x00`, `aux = 0x09 (LENGTH_MISMATCH)`。
   - 随后固件清空 RX 缓冲并重置会话状态（主机必须重新执行 `HELLO`）。主机收到 `tag = 0, opcode = 0x00` 时应立即判定会话已重置，而非继续等待原请求超时。
2. **引脚资源冲突（`0x07 RESOURCE_CONFLICT`）**：当调试通道（`0x01`–`0x05`）因 SPI 实例 `0` 占用共享引脚被拒时，响应 Body 携带 2 字节冲突信息 `[owner_tunnel_id:u8, owner_instance:u8]`（例如 `11 00` 表示被 SPI 实例 `0` 占用）。
3. **带部分结果或状态的错误响应**：
   - `Control 0x21 (CONFIGURE)` 因时钟或底层配置失败时，仍返回 12 B 当前传输状态；
   - `Arm 0x01/0x02` 失败时可携带 1 B 或 4 B ACK 信息；`Arm 0x09/0x0B` 批处理在执行阶段出错时保留已完成项结果；
   - `RISC-V 0x03/0x04`（DMI 读写）线端失败时可附 1 B 原始 DMI 响应码；`0x1C/0x1D/0x39` 批量命令、Exact 内存读写与 `0x30 FENCE.I` 均在 Body 中保留逐项/阶段进度。

> [!WARNING]
> **写操作超时与中断恢复原则**：任何内存写、寄存器写或 RTT 下行在返回 `TIMEOUT (0x05)` 或遭遇传输中断时，目标可能已经接收并生效了部分数据。主机在重试前必须先回读确认目标状态，切勿对非幂等地址盲目重放。

---

## 3. 会话生命周期与资源仲裁

### 3.1 会话阶段与握手前豁免命令

```mermaid
stateDiagram-v2
    [*] --> Uninitialized : 上电 / USB 复位 / RESET_SESSION / SESSION_FAULT
    Uninitialized --> Ready : Control 0x01 HELLO (OK)
    Ready --> TransportActive : Control 0x21 CONFIGURE / Arm 0x01,0x06,0x0C
    TransportActive --> Streaming : RISC-V 0x15,0x17,0x2D / Arm 0x0F
    Streaming --> TransportActive : 流正常结束 / CANCEL / ABORT
    TransportActive --> Ready : Control 0x23 RELEASE
    Ready --> Uninitialized : Control 0x09 RESET_SESSION / USB 断开
```

在 `Uninitialized` 状态（尚未完成 `HELLO` 握手）下，**仅有三条 Control 命令被放行**，其余所有请求均返回 `0x03 INVALID_STATE`：

- `Control 0x01 (HELLO)`：建立或重建会话，返回新递增的 `nonce`；
- `Control 0x07 (GET_SESSION_NONCE)`：查询当前会话 `nonce`（未握手时为 `0`），用于主机判断设备是否经历过意外复位；
- `Control 0x09 (RESET_SESSION)`：显式清空会话状态。

### 3.2 调试传输启用、互斥与释放路径

同一时刻仅允许激活一种物理调试传输，不同传输的启用入口略有差异：

| `kind` | 传输类型 | 启用 / 附接入口 | 释放入口 | 备注 |
|---:|---|---|---|---|
| `0x01` | RISC-V JTAG | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | 启用后可访问 `0x01`（RISC-V）与 `0x02`（Raw JTAG） |
| `0x02` | RISC-V cJTAG | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | 启用后可访问 `0x01`（RISC-V）与 `0x05`（Raw cJTAG） |
| `0x03` | Arm SWD | 无需 `0x21`；直接发 `Arm 0x01` / `0x02` / `0x0B` 等并携带 `clock_hz` | `Control 0x23 (RELEASE)` | 跨槽读请求间自动复用 MEM-AP 批状态 |
| `0x04` | Arm JTAG | `Arm 0x06` 或 `Arm 0x0C`（附接 JTAG 链） | `Control 0x23 (RELEASE)` | 后续带 `clock_hz` 的 Arm 请求必须与附接频率一致；活动期间拒绝 RISC-V 通道（`RESOURCE_CONFLICT`） |
| `0x05` | WCH SDI | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | 启用后可访问 `0x01`（RISC-V）与 `0x04`（WCH Direct） |
| `0x06` | WCH RVSWD | `Control 0x21 (CONFIGURE)`，`mode=0`（短帧） | `Control 0x23 (RELEASE)` | 启用后访问 `0x01`（RISC-V）；不支持 `0x04` |

### 3.3 并发流、外设与状态重置矩阵

#### 活动状态下的请求准入规则

| 当前活动状态 | 允许的请求 | 其他请求返回值 |
|---|---|---|
| **Arm 严格周期采样（`Arm 0x0F`）运行中** | `Control 0x09 (RESET_SESSION)`、符合条件的 RTT 上行读和连续采样的停止请求（见 §7.5） | `0x04 BUSY` |
| **RISC-V 定时采样（`0x2D`）运行中** | 除 `0x21 (CONFIGURE)` 之外的 `Control` 通道命令、`RISC-V 0x16 (CANCEL)` | `0x04 BUSY` |
| **RISC-V 原子复位事务（`0x2C`）进行中** | 仅 `RISC-V 0x2C`；处于 Recovery 阶段时还允许 `HELLO` / `RESET_SESSION` / `ENTER_BOOTLOADER` 接管 | `0x04 BUSY` |
| **GPIO 定时动作运行中** | `GPIO` 通道与 `Control` 通道命令 | `0x04 BUSY` |
| **存在任意 GPIO 租约** | 常规调试命令正常；但禁止启动 `Arm 0x0F` 与 `RISC-V 0x22/0x23/0x2D` 周期采样 | `0x04 BUSY` |
| **SPI 实例 `0` 已打开** | `Control` / `SPI` / `GPIO` 正常；调试通道（`0x01`–`0x05`）被拒 | `0x07 RESOURCE_CONFLICT`（Body: `11 00`） |
| **USB 传输超时（TX 帧被主机放弃未读）** | 流式读/采样仅终止该流并保留会话；普通请求触发整个会话重置 | — |

#### 各类重置操作清理范围

| 触发事件 | 调试引脚释放 | 活动流/采样取消 | SPI 实例关闭 | GPIO 租约释放 | Arm 原生句柄/SWJ | 会话需重新 `HELLO` |
|---|:---:|:---:|:---:|:---:|:---:|:---:|
| `Control 0x23 (RELEASE)` | 是 | 仅 RISC-V 定时采样 | 否 | 否 | 仅 Arm JTAG | 否 |
| `Control 0x01 (HELLO)` | 是 | 是 | 是 | 是 | 是 | 自身即握手 |
| `Control 0x09 (RESET_SESSION)` | 是 | 是 | 是 | 是 | 是 | **是** |
| `Control 0x27` 切电压返回 `reconnect=1` | 是 | 是 | 是 | 是 | 是 | **是**（并复位 CDC 桥） |
| USB 复位 / 断开 / `SESSION_FAULT` | 是 | 是 | 是 | 是 | 是 | **是** |

---

## 4. Control 通道（`0x00` v2.0）

<a id="53-会话握手与能力发现"></a>

### 4.1 命令总表

建立会话后，建议按序执行 `HELLO` → `GET_FIRMWARE_INFO` → `ENUM_TUNNELS` → `GET_LIMITS` → `ENUM_DEBUG_TRANSPORTS`（以及可选的 `GET_NATIVE_DEBUG_CAPS` / `ELECTRICAL`）完成能力发现。

| Opcode | 命令名 | 请求 Body | 成功应答 Body |
|---:|---|---|---|
| `0x01` | `HELLO` | `min_major:u8, max_major:u8, options:u8, host_rx_max:u16` | `major:u8, minor:u8, options:u8, probe_payload_max:u16, nonce:u32, timebase_hz:u32`（13 B） |
| `0x02` | `ENUM_TUNNELS` | 空 | `count:u8, [tunnel_id:u8, major:u8, minor:u8][count]` |
| `0x05` | `GET_LIMITS` | 空 | `req_max:u16, resp_max:u16, max_in_flight:u8, recommended_queue_depth:u8`（6 B） |
| `0x06` | `GET_STATS` | 空 | `rx_frames:u32, tx_frames:u32, session_faults:u32`（12 B） |
| `0x07` | `GET_SESSION_NONCE` | 空 | `nonce:u32`（4 B，可在 `HELLO` 前调用） |
| `0x08` | `GET_USB_DIAGNOSTICS` | 空 | 11 个 `u32` 计数器（44 B，见 4.2 节） |
| `0x09` | `RESET_SESSION` | 空 | 空（应答发完后重置会话，可在 `HELLO` 前调用） |
| `0x0A` | `ENTER_BOOTLOADER` | 可选 `destination:u8`（空或 `1`=ROM USB HID ISP，`2`=板载 UF2 Bootloader） | 空（释放引脚，应答发完后复位；UF2 模式下若 RISC-V 流活动返回 `BUSY`；TCP 会话不支持） |
| `0x0B` | `GET_FIRMWARE_INFO` | 空 | `format:u8(1), profile:u8, ver_len:u8, sha_len:u8, utc_len:u8` + ASCII 字符串 + 可选 `hw_major:u8, hw_minor:u8, hw_patch:u8` |
| `0x0C` | `GET_CDC_STATS` | 空 | 11 个 `u32` 计数器（44 B，见 4.2 节） |
| `0x0D` | `FAULT_RECORD` | `action:u8`（`0`=仅读，`1`=读后清除） | `present:u8`；当 `present=1` 时后接 `cause:u32, pc:u32, trap_value:u32`（13 B） |
| `0x20` | `ENUM_DEBUG_TRANSPORTS` | 空 | `count:u8(6), reserved:u8[3], records[6]`（每项 24 B，共 148 B） |
| `0x21` | `CONFIGURE` | `kind:u8, mode:u8(0), reserved:u16(0), clock_hz:u32`（8 B） | `active_kind:u8, mode:u8, reserved:u16(0), generation:u32, clock_hz:u32`（12 B） |
| `0x22` | `STATUS` | 空 | `configured:u8, kind:u8, flags:u8, reserved:u8(0), generation:u32, clock_hz:u32`（12 B） |
| `0x23` | `RELEASE` | 空 | 空 |
| `0x27` | `ELECTRICAL` | 子命令 `0x00` 查能力 / `0x01` 读状态 / `0x02 <preset:u8>` 设档位 | 见 [4.4 节](#44-电气控制状态灯与原生调试能力) |
| `0x28` | `STATUS_LED_BRIGHTNESS` | 空为读取，`<percent:u8>`（`0–100`）为设置 | `percent:u8`（1 B）；不支持的板型返回 `UNAVAILABLE` |
| `0x29` | `GET_STATUS_LED_STATE` | 空 | `state:u8`（`0`=熄灯，`1`=等待/琥珀，`2`=就绪/绿，`3`=错误/红） · [Lite 灯效](../README.zh-CN.md#akalink-lite) |
| `0x2A` | `GET_NATIVE_DEBUG_CAPS` | 空 | `version:u8(1), cortex_m_links:u8, rv32_links:u8, reserved:u8(0), cortex_m_actions:u32, rv32_actions:u32`（12 B） |

> 注：调试追踪构建可能启用内部诊断 opcode `0x1E`，不属于标准协议接口。

### 4.2 握手、限流与诊断字段

- **`HELLO (0x01)`**：
  - 请求 `min_major = max_major = 2`，`options = 0x00`，`host_rx_max ≥ 256`。有效响应上限为 `min(host_rx_max, probe_payload_max)`。
  - 标准请求完整帧示例（`tag=1`，主机上限 `8,180 B`）：`00 00 01 00 05 00 01 00 02 02 00 F4 1F`。
  - 响应中 `timebase_hz` 为固件单调时钟频率（如 `HPM_MCHTMR`），`nonce` 每次握手递增。
- **`GET_LIMITS (0x05)`**：依次为 `req_max`（`8180`）、`resp_max`（`8180`）、`max_in_flight`（`1`）、`recommended_queue_depth`（`2`；`0` 表示未声明）。
- **`GET_USB_DIAGNOSTICS (0x08)`**（44 B，11 × `u32`）：按序为 `vendor_out_retries`、`cdc_out_retries`、`vendor_zlp_retries`、`cdc_zlp_retries`、`vendor_tx_watchdogs`、`cdc_tx_watchdogs`、`uptime_ms`、`usb_resets`、`usb_disconnects`、`reset_flags`、`rx_copy_fallbacks`。
- **`GET_CDC_STATS (0x0C)`**（44 B，11 × `u32`）：按序为 `usb_to_uart_bytes`、`uart_to_usb_bytes`、`uart_rx_dropped_bytes`、`usb_out_backpressure_events`、`uart_rx_overrun_errors`、`uart_rx_framing_errors`、`uart_rx_parity_errors`、`uart_rx_break_events`、`dma_rx_errors`、`dma_tx_errors`、`line_coding_errors`。
- **`GET_FIRMWARE_INFO (0x0B)`**：`format = 1`；`profile` 编号对应板型见 [附录 C](#附录-c参考板型能力对照矩阵)。若板型提供硬件版本（非零），在三个 ASCII 字符串后追加 3 字节 `major, minor, patch`；否则省略。
- **USB 序列号规则**：优先取芯片 OTP/UID（HPM 芯片全零或全一时回退至 OTP die trace），均空白时省略 `iSerialNumber`。标准格式为 `PX<Type>-<ID>`，其中 `<Type>` 标识产品系列（`OB`、`LITE`、`P2`、`ETH`），`<ID>` 为 8 位大写 CRC-32/ISO-HDLC（按标识字大端字节序计算）。ESP32-C6 Wi-Fi 探针的标识为 `PXESP-` 加 STA MAC 最后 3 个字节的 6 位大写十六进制字符串。

### 4.3 调试传输枚举与能力位

`0x20 ENUM_DEBUG_TRANSPORTS` 完整请求帧：`00 00 02 00 00 00 20 00`。响应含 4 B 头（`count:u8, reserved:u8[3]`）与 `count` 条 24 B 记录：

| 记录偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 1 | `kind` | `1`=RISC-V JTAG、`2`=RISC-V cJTAG、`3`=Arm SWD、`4`=Arm JTAG、`5`=WCH SDI、`6`=WCH RVSWD |
| `1` | 1 | `available` | `1` 表示当前固件支持，为 `0` 时后续字段全零 |
| `2` | 1 | `flags` | 接口特性位（见下表） |
| `3` | 1 | `reserved` | 固定 `0` |
| `4` | 4 | `max_hz` | 标称最高频率（Hz） |
| `8` | 16 | `freq_bitmap` | 4 × `u32` 共 128 位频率位图：`bit 0` 表示支持亚 MHz、`bits 1–100` 对应 1–100 MHz、`bits 101–112` 按[附录 A](#附录-a时钟频率档位与实际分频说明)顺序对应 12 个亚 MHz 档位 |

#### 接口特性位（`flags:u8`）

| 传输类型 | 位定义 |
|---|---|
| **Arm SWD / Arm JTAG** | `bit 0`: DP/AP 访问（`0x01/0x02`）· `bit 1`: MEM-AP 块读写（`0x03/0x04`）· `bit 3`: 板级 `nRESET`（`0x05`）· `bit 4`: 周期内存读（`0x07`）· `bit 5`: SEGGER RTT（`0x08`）· `bit 7`: 核心寄存器批量（`0x09`）<br>（无 `nRESET` 板型报 `0xB3`，带 `nRESET` 板型报 `0xBB`） |
| **WCH SDI** | `bit 0`（`0x01`）：支持 `WCH Direct 0x01/0x02` 接口寄存器访问 |
| **WCH RVSWD** | `bit 0`（`0x01`）：支持短帧模式（请求长帧 `mode=1` 返回 `0x02`） |

#### `Control 0x22 (STATUS)` 中的 `flags`（偏移 2）

仅当当前活动传输为 **WCH SDI** 时有效，其余接口为 `0`：`bit 0`=旁路短读（Bypass Read）、`bit 1`=旁路短写（Bypass Write）、`bit 2`=`DATA0` 批传输。

### 4.4 电气控制、状态灯与原生调试能力

#### 电气控制（`0x27 ELECTRICAL`）

| 子命令 | 请求 Body | 成功响应 Body | 说明 |
|---|---|---|---|
| `0x00` 查能力 | `00` | `version:u8(2), flags:u8, default_preset:u8, reserved:u8(0), preset_mask:u16, min_vref_mv:u16, max_vref_mv:u16`（10 B） | `flags` bits 0–3 依次为：VREF 测量、掉压检测、读状态、设置档位。`preset_mask` bit `n` 表示支持档位 `n` |
| `0x01` 读状态 | `01` | `preset:u8, flags:u8, vref_mv:u16, io_mv:u16`（6 B） | `flags` bits 0–2 依次为：VREF 有效、电压匹配、端口已启用；不支持的板型返回 `UNAVAILABLE` |
| `0x02` 设档位 | `02 <preset:u8>` | `preset:u8, flags:u8`（2 B） | `flags` bit 0=1 表示应答后重置会话，主机须重新 `HELLO`。电压是否稳定以 `0x01` 读状态为准；活动 RISC-V 流时切档返回 `BUSY` |

- **电压档位编码（`preset`）**：`0`=3.3 V、`1`=1.8 V、`2`=5.0 V、`3`=1.2 V、`4`=2.5 V、`5`=自动跟随 VREF。

**akaLink Lite**（板型 6）的 J103.1 直接给 SN74LVC1T45 的 B 侧供电，目标侧随 VTref（1.7–5.0 V）变化。自动档只读，`default_preset=5`、`preset_mask=0x0020`，`flags` 的 bit 3 为 0。主机应按能力描述符判断能否切档。

#### 原生调试能力（`0x2A GET_NATIVE_DEBUG_CAPS`）

无需附接目标即可调用。`cortex_m_links` 与 `rv32_links` 的第 `kind - 1` 位对应 4.3 节传输编号（如 `bit 2`=Arm SWD、`bit 3`=Arm JTAG、`bit 0`=RISC-V JTAG、`bit 1`=RISC-V cJTAG、`bit 4`=WCH SDI、`bit 5`=WCH RVSWD）。

- **`cortex_m_actions`**：`bits 1–11` 对应 `Arm 0x0E` 的 `action 1–11`（停机快照、停核、带 stop ID 校验恢复/单步、等待停机、FPB/DWT 查询、安装/清除点位、查最近回执、单步带快照与 APv2 核调试）。 位 12 表示支持 7.4 节的 APv2 扩展。
- **`rv32_actions`**：`bits 0–6` 对应 `RISC-V 0x3A` 的 `action 0–6`；`bits 7–11` 依次对应基础 RISC-V 命令 `0x07`（核心状态）、`0x08`（停核）、`0x09`（恢复）、`0x0A`（单步）、`0x0C`（等待停核）。 位 12–15 依次表示 STOP_SNAPSHOT (0x3C)、WAIT_STOP_SNAPSHOT (0x3E)、DM_READV (0x3B)、DM_WALK (0x3D)。仅列出可用的 JTAG、cJTAG 和支持直接 DM 的链路。旧固件可能省略这些位，使用融合命令前应检查已连接接口的能力。

---

## 5. 典型附接与读写完整报文示例

- **图例约定**：`C`=Control（`0x00`），`R`=RISC-V Debug（`0x01`），`A`=Arm CoreSight（`0x03`），`W`=WCH Direct（`0x04`）；蓝线为 USB 主机交互，绿线为目标线端事务；操作码省略 `0x`。
- **公共前置步骤**：每次会话先执行 `HELLO` 与 `ENUM_DEBUG_TRANSPORTS`（下图所示），再进入各接口流程。
- **报文约定**：下表均展示**含 8 字节帧头的完整应用帧**，每组独立成会话；地址与数据为示意值，末尾附典型错误分支（`flags=0x05`）。

![公共 USB 握手与传输发现](figures/usb-common.svg)

### 5.1 RISC-V JTAG / cJTAG

![RISC‑V JTAG 和 cJTAG 的 USB 附接及内存读写时序](figures/usb-riscv-jtag.svg)

通过 `Control 0x21` 选中 `kind=01`（JTAG）或 `kind=02`（cJTAG），再依次调用 `RISC-V 0x01` 与 `RISC-V 0x05` 完成 DTM 与 DM 初始化。当 `0x21` 因频率无效失败时，应答仍附带 12 B 当前配置（无活动接口时全零）。示例为 30 MHz、32 位访问、地址 `0x00200010`。

| 操作 | OUT 完整请求帧 | IN 完整响应帧 |
|---|---|---|
| 配置 JTAG，30 MHz | `00 00 02 00 08 00 21 00 01 00 00 00 80 C3 C9 01` | `00 01 02 00 0C 00 21 00 01 00 00 00 01 00 00 00 80 C3 C9 01` |
| 读取 JTAG DTM 信息 | `01 00 03 00 00 00 01 00` | `01 01 03 00 29 00 01 00 01 1F 01 01 00 00 00 FF 9F 0F F8 3D 56 00 10 71 70 00 00 01 07 07 00 00 20 FF 9F 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| 配置 cJTAG，30 MHz | `00 00 04 00 08 00 21 00 02 00 00 00 80 C3 C9 01` | `00 01 04 00 0C 00 21 00 02 00 00 00 01 00 00 00 80 C3 C9 01` |
| 读取 cJTAG DTM 信息 | `01 00 05 00 00 00 01 00` | `01 01 05 00 29 00 01 00 01 1F 02 01 00 00 00 FF 9F 0F F8 3D 56 00 10 71 70 00 00 01 07 07 00 00 20 FF 9F 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| 查询并初始化 DM | `01 00 06 00 00 00 05 00` | `01 01 06 00 1C 00 05 00 02 01 00 00 00 00 82 03 00 00 02 00 00 08 07 04 00 20 0B 00 00 00 02 08 20 07 00 00` |
| 读取 1 个 32 位字 | `01 00 07 00 0B 00 12 00 04 01 00 10 00 20 00 00 00 00 00` | `01 01 07 00 04 00 12 00 78 56 34 12` |
| 写入 1 个 32 位字 | `01 00 08 00 10 00 13 00 04 01 00 10 00 20 00 00 00 00 00 00 EF CD AB 89` | `01 01 08 00 00 00 13 00` |
| *错误*：`width=3` 无效 | `01 00 09 00 0B 00 12 00 03 01 00 10 00 20 00 00 00 00 00` | `01 05 09 00 00 00 12 02` |
| *错误*：JTAG 请求 24 MHz | `00 00 0A 00 08 00 21 00 01 00 00 00 00 36 6E 01` | `00 05 0A 00 0C 00 21 02 00 00 00 00 00 00 00 00 00 00 00 00` |
| 释放接口 | `00 00 0B 00 00 00 23 00` | `00 01 0B 00 00 00 23 00` |

### 5.2 Arm SWD

![Arm SWD 的 USB 附接及内存读写时序](figures/usb-arm-swd.svg)

| 操作 | OUT 完整请求帧 | IN 完整响应帧 |
|---|---|---|
| 选中 SWD 并读 `DPIDR`（30 MHz） | `03 00 02 00 04 00 01 00 80 C3 C9 01` | `03 01 02 00 08 00 01 00 01 00 00 00 77 24 A0 6B` |
| `ABORT` 清除 DP 错误 | `03 00 03 00 0C 00 02 00 80 C3 C9 01 00 00 00 00 1E 00 00 00` | `03 01 03 00 04 00 02 00 01 00 00 00` |
| `SELECT` 选择 DP bank 0 | `03 00 04 00 0C 00 02 00 80 C3 C9 01 08 00 00 00 00 00 00 00` | `03 01 04 00 04 00 02 00 01 00 00 00` |
| `CTRL/STAT` 请求调试与系统电源 | `03 00 05 00 0C 00 02 00 80 C3 C9 01 04 00 00 00 00 00 00 50` | `03 01 05 00 04 00 02 00 01 00 00 00` |
| 读取 `CTRL/STAT`（电源已确认） | `03 00 06 00 08 00 02 00 80 C3 C9 01 06 00 00 00` | `03 01 06 00 08 00 02 00 01 00 00 00 00 00 00 F0` |
| 读取 1 个 32 位字 | `03 00 07 00 0C 00 03 00 80 C3 C9 01 04 00 0F 08 01 00 00 00` | `03 01 07 00 04 00 03 00 78 56 34 12` |
| 写入 1 个 32 位字 | `03 00 08 00 10 00 04 00 80 C3 C9 01 04 00 0F 08 01 00 00 00 EF CD AB 89` | `03 01 08 00 00 00 04 00` |
| *错误*：读 `CTRL/STAT` 返回 `WAIT` | `03 00 09 00 08 00 02 00 80 C3 C9 01 06 00 00 00` | `03 05 09 00 04 00 02 04 02 00 00 00` |
| *错误*：SWD 探测返回 `FAULT` | `03 00 0A 00 04 00 01 00 80 C3 C9 01` | `03 05 0A 00 01 00 01 08 04` |
| *错误*：地址未按 4 字节对齐 | `03 00 0B 00 0C 00 03 00 80 C3 C9 01 05 00 0F 08 01 00 00 00` | `03 05 0B 00 00 00 03 02` |

### 5.3 Arm JTAG

![Arm JTAG 的 USB 附接及内存读写时序](figures/usb-arm-jtag.svg)

| 操作 | OUT 完整请求帧 | IN 完整响应帧 |
|---|---|---|
| 附接 Arm JTAG（30 MHz，`bypass_ir=18`） | `03 00 02 00 08 00 06 00 80 C3 C9 01 12 00 00 00` | `03 01 02 00 04 00 06 00 77 04 A0 6B` |
| 读取 1 个 32 位字 | `03 00 03 00 0C 00 03 00 80 C3 C9 01 04 00 0F 08 01 00 00 00` | `03 01 03 00 04 00 03 00 78 56 34 12` |
| 写入 1 个 32 位字 | `03 00 04 00 10 00 04 00 80 C3 C9 01 04 00 0F 08 01 00 00 00 EF CD AB 89` | `03 01 04 00 00 00 04 00` |
| *错误*：频率与会话不一致 | `03 00 05 00 0C 00 03 00 40 78 7D 01 04 00 0F 08 01 00 00 00` | `03 05 05 00 00 00 03 02` |
| *错误*：`bypass_ir_bits` 越界 | `03 00 06 00 08 00 06 00 80 C3 C9 01 1D 00 00 00` | `03 05 06 00 00 00 06 02` |
| *错误*：扫描或电源确认失败 | `03 00 07 00 08 00 06 00 80 C3 C9 01 12 00 00 00` | `03 05 07 00 00 00 06 08` |
| 释放接口 | `00 00 08 00 00 00 23 00` | `00 01 08 00 00 00 23 00` |

### 5.4 WCH RVSWD

![WCH RVSWD 的 USB 附接及内存读写时序](figures/usb-rvswd.svg)

| 操作 | OUT 完整请求帧 | IN 完整响应帧 |
|---|---|---|
| 配置 RVSWD 短帧（FGPIO 24 MHz） | `00 00 02 00 08 00 21 00 06 00 00 00 00 36 6E 01` | `00 01 02 00 0C 00 21 00 06 00 00 00 01 00 00 00 00 36 6E 01` |
| 查询 Debug Module | `01 00 03 00 00 00 05 00` | `01 01 03 00 1C 00 05 00 02 00 00 00 00 00 82 03 00 00 02 00 00 08 00 00 00 00 03 00 00 00 02 08 00 00 00 00` |
| 读取 1 个 32 位字 | `01 00 04 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 01 04 00 04 00 12 00 78 56 34 12` |
| 写入 1 个 32 位字 | `01 00 05 00 10 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB 89` | `01 01 05 00 00 00 13 00` |
| *错误*：读内存返回 I/O 错误 | `01 00 06 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 05 06 00 00 00 12 08` |
| 释放接口 | `00 00 07 00 00 00 23 00` | `00 01 07 00 00 00 23 00` |
| *错误*：请求长帧（不支持） | `00 00 08 00 08 00 21 00 06 01 00 00 00 36 6E 01` | `00 05 08 00 00 00 21 02` |

### 5.5 WCH SDI

![WCH SDI 的 USB 附接及内存读写时序](figures/usb-session.svg)

| 操作 | OUT 完整请求帧 | IN 完整响应帧 |
|---|---|---|
| 附接 SDI（8 MHz 时序参考） | `00 00 02 00 08 00 21 00 05 00 00 00 00 12 7A 00` | `00 01 02 00 0C 00 21 00 05 00 00 00 01 00 00 00 00 12 7A 00` |
| 读取 `CPBR`（`0x7C`） | `04 00 03 00 01 00 01 00 7C` | `04 01 03 00 04 00 01 00 03 84 53 11` |
| 读取 1 个 32 位字 | `01 00 04 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 01 04 00 04 00 12 00 78 56 34 12` |
| 写入 1 个 32 位字 | `01 00 05 00 10 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB 89` | `01 01 05 00 00 00 13 00` |
| *错误*：11 MHz 档位无效 | `00 00 06 00 08 00 21 00 05 00 00 00 C0 D8 A7 00` | `00 05 06 00 0C 00 21 02 00 00 00 00 00 00 00 00 00 00 00 00` |
| *错误*：寄存器地址 `0x7F` 无效 | `04 00 07 00 01 00 01 00 7F` | `04 05 07 00 00 00 01 02` |
| *错误*：读内存返回 I/O 错误 | `01 00 08 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 05 08 00 00 00 12 08` |
| *错误*：写数据少 1 B | `01 00 09 00 0F 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB` | `01 05 09 00 00 00 13 09` |
| 释放接口 | `00 00 0A 00 00 00 23 00` | `00 01 0A 00 00 00 23 00` |

---

## 6. RISC-V Debug 通道（`0x01` v1.31）

JTAG / cJTAG 经标准 DTM 路径执行；WCH SDI / RVSWD 在确认目标能力后自动启用 WCH 专用批处理加速。外层帧头 `status` 与 `ERROR` 反映执行结果；Exact SBA 与 `FENCE.I` 外层状态取首个执行错误（若主执行成功则取清理状态）；批量命令在帧头报告请求顺序中的首个失败，Body 保留全部逐项结果。

### 6.1 命令总表

| Opcode | 命令名 | 请求 Body | 成功响应 Body / 说明 |
|---:|---|---|---|
| `0x01` | `GET_INTERFACE_INFO` | 空 | 41 B，含通道版本、DTM 信息与 128 位能力掩码（见 6.2 节） |
| `0x02` | `DMI_RESET` | 空 | `dtmcs:u32`（清除粘滞 DMI 错误） |
| `0x03` / `0x04` | `DMI_READ` / `DMI_WRITE` | `addr:u32[, data:u32]`（WCH 范围 `0x00–0x7F`） | 读返回 `data:u32`，写返回空；线端失败时可附 1 B DMI 响应码 |
| `0x05` | `GET_DM_INFO` | 空 | 28 B，初始化并返回 Debug Module 能力（见 6.3 节） |
| `0x06` | `SELECT_HART` | `hart_index:u32` | `hart_status`（9 B：`hart_index:u32, dmstatus:u32, flags:u8`） |
| `0x07` / `0x08` / `0x09` | `GET_HART_STATUS` / `HALT` / `RESUME` | 空 | `hart_status`（9 B） |
| `0x0A` / `0x0B` | `STEP` / `RESET_HART` | `flags:u8`（仅 bit 0 有效；`0x0A` bit 0=单步遮蔽中断，`0x0B` bit 0=复位后停核） | `hart_status`（9 B） |
| `0x0C` | `WAIT_HART_STOP` | `width:u8(4\|8), poll_limit:u16(1–64), trigger_count:u16` | `22 + 2*width` B，含 `dpc`、触发器归因与状态标志（见 6.3 节） |
| `0x10` / `0x11` | `READ_REGISTER` / `WRITE_REGISTER` | `width:u8(4\|8), regno:u16[, data:bytes[width]]` | 读返回 `bytes[width]`，写返回空 |
| `0x12` / `0x13` | `READ_MEMORY` / `WRITE_MEMORY` | `width:u8, count:u16, addr:u64[, zero:u8(0), data]` | 自动选路块读写（上限 `8,168 B`）；`width` bit 7 (`0x80`) 启用 Exact 模式（见 6.4 节） |
| `0x15` / `0x16` / `0x17` | `READ_MEMORY_STREAM` / `CANCEL` / `WRITE_MEMORY_STREAM` | 流式大容量连续读写与取消 | `0x15` 返回 `STREAM` 分片；`0x17` 启动用 REQ、分片用同 `tag` 的 `STREAM`（写数据从整帧偏移 `+40` 开始），结束 RESP 返回 `committed_bytes:u64` |
| `0x18`–`0x1B` | `ENUM` / `GET` / `CONFIGURE` / `CLEAR_TRIGGER` | 标准硬件触发器枚举、读取、配置与清除 | 触发器槽号与 `tdata1–3` 编码 |
| `0x1C` / `0x1D` | `READ` / `WRITE_REGISTERS_BATCH` | `count:u16` + `count` 项 `[width:u8, regno:u16(, data)]` | 读返回 `count:u16` + 逐项 `[status:u8, width:u8, data]`（失败项填 0）；写返回 `count:u16` + `status[count]` |
| `0x1E` / `0x1F` | `READ` / `WRITE_MEMORY_PROGBUF` | 同 `0x12 / 0x13`（不支持 Exact） | 显式使用 Program Buffer 路径 |
| `0x21` | `DTM_HARD_RESET` | 空 | `dtmcs:u32`（DTM 硬复位并重新读取） |
| `0x22` / `0x23` | `PERIODIC_MEMORY_DUMP` / `BLOCK_DUMP` | 早期单点/单块周期采样（兼容保留） | 新工具请优先使用 `0x2D` 多区域周期采样 |
| `0x24` | `FILL_MEMORY` | `flags:u8, width:u8, zero:u8(0), count:u32, addr:u64, pattern[width]` | `completed:u32`（`flags` bit 0=强制 SBA，见 6.4 节） |
| `0x25` / `0x26` | `WRITE` / `READ_MEMORY_BATCH` | `flags:u8, count:u16` + 逐项 `[width:u8, addr:u64(, data)]` | 离散地址批量读写（见 6.4 节） |
| `0x27` / `0x28` | `READ` / `WRITE_MEMORY_SBA` | 同 `0x12 / 0x13`（支持 Exact） | 显式使用 SBA 路径 |
| `0x29` / `0x2A` | `MEMORY_RING_READ` / `WRITE_SBA` | 通用 SBA 环形缓冲读写（由能力位 31 公布） | 返回 `confirmed:u16, peer_offset:u32, next_offset:u32[, data]` |
| `0x2B` | `VERIFY_TARGET_PRESENCE` | 空 | `scanned_idcode:u32`（无论成功失败均附原始扫描值，便于区分断线与换芯） |
| `0x2C` | `RESET_TRANSACTION` | 原子复位事务（支持 NDM / TAP / Hart / SoC 写寄存器 / GPCR 五种机制） | 非阻塞轮询推进，期间独占目标访问（WCH 传输不支持） |
| `0x2D` | `PERIODIC_REGION_DUMP` | 15 B 头 + `1–16` 个 16 B 区域项 | 流式回传，每帧 20 B 头 + `count` 条 `[timestamp:u64 + 数据]`（见 6.7 节） |
| `0x2E` / `0x2F` | `READ` / `WRITE_MEMORY_ABSTRACT` | 同 `0x12 / 0x13`（不支持 Exact） | 显式使用 Abstract Access Memory 路径 |
| `0x30` | `FENCE_I` | `xlen_bytes:u8`（`4` 或 `8`） | 4 B 结构化执行与清理结果（见 6.3 节） |
| `0x31` / `0x38` | `RTT_READ_UP_SBA` / `RTT_WRITE_DOWN_SBA` | 27 B 公共头（`0x38` 后接写数据） | 10 B 元数据（`0x31` 后接读数据），见 6.7 节 |
| `0x39` | `CSR_BATCH` | `count:u8(1–16)` + `count` × 11 B 项 | 有序混合 CSR 批量读写（见 6.5 节） |
| `0x3A` | `RV32_NATIVE` | `action:u8, id:u32, hart:u32` + 动作参数 | RV32 原生触发器、RAM 软件断点与单步越过断点事务（见 6.6 节） |
| `0x3B` | `DM_READV` | `count:u8, gpr_mask:u32` + `count` × `(address:u32, words:u8)` | 按寄存器号升序返回 GPR，随后按请求顺序拼接各段 RAM，见 6.2 节。 |
| `0x3C` | `STOP_SNAPSHOT` | `depth:u8, count:u8` + `count` × `(start:u32, end:u32)` + [guard + DM_WALK] | `cause:u8, pairs:u8, regs[8]:u32` + `pairs` × `(s0:u32, ra:u32)` + [DM_WALK] |
| `0x3D` | `DM_WALK` | `DM_READV` + `budget:u16, nr:u8, np:u8` + `nr × 8 B` + `np × 20 B` | 根数据与有界间接读取记录，见 6.2 节 |
| `0x3E` | `WAIT_STOP_SNAPSHOT` | `limit:u8` + `STOP_SNAPSHOT` | `hart:u32, dmstatus:u32, flags:u8, polls:u8, capture_status:u8` + 成功停机时的快照 |
| `0x3F` / `0x40` | `RVSWD_BATCH` / `SDI_BATCH` | `dmi_addr:u8 (0–127), op:u8 (0=读, 1=写), count:u16[, data:u32[count]]` | `completed:u16[, data:u32[completed]]`（仅 WCH PIO 构建如 Pico 2 支持；在对应 WCH 传输上重复读写固定 DMI 寄存器，部分失败时保留 `completed`，写操作会失效缓存的 DM 状态） |

### 6.2 接口发现（`0x01`）与 128 位能力掩码

`0x01 GET_INTERFACE_INFO` 响应 Body 固定 **41 字节**：

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 2 | `major:u8, minor:u8` | RISC-V 隧道版本（当前 `1.31`） |
| `2` | 1 | `transport_type` | 当前活动传输编号（`1/2/5/6`） |
| `3` | 4 | `generation:u32` | 传输配置代际 |
| `7` | 4 | `caps_word0:u32` | 128 位能力掩码 `bits 0–31` |
| `11` | 4 | `idcode:u32` | 扫描到的 DTM `IDCODE` |
| `15` | 4 | `dtmcs:u32` | `DTMCS` 寄存器值 |
| `19` | 6 | `version, abits, idle, dmistat, extra_idle, retry_limit` | 6 × `u8`，DTM 参数与自适应空闲统计 |
| `25` | 12 | `caps_word1..3:u32[3]` | 128 位能力掩码 `bits 32–127` |
| `37` | 4 | `busy_response_count:u32` | 累计 DMI `BUSY` 响应计数 |

#### 常用能力位速查（全局位号 `0–63`）

| 全局位 | 所属字 | 含义 |
|---:|---|---|
| `0–12` | word 0 `0–12` | DTM 发现、DMI 读写/复位、DTM 硬复位、DM 信息、Hart 控、抽象寄存器、SBA/Abstract/ProgBuf 内存、触发器、SBA 流 |
| `15–19` | word 0 `15–19` | 流式读（`0x15`）、流式写（`0x17`）、寄存器批（`0x1C/0x1D`）、等待停核（`0x0C`）、显式内存路径 |
| `27–31` | word 0 `27–31` | `0x22` 周期采样、`0x23` 块采样、内存批量（`0x25/0x26`）、显式 SBA（`0x27/0x28`）、SBA Ring（`0x29/0x2A`） |
| `32–38` | word 1 `0–6` | `0x2B` 在位验证、`0x2C` 复位事务、Hart 复位、`0x2D` 多区域采样、复位停核标志、SoC 寄存器复位、GPCR 软复位 |
| `39–44` | word 1 `7–12` | `anyhavereset` 单次边沿上报、显式 Abstract 内存、触发器 Match/NAPOT、Exact 内存（`0x80`）、`0x30 FENCE.I` |
| `45` | word 1 `13` | 显式 ProgBuf 读写（`0x1E/0x1F`）支持 4 字节访问，包括 WCH SDI 和 RVSWD。地址和长度都按 4 字节对齐时可用。未声明时主机对显式 ProgBuf 请求保留按字节访问。 |
| `47 / 53` | word 1 `15 / 21` | `0x31` RTT 上行 / `0x38` RTT 下行（SBA） |
| `49–51` | word 1 `17–19` | 预留用于可选独立 USB SBA DMA 数据接口（`SBA_DMA` / `READ` / `WRITE`） |
| `52 / 54` | word 1 `20 / 22` | WCH SDI 专用寄存器（`0x04`） / `0x39` 有序 CSR 批量读写 |
| `55–57` | word 1 `23–25` | `0x3A` RV32 原生事务 / 动作 5 候选槽取证 / 动作 6 显式 `STEP_PAST` |
| `58` | word 1 `26` | 四线 JTAG 已识别 GD32VF103 双 TAP 链（DTM `0x1000563d` + 边界扫描 `0x790007a3` 自动 BYPASS） |
| `59` | word 1 `27` | 当前传输下的 SBA 写窗口允许最多排队 16 个 4 KiB 数据分片，统一返回一个 `0x17` 回执 |
| `60` | word 1 `28` | `0x3B DM_READV`，JTAG、cJTAG、WCH SDI 和 RVSWD 共用的 RV32 停机批读 |
| `61` | word 1 `29` | `0x3C STOP_SNAPSHOT` RV32 停机快照 |
| `62` | word 1 `30` | `0x3D DM_WALK` RV32 有界指针追踪 |
| `63` | word 1 `31` | `0x3E WAIT_STOP_SNAPSHOT` 有界轮询及停机快照 |

**DM_READV** 要求选中已停机的 RV32 hart、至少 3 个 ProgBuf 字和 DATA0。请求体为 5 + 5 × count 字节，整数用小端序。掩码位 n 选择 xN，可为零。每批 1–32 段，每段 1–64 个 32 位字，CPU 地址按 4 字节对齐且不得回卷，合计最多 1024 字节 RAM。只用于可重复读的 RAM，禁止指向 MMIO。主机逐层检查解引用的范围和预算。

成功响应体为 4 × popcount(gpr_mask) 字节原始寄存器值，后接各段数据，无填充。每批共用一次现场保护和恢复，每段末尾不访问下一字。出错或现场恢复失败时只回错误状态，丢弃整批数据。

**STOP_SNAPSHOT** 和 DM_READV 使用相同的 RV32 条件。主机提供 0–64 个按地址升序、互不重叠、半字对齐的可执行代码区间 [start,end)，来自与固件匹配的 ELF。只有 CFI 明确规定 CFA=s0、旧 s0 在 CFA−8、ra 在 CFA−4 的区间才允许预读。depth 为 0–8，对应 min(8, max_frames−1)。禁止将 MMIO 当作栈。

固件先取 DPC、sp、ra、s0、a0、a1、DCSR、mstatus。cause 取自 DCSR[8:6]。首层核对 DPC，其余层核对返回地址减 2。每层仅取 [s0−8,s0)，要求 s0 四字节对齐、至少比本层 sp 高 8 字节，且与初始 sp 距离不超过 1 MiB。遇到未知布局、无效地址或达到深度上限时停止预读。成功响应体长为 34 + 8 × pairs 字节。传输、抽象命令、恢复或最终停机状态检查失败时不返回部分数据。RV32 断点上下文要求能力位 60 和 61 同时有效。

**DM_WALK** 使用同一已停机 RV32 hart 的 CPU 地址空间，仅用于可重复读取的 RAM。请求体先放 DM_READV 的根描述（允许零段），再放 `budget:u16`（1–1024 字节）、`nr:u8`（0–4）、`np:u8`（1–64），按小端序紧密排列。

- 每个范围是 `start:u32, length:u32`，长度 1–65536 字节，不得回卷。
- 每条路径为 `source:u16, depth:u8, width:u8, literal:u32, offsets[3]:u32`。source 为 0xFFFF 表示使用 literal，否则是根响应内的字节偏移，须指向单个 GPR 或单段内的四字节指针。depth 为 1–3，按顺序将偏移加到当前指针。中间值为四字节指针，末值宽度为 1、2、4 或 8 字节。
- 固件逐层按范围编号和对齐地址稳定排序。指针和整个对齐读取必须位于同一允许区间。8 字节值按 8 对齐，其他按 4 对齐。合并连续段，每段最多 256 字节。预算只扣实际间接读取的对齐字节，复用同一范围内已读的数据不重复计费。遇到空指针、越界或预算不足时仅停止相应路径。
- 响应体为根数据、`records:u8` 和逐段 `range_index:u8, address:u32, words:u8, data[4×words]`。主机从根数据和记录重建每跳并验证顺序、地址、长度和预算。缺失或多余记录使整批无效。传输、抽象命令或恢复失败不发布部分结果，不自动重试。

**WAIT_STOP_SNAPSHOT** 在 JTAG、cJTAG、WCH SDI 和 RVSWD 上共用。先校验完整的 `STOP_SNAPSHOT` 参数，再对已选 RV32 hart 观察 1 到 `limit`（1–64）次。状态标志与 hart 状态命令相同。不会主动停机、恢复执行或确认复位。运行中耗尽预算、复位或 hart 不可用时只返回 11 字节观察结果，`capture_status=0`，不访问 ProgBuf。仅在确认稳定停机后复用末次轮询作为快照的入口检查，保留最终状态和代次检查。采集成功时追加完整的 `0x3C` 响应体。采集失败时仅返回观察结果和非零 `capture_status`，不得重试。请求或观察失败由外层状态报告。

**条件合并**　`0x3C` 和 `0x3E` 的 CFI 区间之后可追加 `n:u8, regs[8]:u32, pairs[n]:(s0:u32,ra:u32)` 和完整的 `0x3D` 请求体（不含操作码）。要求 1 ≤ n ≤ depth。先校验所有参数和响应容量。只有本次寄存器、帧数和每对保存值完全匹配才继续读取根值和指针，并追加完整的 `0x3D` 成功响应体（不含操作码和状态）。从保存值取得原始 x8、x9。沿用范围、预算、末次状态检查和失败不重放规则。未匹配时仅返回新快照，不按旧地址访问 RAM。

### 6.3 DM（`0x05`）、Hart 状态、触发器（`0x18–0x1B`）、复位事务（`0x2C`）与 `FENCE.I`（`0x30`）

- **`0x05 GET_DM_INFO`**（28 B）：
  `dm_version:u8`, `hartsel_bits:u8`, `selected_hart:u32`, `dmstatus:u32`, `abstractcs:u32`, `sbcs:u32`, `dm_caps:u32`, `datacount:u8`, `progbufsize:u8`, `sbasize:u8`, `sbaccess_mask:u8`, `last_cmderr:u8`, `last_sberror:u8`。
- **`hart_status` 公共响应（9 B，用于 `0x06–0x0B`）**：
  `hart_index:u32` (0..3), `dmstatus:u32` (4..7), `flags:u8` (8)。
  - `flags` 位定义：`bit 0`=HALTED、`bit 1`=RUNNING、`bit 2`=UNAVAILABLE、`bit 3`=NONEXISTENT、`bit 4`=RESUME_ACK、`bit 5`=HAVE_RESET（能力位 `39` 置位时为单次边沿上报并自动清除）、`bit 6`=AUTHENTICATED。
- **`0x0C WAIT_HART_STOP`**（`22 + 2 * width` B）：
  - 响应布局：`state:u8`（`0`=运行、`1`=停核、`2`=不可用）、`detail_flags:u8`（bit 0=寄存器有效、bit 1=触发器有效、bit 2=轮询耗尽、bit 3=触发器扫描不完整、bit 4=由 DPC 推断、bit 5=归因不可用）、`polls_used:u16`、`hart_index:u32`、`dmstatus:u32`、`hart_flags:u8`、`dcsr_cause:u8`、`trig_type:u8`、`trig_kind:u8`、`trig_access_size:u8`、`reserved:u8(0)`、`trig_index:u16`、`reserved:u16(0)`、`dpc:u32|u64`、`trig_tdata2:u32|u64`。
  - 全槽扫描时自动保存并验证还原 `TSELECT`；若还原无法确认则返回外层 `IO_FAULT`。请求 `trigger_count=0` 时走基本停机路径。
- **标准硬件触发器（`0x18–0x1B`）**：
  - `0x18 ENUM_TRIGGERS`：请求 `width:u8 (4|8)`（1 B）；响应 `count:u16, type_mask:u16`（4 B）。
  - `0x19 GET_TRIGGER`：请求 `width:u8 (4|8), index:u16`（3 B）；响应 `7 + 3 * width` B：`index:u16, width:u8, type:u8, kind:u8, mode_mask:u8, access_size:u8, tdata1:u32|u64, tdata2:u32|u64, tdata3:u32|u64`。
  - `0x1A CONFIGURE_TRIGGER`：请求 `width:u8 (4|8), index:u16, kind:u8, mode_mask:u8, access_size:u8, value:u32|u64`，可选追加 4 B 扩展匹配 `[match:u8, select_data:u8(0|1), timing:u8(0|1), chain:u8(0|1)]`（总长 `6 + width` 或 `10 + width` B）；响应同 `0x19`。
  - `0x1B CLEAR_TRIGGER`：请求 `width:u8 (4|8), index:u16`（3 B）；响应空。
- **`0x2C RESET_TRANSACTION`（原子复位事务）**：
  - 公共请求前 5 B：`command:u8`（`0`=START、`1`=POLL、`2`=CANCEL、`3`=RETRY_CLEANUP），`token:u32`（`START` 须非零递增；`POLL` 允许填 `0` 查询当前事务）。
  - `START (0)` 固定 17 B 头为 `command:u8(0), token:u32, mechanism:u8 (0=NDM, 1=TAP, 2=Hart, 3=SoC写寄存器, 4=GPCR软复位), flags:u8 (bit 0=复位后停核，仅机制 0 和 2，Hart 回退到 NDM 时保留), assert_ms:u16 (TAP须为0), minimum_ms:u16, settle_ms:u16, maximum_ms:u16, timeout_ms:u16`。延迟须满足 `minimum_ms ≤ settle_ms ≤ maximum_ms ≤ 5000`。`timeout_ms` 须大于断言时间和实际稳定时间之和，上限为 15,000 ms。
    - 机制 `3` 追加 `1..N` 组 12 B `[addr:u32 (4B对齐), value:u32, mask:u32]`（要求 `value & ~mask == 0`）；
    - 机制 `4` 追加 12 B（总长 29 B）：`ir_addr:u8, ir_data:u8, ir_bits:u8 (1–16), addr_bits:u8 (1–32), address:u16, reserved:u16(0), mask:u32 (非零)`。
  - 成功响应固定 **18 B**：`token:u32, phase:u8 (0=IDLE, 1=ASSERT, 2=HOLD, 3=SETTLE, 4=DISCOVER, 5=CLEANUP, 6=DONE, 7=RECOVERY), status:u8, cleanup_status:u8, mechanism:u8, hart_flags:u8, hart_reset_method:u8 (仅机制2), settle_ms:u16, assert_ms:u16, hart_index:u32`。
- **`0x30 FENCE_I`**（4 B）：
  - 请求 `xlen_bytes:u8`（`4` 或 `8`）。
  - 响应 `[primary_status:u8, cleanup_status:u8, flags:u8, first_cmderr:u8]`，外层状态优先取 `primary_status`，主执行成功时取 `cleanup_status`。

### 6.4 内存访问扩展：Exact、流式读写（`0x15–0x17`）、批量与 Ring（`0x29–0x2A`）

- **Exact 不重放模式（能力位 `43`）**：
  - 仅支持 `0x12/0x13` 与 `0x27/0x28`，将 `width` 最高位 `0x80` 置位启用（`0x1E/0x1F` 与 `0x2E/0x2F` 拒绝）。
  - 响应固定以 **6 B 结构化头** 开头：`primary_status:u8, flags:u8, completed_items:u16, stage:u8, cleanup_status:u8`；读操作后接 `completed_items * width` 字节数据。
  - 外层 `status` 取首个执行错误（主执行成功则取 `cleanup_status`）；无论成功失败均保留这 6 B 进度头。
- **流式内存读（`0x15`）、取消（`0x16`）与流式内存写（`0x17`）**（无活动超时 2 s）：
  - `0x15 READ_MEMORY_STREAM`：请求固定 **23 B**：`access_size:u8 (1|2|4|8), reserved:u16(0), span_length:u32, repeat_count:u32, chunk_length:u32 (0=自动), address:u64`（总长 `span_length × repeat_count`，常规单次读填 `repeat_count=1`）。每个 `STREAM` 响应 Body 为 `sequence:u16, logical_offset:u64`（10 B）+ `data[chunk]`；中途失败置 `ERROR` 仅返回 10 B 头并结束流。
  - `0x17 WRITE_MEMORY_STREAM`：每帧 Body 头固定 **32 B**（写数据从整帧偏移 `8 + 32 = 40` 开始）：`access_size:u8, options:u8 (bit 0=START，首帧置 1、续帧置 0), reserved0:u8(0), sequence:u16 (0起递增), reserved1:u16(0), logical_offset:u64, total_length:u64, address:u64, reserved2:u8(0)` + `data[]`。首帧用 `flags=REQ (0x00)`，续帧用同一 `tag` 和 `flags=STREAM (0x03)` 并重复流元数据；窗口结束返回单个 `RESP` 帧，Body 为 `committed_bytes:u64`（8 B，目标侧已确认提交的前缀字节数）。
  - `0x16 CANCEL_MEMORY_STREAM`：空 Body，幂等取消活动读流、写流或周期采样（`0x15/0x17/0x22/0x23/0x2D`），返回 `completed:u64`（8 B，读写流为字节偏移，采样为已完成样本组数）。
- **`0x24 FILL_MEMORY`**：请求 `flags:u8(bit 0=SBA), width:u8, reserved:u8(0), count:u32, address:u64, pattern[width]`；响应返回 `completed:u32`（中途出错也返回已写入项数）。
- **`0x25 / 0x26` 离散内存批量写 / 读**：请求头 `flags:u8(bit 0=SBA), count:u16`，后接 `count` 项 `[width:u8, address:u64]`（写命令每项末尾附 `width` B 数据）；写响应为 `completed:u16`，读响应为 `completed:u16` + 按序拼接数据。
- **`0x29 / 0x2A` SBA 环形缓冲读 / 写（能力位 `31`）**：请求头固定 **31 B**：`reserved:u8(0), limit:u16, capacity:u32 (≥2), buffer_addr:u64, producer_addr:u64 (4B对齐), consumer_addr:u64 (4B对齐)`（写命令 `0x2A` 后接 `limit` B 数据）；响应为 `confirmed:u16, peer_offset:u32, next_offset:u32`（10 B，读命令 `0x29` 后接 `confirmed` B 数据）。

### 6.5 有序 CSR 批量读写（`0x39`）

- **能力位**：`RISC-V 0x01` 能力位 `54`（JTAG / cJTAG / WCH SDI / RVSWD 均支持）；要求目标核心处于**停核状态**。
- **请求 Body**：`count:u8`（`1–16`）+ `count` 项定长 **11 B** `[kind:u8 (0=读, 1=写), csr:u16, value:u64]`。
- **响应 Body**：`xlen_bytes:u8 (4|8), count:u8` + `count` 项定长 **9 B** `[item_status:u8, value:u64]`（写操作与失败项 `value=0`）。
- **前置校验**：发起任何目标写之前先整批校验：`csr ≤ 0x0FFF`、读请求 `value == 0`、RV32 写值高 32 位为 `0`；若包含写 `misa (0x0301)`，必须排在批尾。

<a id="564-probex-ob-rv32-原生调试事务0x3a"></a>

### 6.6 RV32 原生调试事务（`0x3A`）

由 `RISC-V 0x01` 能力位 `55` 公布（动作 `5` 另需位 `56`，动作 `6` 另需位 `57`），亦可经 `Control 0x2A` 查询。限单个 RV32 hart（`hart < 2^20`），通过 JTAG、cJTAG、WCH SDI 或 RVSWD 执行。

WCH 主机按接口能力位启用原生事务和停机采集（位 60–63）。旧固件未公布相应位时保留基础命令。已验证的 X315 和 V407 使用 M+U 特权级掩码 5。仅在芯片 ID、marchid、mimpid 三者匹配时接受类型 2 触发器的固定零 dmode。X315 仅允许执行断点。读取触发器后不能假定 TSELECT 仍选中该槽，直接写 TDATA 前须显式选槽并核对。

#### 公共请求头（9 B）与事务契约

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 1 | `action` | 动作编号 `0–6` |
| `1` | 4 | `id` | 会话内非零操作 ID；变更动作（`1/2/4/6`）在同一 `(nonce, generation)` 内必须严格递增，否则外层返回 `RESOURCE_CONFLICT` |
| `5` | 4 | `hart` | Debug Module 目标 hart 编号（`0` 至 `2^20 - 1`） |

- **外层错误 vs 内层回执**：
  - 请求长度/参数非法（`LENGTH_MISMATCH` / `INVALID_ARGUMENT`）、存在活动流或周期采样（`BUSY`）、重复/回退的变更 `id`（`RESOURCE_CONFLICT`）、回包超限（`OVERFLOW`）或动作 `3` 查无缓存（`UNAVAILABLE`）时，**外层直接返回错误且 Body 为空**。
  - 外层返回 `OK` 表示事务已被受理，实际执行结果与现场清理状态由 Body 中的 `primary` 和 `cleanup` 字段报告——**仅当 `primary == OK && cleanup == OK` 时才可认定成功**。若为安装/撤销/补丁临时停核，仅当确认由本事务停住且清理通过时才自动恢复运行。
- **幂等回执缓存**：固件缓存同 `(nonce, generation)` 下最近一次变更动作（`1/2/4/6`）的完整 Body；若 USB 回包丢失，主机须先用相同 `(id, hart)` 发动作 `3` 找回原回执，切勿直接换新 `id` 重发。

#### 动作明细表

| `action` | 总长（Body） | 追加请求字段（偏移 `9` 起） | 行为与约束 |
|---:|---:|---|---|
| `0` 枚举触发器 | `9 B` | 无 | 枚举触发器槽数与支持的 `type` 位图（`types` 的 bit `t` 表示存在 type `t`），保存并恢复 `tselect` |
| `1` 安装触发器链 | `17 + 6*count` | `kind:u8 (1=读, 2=写, 3=读写, 4=执行), mode_mask:u8 (1–31), access_size:u8 (0\|1\|2\|4\|8), count:u8 (1–4), reserved_slots:u32` + `count` × 6 B `[match:u8 (0–5), flags:u8, value:u32]` | 跳过 `reserved_slots` 置位槽，在 `1–4` 个连续空闲槽安装比较链（`flags` bit 0=数据比较，bit 1=执行后匹配），逐槽验证 WARL 回读并在全链启用后复核 |
| `2` 撤销触发器链 | `11 + 24*count` | `first_slot:u8, count:u8 (1–4)` + `count` × 24 B `[before:3*u32, after:3*u32]` | 忽略硬件 hit 位（type 2 bit 20 / type 6 bits 22,25）核对当前 `tdata1–3` 与 `after`，确认前一槽未链入，写回并核对 `before`；遭外部篡改返回 `primary = RESOURCE_CONFLICT` |
| `3` 查询缓存回执 | `9 B` | 无 | 按 `(nonce, generation, id, hart)` 读取最近一次变更的原始回执，不访问目标硬件 |
| `4` RAM 软件断点 | `22 B` | `width:u8 (2\|4), address:u32 (2B对齐), expected:u32, replacement:u32` | 仅允许合法 16/32 位指令与同宽 `EBREAK`（`0x9002` / `0x00100073`）互换；安装时确保 `DCSR.ebreakm/s/u` 覆盖当前特权级；经 ProgBuf 写入复核后执行受保护 `FENCE.I`，失败尽量回滚原指令和 `DCSR` |
| `5` 候选槽取证 | `13 B` | `requested_mask:u32`（恰有 `1–4` 个置位） | 需能力位 `56`。在已停机、无复位的目标 hart 上读取指定槽原始 `tdata1–3`；不改变运行态，不覆盖最近变更回执；保存并验证还原 `tselect` |
| `6` 显式单步越过断点 | `26 B` | `slot:u8, expected_dpc:u32, expected_tdata1:u32, expected_tdata2:u32, expected_tdata3:u32` | 需能力位 `57`。复核已停机、无复位、`DCSR.cause=2 (trigger)`、精确取指地址等于 `dpc`、前槽未链入（接受 type 2 及受限 type 6），临时禁槽 → 遮蔽中断单步 → 复原槽并保持停机 |

#### 响应 Body 布局

1. **动作 `0 / 1 / 2 / 4`**（12 B 公共头 + 动作 `1` 可选槽指纹）：

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, count:u8` | 主状态、清理状态、最终 `hart_flags`（0=未确认）、枚举/操作槽数 |
| `4` | 4 | `first_slot:u16, types:u16` | 动作 `1` 起始槽号 / 动作 `0` 支持的 trigger type 位图 |
| `8` | 4 | `dmstatus:u32` | 事务结束时读取的 `dmstatus` |
| `12` | `24*count` | `points[count]`（仅动作 `1` 成功） | 每槽 `[before_tdata1..3:u32[3], after_tdata1..3:u32[3]]`，供动作 `2` 撤销核对 |

2. **动作 `5` 候选槽取证**（20 B 头 + `count` × 16 B）：

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, count:u8` | 首个错误、`tselect` 还原状态、hart 状态、返回条目数 |
| `4` | 16 | `reserved:u32(0), dmstatus:u32, requested_mask:u32, read_mask:u32` | 仅完整读出三字 CSR 的槽才置 `read_mask` 对应位 |
| `20` | `16*count` | 升序条目 `[slot:u8, status:u8, reserved:u16(0), tdata1:u32, tdata2:u32, tdata3:u32]` | 单槽失败保留其 `status` 且三字清零，继续扫描其余槽 |

3. **动作 `6` 显式 `STEP_PAST`**（固定 20 B）：

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, progress:u8` | `progress`: `0`=未发单步，`1`=单步可能已发出（须核对上下文），`2`=收到恢复确认并确认新停机 |
| `4` | 8 | `slot:u8, regs_valid:u8, reserved:u16(0), dmstatus:u32` | `regs_valid=1` 表示下方 `dpc/dcsr` 有效 |
| `12` | 8 | `dpc:u32, dcsr:u32` | 仅当 `primary=OK, cleanup=OK, regs_valid=1`、无复位停机且 `DCSR.cause=4` 时可确认正常单步 |

### 6.7 SEGGER RTT（`0x31` / `0x38`）与多区域周期采样（`0x2D`）

#### SEGGER RTT（SBA 路径）

`0x31`（上行读，能力位 `47`）与 `0x38`（下行写，能力位 `53`）共用 **27 B 请求头**：

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 1 | `channel` | RTT 通道号（`0–15`） |
| `1` | 2 | `limit` | 最大读写字节数（`1–8,152`） |
| `3` | 4 | `cpu_buffer` | CPU 视角缓冲区地址（用于二次校验描述符 `pBuffer`） |
| `7` | 8 | `control_sba` | RTT 控制块 SBA 地址（4 字节对齐） |
| `15` | 8 | `buffer_sba` | 环形缓冲区 SBA 地址 |
| `23` | 4 | `capacity` | 环形缓冲区容量（`≥ 2`，须与目标描述符一致） |
| `27` | `limit` | `data`（仅 `0x38`） | 待写入数据（满载 `27 + 8,152 = 8,179 ≤ 8,180 B`） |

- **响应（10 B 元数据 + 可选数据）**：`confirmed:u16, peer_offset:u32, next_host_offset:u32`；`0x31` 后接 `confirmed` 字节数据。
- **并发校验**：提交新偏移前固件二次复核控制块与描述符，若被目标篡改则返回 `INVALID_STATE`；空间不足允许短写并返回实际 `confirmed`。

#### 多区域周期内存采样（`0x2D`）

| 结构 | 字节布局 |
|---|---|
| **请求头（15 B）** | `region_count:u8 (1–16), reserved:u16(0), period_us:u32 (0–10,000,000), sample_count:u32 (0=持续), samples_per_frame:u16, flags:u16(0)` |
| **区域项（×16 B）** | `address:u64, length:u32, access_size:u8 (1\|2\|4\|8), reserved:u8[3](0)` |
| **流响应头（20 B）** | `sequence:u16, next_sample:u32, timer_hz:u32, region_count:u16, count:u16, frame_flags:u16 (bit 0=LATE), sample_bytes:u32` |
| **流响应数据** | `count` 条 `[timestamp:u64 + 各区域按序拼接数据]`；执行中失败时置 `ERROR`，20 B 头后附 1 B `failed_region` |

- **自由采样 vs 定时采样**：`period_us = 0` 时要求各区域 `access_size` 相同以启用流水线全速采集；`period_us > 0` 时由硬件定时器触发采样，缓冲槽耗尽先回传已完成帧再以 `OVERFLOW` 终止流。
- **帧长与取消**：定时采样中 `samples_per_frame` 为上限，固件可提前封帧以控延迟，主机应以每帧 `count` 和 `MORE` 标志为准；发送 `0x16 (CANCEL)` 后须继续排空在途采样帧直至收到终止帧。

---

## 7. Arm CoreSight 通道（`0x03` v1.1）

### 7.1 命令总表

| Opcode | 命令名 | 请求 Body | 成功响应 Body / 说明 |
|---:|---|---|---|
| `0x01` | `PROBE_SWD` | `clock_hz:u32`（`0` 选默认） | `ack:u8, reserved:u8[3], dpidr:u32`（失败可仅返回 1 B `ack`） |
| `0x02` | `TRANSFER_SWD` | `clock_hz:u32, flags:u8, reserved:u8[3][, data:u32]` | `ack:u8, reserved:u8[3][, data:u32]`；`flags`: bit 0=APnDP、bit 1=RnW、bits 3:2=A[3:2]、bit 4=ORUNDETECT、bit 5=线路选择 |
| `0x03` / `0x04` | `MEM_READ` / `MEM_WRITE` | `clock_hz:u32, address:u32, words:u16, ap:u8, flags:u8(0)[, data]` | MEM-AP 32 位块读写，单笔最多 `2,042` 字（`8,168 B`），地址须 4 B 对齐 |
| `0x05` | `NRESET` | `operation:u8`（`0`=查询、`1`=拉低、`2`=释放） | `asserted:u8`（取决于 `ENUM_DEBUG_TRANSPORTS` 特性位 `bit 3`） |
| `0x06` | `ATTACH_JTAG` | `clock_hz:u32, bypass_ir_bits:u8, flags:u8, reserved:u8[2]` | `idcode:u32`；`flags=0` 标准附接并确认电源，`bit 0=1` 从已知 Run-Test/Idle 附接 |
| `0x07` | `PERIODIC_DUMP` | 17 B 起 + 可选多段 `[addr:u32, bytes:u16]` | 周期内存读取（见 7.5 节，特性位 `bit 4`） |
| `0x08` | `RTT` | 12 B 头（下行附数据） | 12 B 头（上行附数据），见 7.5 节（特性位 `bit 5`） |
| `0x09` | `CORE_REGISTER_BATCH` | 6 B 头 + `1–16（只读可达 32）` 项 6 B 描述 | 核心寄存器有序批量读写（见 7.2 节，特性位 `bit 7`） |
| `0x0A` | `GET_DFP_CAPS` | 空 | 12 B DFP 批处理能力与预算（见 7.3 节） |
| `0x0B` | `EXECUTE_DAP_BATCH` | 8 B 头 + `1–16` 条变长操作 | 有界 DFP 线上操作批执行（见 7.3 节） |
| `0x0C` | `ATTACH_JTAG_CHAIN` | `clock_hz:u32, active_tap:u8, flags:u8, tap_count:u8, reserved:u8, ir_lengths[tap_count]` | 指定多 TAP 链（TDO→TDI 顺序，最多 16 个 TAP、总 IR ≤ 64 位，所选 Arm DAP IR=4 位），返回 `idcode:u32` |
| `0x0D` | `SWJ_PINS` | 空为查询；8 B 为驱动并等待采样 | SWJ / nRESET 引脚直接读写（见 7.3 节） |
| `0x0E` | `NATIVE_DEBUG` | `action=0`（1 B）或 16 B 头 + 可选参数 | Cortex-M 原生运行控制、FPB 断点与 DWT 观察点（见 7.4 节） |
| `0x0F` | `STRICT_DUMP` | 13 B 头 + `1–16` 段 `[addr:u32, bytes:u16]` | 严格定时周期流式采样（见 7.5 节） |
| `0x10` | `SAMPLE_STREAM` | ≥ 14 B：`clock_hz:u32, ap:u8, address:u32, count:u32, encoding:u8` + 编码参数 | 双核高速 Arm 采样流（`PROBEX_ARM_WORKER` 构建如 Pico 2）；持续回传 `STREAM` 数据块，末尾附 12 B（编码 0–2）或 28 B（编码 ≥ 3）的终止帧载荷（详见 [ports/rp2350/README.md](../ports/rp2350/README.md)） |

### 7.2 Cortex-M 核心寄存器批量读写（`0x09`）

要求目标核心处于**停核状态**，单次 `1–16` 项混合读/写（`kind=0` 读、`kind=1` 写），由 `ENUM_DEBUG_TRANSPORTS` 特性位 `bit 7` 公布。 只读请求可根据 0x0A 位 14 扩展到 32 项。

| 方向 | 载荷（Body）布局 |
|---|---|
| **请求** | `clock_hz:u32, ap:u8, count:u8`（6 B）+ `count` × `[kind:u8, selector:u8, value:u32]`（每项 6 B，读时 `value=0`） |
| **响应** | `count:u8`（1 B）+ `count` × `[item_status:u8, value:u32]`（每项 5 B，写与失败项 `value=0`） |

- **合法 `selector`（`DCRSR.REGSEL`）**：`0x00–0x12`（`R0–R12, SP, LR, DebugReturnAddress, xPSR, MSP, PSP`）、`0x14`（特殊屏蔽组合寄存器）、`0x18–0x1F`（Armv8-M 分组栈指针与栈限制）、`0x21`（FPSCR）、`0x22/0x23`（安全/非安全特殊屏蔽组合寄存器）、`0x24`（VPR）、`0x40–0x5F`（S0–S31，亦对应 Q0–Q7 的 32 位分片）。含 FP 或 MVE 项时预读 MVFR0 和 MVFR1。FPSCR 和 S 寄存器要求 MVFR0[7:4] 或 MVFR1[11:8] 非零，VPR 要求 MVFR1[11:8] 非零。条件不满足时仅该项返回 `UNAVAILABLE`，继续执行后续项。
- **分组寄存器**：仅对已识别的 Armv8-M 内核发起传输。`0x1E–0x1F` 要求 Main Extension，其余分组选择器要求 Security Extension。`0x1A–0x1D` 和 `0x22` 还要求 `DHCSR.S_SDE=1`。M23 的 `ID_PFR1` 固定读零，故仅在 `S_SDE=1` 时确认安全扩展。无法确认支持时单项返回 `UNAVAILABLE`。硬件的特权访问限制仍然有效。
- **APv2**。先检查原生调试动作掩码的位 11 和 12。设置 `ap=0`，将 `count` 的位 7 置一，低七位保留项数，在所有项后追加小端 `base:u64`（见 7.4 节）。响应只返回实际项数。位 7 为零时，全部 256 个 APv1 索引保持原义。
- **现场保护**：写前保存 `DCRDR`、批末恢复。遇总线/超时错误时未执行项填 `CANCELLED`；若批末恢复 `DCRDR` 失败，帧头 `aux` 报清理状态并置 `ERROR`，Body 仍保留已执行结果。

<a id="563-arm-dfp-线上操作批处理arm-coresight-0x0a--0x0b"></a>

### 7.3 Arm DFP 线上操作批处理（`0x0A` / `0x0B`）与 SWJ 引脚（`0x0D`）

#### `0x0A GET_DFP_CAPS`（12 B 响应）

布局：`version:u8(1), max_ops:u8(16), reserved:u16(0), swd_flags:u16, jtag_flags:u16, max_batch_us:u32(20000)`。`swd_flags` 与 `jtag_flags` 共用位义：

| Bit | 能力 | Bit | 能力 |
|---:|---|---:|---|
| `0` | SWJ 输出（`kind 1`） | `8` | SWDv2 `TARGETSEL`（`kind 7`） |
| `1` | SWD 输入采样（`kind 2`） | `9` | DPv3 APv2 寄存器（`kind 8`） |
| `2` | 原始 JTAG 移位（`kind 3`） | `10` | 显式 JTAG 链（`0x0C`） |
| `3` | 原始 SWD DAP（`kind 4`） | `11` | 扩展 MEM-AP（`kind 9`） |
| `4` | ADIv5 MEM-AP（`kind 5`） | `12` | SWJ 引脚直接控制（`0x0D`） |
| `5` | 从 Run-Test/Idle 附接 JTAG | `13` | Cortex-M 原生调试（`0x0E`） |
| `6` | 完整 DP/AP 访问（`kind 6`） | `14` | `CORE_REGISTER_BATCH`（`0x09`）最多 32 项只读 |
| `7` | 可恢复的逐项目标错误（`0x80` 标志） | `15` | JTAG 核寄存器读取时处理 WAIT |

> `jtag_flags` 位 15（`0x8000`）表示分组读取核寄存器时可以处理写选择器后返回的 WAIT。未公布该位时，JTAG 高于 1 MHz 应逐项读取。位 14 仅说明单包容量。

> 位 14（`0x4000`）允许在对应链路的 `0x09` 请求中一次读取最多 32 个寄存器。未公布该位时，或请求中包含写操作时，最多 16 项。`0x0B` 的 `max_ops` 不变。akaLink Lite、HSLink Pro、HPM5301EVK Lite 和 HPM5300EVK 均启用此能力，在启用原生调试时公布 `swd_flags = 0x7BDB`、`jtag_flags = 0xFEF5`（未启用原生调试时为 `0x5BDB` / `0xDEF5`）。
> 启用完整 DFP 与原生调试但未启用位 14 的板型公布 `swd_flags = 0x3BDB`、`jtag_flags = 0x3EF5`（未启用原生调试时为 `0x1BDB` / `0x1EF5`）。

#### `0x0B EXECUTE_DAP_BATCH`

- **请求头（8 B）**：`clock_hz:u32, transport:u8 (3=SWD, 4=JTAG), reserved:u8(0), op_count:u16 (1–16)`，后接 `op_count` 条变长记录 `[kind:u8, length:u8, data[length]]`。
- **操作类型（`kind`）**：

| `kind` | `data` 布局 | 行为与返回值（`value:u64`） |
|---:|---|---|
| `1` | `bits:u8, pattern:u64` | SWJ 低位先送出 1–64 位（JTAG 输出到 TMS、TDI=0） |
| `2` | `bits:u8` | SWD 切输入采样 1–64 位，首采样位存 `value` 最低位 |
| `3` | `bits:u8, tms:u8, tdi:u64` | JTAG 固定 TMS=0/1 发送 1–64 位 TDI，采样 TDO 存 `value` |
| `4` | `flags:u8, reserved:u8[3], value:u32` | 原始 SWD DAP（沿用 `0x02` flags bits 4:0），保持 posted read 语义 |
| `5` | `ap:u8, width:u8 (8\|16\|32), read:u8, reserved:u8, addr:u32, value:u32` | ADIv5 MEM-AP 单次访问，地址按宽度对齐 |
| `6` | `flags:u8 (bit 0=AP, bit 1=读), ap:u8, offset:u8, reserved:u8, value:u32` | 完整 DP/AP 寄存器访问（固件自动选 bank 与收尾） |
| `7` | `targetsel:u32, flags:u8 (bit 0=经 Dormant 切换), reserved:u8[3]` | SWDv2 目标选择；返回低 32 位 `DPIDR`、高 32 位校验后 `TARGETSEL` |
| `8` | `read:u8, reserved:u8[3], ap_addr:u64, value:u32` | DPv3 APv2 寄存器访问（按 `DPIDR1.ASIZE` 校验并配 `SELECT/SELECT1`） |
| `9` | `arch:u8 (5\|6), width:u8 (8\|16\|32\|64), read:u8, reserved:u8, ap:u64, addr:u64, value:u64` | 扩展 MEM-AP 访问（ADIv5 AP 索引或 ADIv6 4 KiB 基址）；64 位访问自动处理双 DRW 并恢复 `CSW`/高字 `TAR` |

- **响应格式（8 B 头 + `completed` × 12 B）**：
  - 响应头：`completed:u16, failed_index:u16 (0xFFFF=全成), failed_ack:u8, reserved:u8[3]`；
  - 每项结果：`ack:u8, status:u8, reserved:u8[2], value:u64`（位流与 MEM-AP 成功 `ack=0`，`kind 6/7/8` 成功 `ack=1`）。前置校验或线端获取失败时 Body 为空。
- **关键语义**：
  - **前置校验与预算**：执行前一次校验全部记录、频率、估算耗时（≤ `20,000 µs`）、响应容量、引脚与 VTref。JTAG 批中 `kind 5/6/8/9` 要求已附接且当前处于 Run-Test/Idle（否则返回 `NOT_CONFIGURED` / `INVALID_STATE`）。
  - **可恢复错误（`__errorcontrol`）**：`kind 5/6` 的最高位 `0x80` 置 1 时，若目标返回可确认清除的 `FAULT`，记录 `ack=4, status=IO_FAULT, value=0` 后继续执行后续项；`WAIT`（`BUSY`）、链路错误、VTref 互锁、取消或预算耗尽均终止整批。

#### `0x0D SWJ_PINS`

- **查询（空 Body）**：返回 `swd_drive:u8, swd_read:u8, jtag_drive:u8, jtag_read:u8, max_wait_us:u32`（8 B）。位定义：`bit 0`=CLK、`bit 1`=TMS/SWDIO、`bit 2`=TDI、`bit 3`=TDO（只读）、`bit 7`=nRESET。
- **读写（8 B Body）**：`transport:u8, output:u8, select:u8, reserved:u8, wait_us:u32 (≤ 20,000)`，返回 `sample:u8`（1 B）。静态线端占用保持至下一条非 SWJ 命令；已附接 JTAG 若无法确认时钟或 `nRESET` 变化会撤销附接。

### 7.4 Cortex-M 原生调试事务（`0x0E`）

在已供电的 Arm SWD 或已附接的 Arm JTAG（须处于 Run-Test/Idle）上工作，通过所选 APv1 或 APv2 MEM-AP 访问目标核心标准 PPB 与 `CPUID`（多核可分别指定不同 `ap`）。由 `Arm 0x0A` bit 13 与 `Control 0x2A` 公布。

#### 能力查询（`action = 0`，请求 Body 1 B）

返回固定 **8 B**：`version:u8(1), tracked_cores:u8(8), tracked_points:u8(16), max_wait_ms:u8(20), actions:u32`（`actions` 按动作编号置位，当前为 `bits 1–11`）。 位 12 表示支持 7.4 节的 APv2 扩展。

#### 事务请求头（16 B，动作 `1–9`）与外层校验

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 1 | `action` | 动作编号 `1–9` |
| `1` | 1 | `ap` | 目标内核所属 APv1 MEM-AP 编号 |
| `2` | 2 | `option` | 等待预算（ms，上限 `20`）；动作 `2/3/4` 填 `0` 取上限，动作 `5` 须 `1–20`，其余动作须填 `0` |
| `4` | 4 | `clock_hz` | SWD 频率或与已附接 Arm JTAG 一致的时钟频率 |
| `8` | 4 | `token` | 变更动作（`2/3/4/7/8`）须在会话内严格递增且非零；只读动作（`1/5/6`）须填 `0`；动作 `9` 填原变更 `token` |
| `12` | 4 | `argument` | 动作参数（见下表） |

- **外层错误（空 Body）**：长度或参数非法、重复/回退的 `token`（`RESOURCE_CONFLICT`）、活动 RISC-V 流（`BUSY`）、JTAG 未附接（`NOT_CONFIGURED`）或不在 Run-Test/Idle（`INVALID_STATE`）、动作 `9` 查无缓存（`UNAVAILABLE`）。
- **外层 `OK`（固定 32 B 回执）**：事务已受理，主执行结果与现场清理结果分别看 Body 中的 `primary` 与 `cleanup`。

#### 动作明细表（`action 1–9`）

| `action` | 总长（Body） | `token` | `option` / `argument` 与追加字段 | 行为与约束 |
|---:|---:|---|---|---|
| `1` 停机快照 | `16 B` | `0` | `option=0, argument=0` | 读取当前核 `CPUID`/`DHCSR`/`DFSR`，若已停核一并读 `PC` 并返回当前 `stop_id` |
| `2` 停核 | `16 B` | 递增非零 | `option=0..20 ms, argument=0` | 请求停核并在预算内等待 `S_HALT` 置位，成功后分配/返回 `stop_id` |
| `3` 恢复 | `16 B` | 递增非零 | `option=0..20 ms, argument=前置 stop_id 或 0` | 若 `argument != 0` 且与当前 `stop_id` 不符则拒绝（防误放行过期停机） |
| `4` 单步 | `16 B` | 递增非零 | 同恢复，沿用当前 `C_MASKINTS` | 带可选 `stop_id` 校验单步执行并等待重新停核，成功后分配新 `stop_id` |
| `5` 等待停机 | `16 B` | `0` | `option=1..20 ms, argument=上次 stop_id 或 0` | 在预算内轮询直至出现新的有效 `stop_id`（`!= argument`），超期 `primary = TIMEOUT` |
| `6` 查询比较器 | `16 B` | `0` | `option=0, argument=0` | 读 `FP_CTRL` / `DEMCR` / `DWT_CTRL`，在 `detail` 返回 FPB/DWT 槽数与修订号 |
| `7` 安装点位 | `20 B` | 递增非零 | `option=0, argument=目标地址`，偏移 `16` 追加 `kind:u8, reserved:u8(0), span:u16` | `kind=1` 为 FPB 取指（`span=2` 且地址 2B 对齐）；`2/3/4` 为 DWT 读/写/读写（`span` 为非零 2 的幂次且地址按 `span` 对齐）。Armv8-M/v8.1-M 单槽仅支持 1、2、4 字节，更大合法跨度使用相邻的下界和上界槽（含端点），回执报告下界槽。无可用配对时返回 `RESOURCE_CONFLICT`。仅分配支持数据地址匹配的空闲槽。必要时临时停核，仅由本次停核且清理通过时自动恢复 |
| `8` 清除点位 | `16 B` | 递增非零 | `option=0, argument=安装时的 token` | 核对并恢复安装前保存的比较器寄存器值；支持释放借用的使能位 |
| `9` 查缓存回执 | `16 B` | 原 `token` | `option=0, argument=0`（`ap` 须匹配） | 仅读取最近一次变更的 32 B 缓存回执，不访问目标硬件 |

#### 寄存器快照与 APv2 核调试

启用 Arm 原生调试时，动作掩码为 `0x00001FFE`。位 12 表示扩展能力。操作 12 仍嵌套在动作 11 中，仅需位 11。

原生命令 0x0E 的动作能力位 11 表示支持 APv2 核调试。请求体为 24 字节小端格式 [11, 操作, wait_ms:u16, hz:u32, token:u32, argument:u32, base:u64]。基址属于当前 DP，按 4 KiB 对齐且小于 2^52。状态（1）、暂停（2）、恢复（3）、单步（4）、等待（5）、查询回执（9）和单步带快照（10）沿用原操作的令牌与参数规则。操作 12 在内核暂停时读取 R0–R15 和 xPSR，等待时间、令牌及参数均为零。回包标识内部操作，两种快照均使用下文格式。查询回执必须提供原基址与令牌。

位 11 和 12 同时置位时，动作 11 还支持查询点位（6）、安装（7）和移除（8）。安装时在 24 字节头后追加原有 4 字节点位描述，合计 28 字节。移除和查询回执须使用原基址。位 12 同时声明 7.2 节的 APv2 批量读写能力。`0x0A` 的 JTAG 位 15 仍仅表示 WAIT 恢复能力。

每次请求选择并校验 MEM-AP，保留 CSW 安全属性，结束时恢复改动过的 CSW。传输预留 (27 + 4 × N) × 512 个时钟周期。安装和移除取 N = 192，快照取 68，批量读写取 7 + 3 × 项数，其余取 16。预留时间超过 500 ms、响应空间不足或缺少所需能力位时，主机应在执行前改用显式 APv2 访问。

原生命令 0x0E 的动作 10（能力位 10）执行一次单步并返回停止时的寄存器快照。请求沿用 STEP 头部，使用新的非零操作令牌。成功时，32 字节回执后附 17 个小端 32 位字（R0–R15、xPSR）。执行或清理失败时仅返回回执。RESULT 也仅查询回执。响应不确定时禁止重发单步。只有在发出动作 10 之前才能回退到分开的单步和寄存器读取。

#### 事务回执布局（固定 32 B）

| Body 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| `0` | 4 | `action:u8, primary:u8, cleanup:u8, flags:u8` | `flags`: `bit 0`=控制请求已尝试、`bit 1`=线端写入已应答、`bit 2`=核心状态有效、`bit 3`=PC 有效 |
| `4` | 4 | `token:u32` | 回显请求 `token` |
| `8` | 8 | `cpuid:u32, stop_id:u32` | `stop_id=0` 表示无确认停机；同一次停机保持不变，恢复后再次停机分配新 ID |
| `16` | 12 | `dhcsr:u32, dfsr:u32, pc:u32` | 原始 `DHCSR`/`DFSR` 供主机判别停机原因；`pc` 仅在 `flags bit 3=1` 时有效 |
| `28` | 4 | `detail:u32` | 动作 `6`：`[7:0]`=FPB 槽数、`[15:8]`=FPB 修订号、`[23:16]`=DWT 槽数、`bit 24`=DWT 门控关闭（槽数未知）；动作 `7/8`：`[7:0]`=点位类型 `kind`、`[15:8]`=槽号，`[30:16]`=观察到的 DWT 匹配位图 |

Armv8-M 读取 FUNCTION 会清除 MATCHED。分配时检查后继槽是否反向链接，并跳过不必读取的槽。动作 7/8 的 `detail` 位 `16+n` 记录扫描或校验时观察到的活动槽 n 的 MATCHED（不含上界槽），即使分配冲突也可返回。零位不能证明未发生匹配。共享调试器需协调读取。

- **句柄与 `stop_id` 失效条件**：SWD `TARGETSEL` 变更、调试链路重建、会话重置使全部句柄失效；观察到目标核复位（`S_RESET_ST`）或经旧协议（如 `0x09`）改写核心寄存器时，对应核的 `stop_id` 归零失效。离开会话前主机应清除自己安装的点位。

### 7.5 周期内存读取（`0x07`）、SEGGER RTT（`0x08`）与严格周期采样（`0x0F`）

| 命令 | 请求 Body | 响应 Body | 关键约束 |
|---|---|---|---|
| `0x07` 周期读取 | `clock_hz:u32, ap:u8, addr0:u32, bytes0:u16, samples:u16, period_us:u32` + 可选多段 `[addr_i:u32, bytes_i:u16]` | `timer_hz:u32, sample_bytes:u16, completed:u16` + `completed` × `[timestamp:u64 + 数据]` | 每段地址与长度 4 B 对齐；`period_us × (samples - 1) ≤ 250 ms`；单点 4 B 自动启用流水线采集 |
| `0x08` SEGGER RTT | `control_addr:u32, clock_hz:u32, limit:u16, ap:u8, flags:u8`（bit 7=下行、bits 3:0=通道），下行附 `limit` B | `confirmed:u16, reserved:u16(0), peer_offset:u32, next_host_offset:u32`，上行附 `confirmed` B | 上下行单帧 `1–8,168 B`；缓存已验证的控制块布局，提交偏移前复核描述符不变量与 owner 偏移；`confirmed=0` 表示空/满 |
| `0x0F` 严格周期采样 | `clock_hz:u32, ap:u8, samples:u16 (0–65535), period_us:u32 (1–250000), samples_per_frame:u16 (0=自动)` + `1–16` × `[addr:u32, bytes:u16]` | 流式帧：`timer_hz:u32, sample_bytes:u16, first_index:u16, count:u16, reserved:u16(0), deadline_origin:u64` + `count` × `[timestamp:u64 + 数据]` | 相位容差 ≤ 5%；超期 `TIMEOUT` 可附 `issued:u16, reason:u16 (1=未触发, 2=积压, 3=超容差, 4=单时隙超期), lateness_cycles:u32`；槽耗尽以 `OVERFLOW` 终止 |

HSLink Pro FGPIO 上的 Arm `0x0F` 和 RISC-V 定时采样按会话互斥使用 GPTMR0 通道 0。固定地址的 4 B 采样在 20 MHz SWD 下按每拍 6 µs 使用定时器，在 30 MHz SWD 下按每拍 5 µs 使用定时器。单段连续 8、12 或 16 B 若完全位于同一个 16 字节对齐的 MEM-AP 窗口内，每组分别使用连续两、三或四拍。每拍提交一次有界的 4 B posted read，下一拍取回结果。完整采样组按地址顺序拼接，时间戳取第一字的采样时刻。最后一字由前台取回，USB 也由前台提交。常规采样在前台执行 SWD 读取。

ProbeX Lite／HSLink Pro FGPIO 在已连接的 Arm JTAG 上也支持 `0x0F`。时钟须与建链一致，DAP 靠近 TDO，允许其后有一个 BYPASS TAP。单段 4、8、12 或 16 B 必须落在同一 16 B 对齐窗口内，多字使用 MEM-AP BD0–BD3。组周期除以字数须为整数微秒，30 MHz 下每字至少 5 µs，20 MHz 下至少 6 µs。每组时间戳对应首字，各字依次采样。支持有限组数及 `samples=0` 持续流，停止和回绕规则同下，采样期间不支持 RTT。旧固件可返回 `UNAVAILABLE`。

在 ProbeX Lite／HSLink Pro FGPIO 上，30 MHz SWD 下固定地址 4 B、周期 10–100 µs 的采样也使用定时器。周期设为 33–100 µs 时，同一 AP、同一时钟的 RTT 上行读可以在采样期间交错提交，每次响应最多返回 64 B。探针先采样，仅在完整操作能赶在下次定时器中断前完成时读取或更新一个 RTT 内存字。该时隙包含取回已提交的采样值和恢复采样 TAR。其他 RTT 请求在采样期间返回 `BUSY`。主机应按请求标签匹配响应，并在请求 RTT 时持续接收采样帧。

对上述 33–100 µs 的单字定时采样，`samples=0` 启动持续流，探针保持同一采样定时器和时间原点。`first_index` 为绝对样本序号的低 16 位，回绕时记录的 64 位时间戳保持连续。发送空请求体的 Arm `0x0F` 停止持续流。主机需按标签分别接收停止确认和原流的 `CANCELLED` 终帧，之后可继续使用原 USB 会话。停止时未提交的尾部样本可能被丢弃。

定时器持续采样使用 `samples_per_frame = 0`（自动）。协商的响应容量足够时，4、8、12、16 B 每帧分别为 341、170、113、85 组。整次采样能放进十四个采样槽时，可以使用更短的帧。超期原因 4 的 `lateness_cycles` 记录单个定时器时隙已用的周期数。常规采样会在开采前拒绝连每组所需的最少线上时钟都容纳不下的周期。

---

## 8. 原始扫描与外设通道（`0x02` / `0x04` / `0x05` / `0x11`–`0x16`）

### 8.1 Raw JTAG（`0x02`）与 Raw cJTAG（`0x05`）

两者版本均为 `1.4`，使用前须先通过 `Control 0x21` 配置对应的物理传输（`kind=01` 或 `kind=02`）。

| Opcode | 适用通道 | 请求 Body | 成功响应 Body / 说明 |
|---:|---|---|---|
| `0x01` | `0x02` / `0x05` | 空 | 40 B：`major:u8, minor:u8, max_cycles:u16, caps:u32, jtag_bitmap:u32[4], cjtag_bitmap:u32[4]` |
| `0x02` | `0x02` / `0x05` | `flags:u8(0), bit_count:u16, packed_cycles` | 打包周期扫描：每拍 2 位（`bit 0=TDI, bit 1=TMS`），低位起每字节 4 拍，单次最多 `32,708` 拍；响应 `bit_count:u16, packed_tdo`（LSB 优先） |
| `0x04` | 仅 `0x05` | `edges:u8`（`1–255`） | cJTAG Escape：TCKC 为高时产生指定数量 TMSC 边沿；完成后用 `0x05` 恢复 OScan1；响应空 |
| `0x05` | 仅 `0x05` | `format:u8(9), flags:u8(0)` | cJTAG Set Format：启用 OScan1 并同步至 Run-Test/Idle；响应空 |
| `0x06` | 仅 `0x05` | `count:u16`（`1–65,535`） | cJTAG Zero-Bit Scan：从 Idle 经 Capture/Update-DR 回 Idle 无移位；响应空 |
| `0x07` | `0x02` / `0x05` | `record_count:u8` + 逐条 `[info:u8, tdi_bits]` | CMSIS-DAP 风格序列扫描：`info` bits 5:0=位数（`0` 代表 64）、bit 6=恒定 TMS、bit 7=采集 TDO；响应按序拼接 TDO（每段整字节，高位补零） |

### 8.2 WCH Direct 通道（`0x04` v1.0）

仅在 `WCH SDI` 传输激活时可用（其余传输返回 `UNSUPPORTED_OPCODE`）。

| Opcode | 命令 | 请求 Body | 成功响应 Body | 支持寄存器 |
|---:|---|---|---|---|
| `0x01` | 读接口寄存器 | `reg:u8` | `value:u32` | `CPBR (0x7C)` 只读、`CFGR (0x7D)`、`SHDWCFGR (0x7E)` |
| `0x02` | 写接口寄存器 | `reg:u8, value:u16` | 空 | `CFGR (0x7D)`、`SHDWCFGR (0x7E)` |

<a id="spi-通道tunnel-0x11"></a>

### 8.3 SPI 通道（`0x11` v1.3）

通过帧头偏移 7（`aux / instance`）指定逻辑 SPI 实例，各实例独立保存时钟、模式与片选状态，可交替操作；`HELLO` 与 `RESET_SESSION` 回收所有实例。固定宽度整数字段为小端，地址字节按 SPI 线序传入。

| Opcode | 命令名 | 请求 Body | 成功响应 Body |
|---:|---|---|---|
| `0x01` | `GET_CAPS` | 空 | `instance_mask:u8, mode_mask:u8, flags:u8, reserved:u8, min_hz:u32, max_hz:u32, max_tx:u16, max_rx:u16`（`flags` bits 0–5：DMA、保持 CS#、全双工、配置 GPIO、分阶段读、分阶段写） |
| `0x02` | `OPEN_CONFIG` | `max_hz:u32, mode:u8 (0–3)` | `actual_hz:u32`（不高于请求值） |
| `0x03` | `CLOSE` | 空 | 空，释放共享引脚 |
| `0x04` | `GET_STATUS` | 空 | `actual_hz:u32 (0=已关), mode:u8, selected:u8` |
| `0x05` | `GET_PHASE_CAPS` | 空 | `addr_lane_mask:u8, data_lane_mask:u8, max_addr_bytes:u8, max_dummy_units:u8`（线宽位图 bit 0/1/2 对应 1/2/4 线） |
| `0x10` | `TRANSFER` | `flags:u8, reserved:u8(0), rx_len:u16, tx_data[]` | `rx_data[rx_len]`（TX 上限 `8,176 B`） |
| `0x11` | `CONFIG_IO` | 空=采样，`0`=拉低复位脚，`1`=释放复位脚 | `CDONE:u8`（仅支持配置 GPIO 的实例） |
| `0x12` | `READ_PHASED` | `cmd:u8, addr_lanes:u8, data_lanes:u8, addr_len:u8, dummy_clocks:u8, rx_len:u16, addr_bytes[addr_len]` | `rx_data[rx_len]` |
| `0x13` | `WRITE_PHASED` | `cmd:u8, addr_lanes:u8, data_lanes:u8, addr_len:u8, dummy_clocks:u8, tx_len:u16, addr_bytes[addr_len], tx_data[tx_len]` | 空（需 `flags` bit 5） |

- **`TRANSFER` 标志**：`0x01 BEGIN`、`0x02 END`、`0x04 UNSELECTED`（片选未拉低时送时钟）、`0x08 DUPLEX`（收发等长）。跨帧保持 CS# 时首帧置 `BEGIN`、中间帧 `0`、末帧 `END`；默认先发 TX 再收 RX。
- **分阶段读写约束**：须在会话打开且 CS# 释放时调用；命令固定单线，地址可用 1 线或与数据同线宽，模式字节计入 `addr_len`（读 `1–4 B`，写允许 `0 B` 且 `addr_lanes=1`）；`dummy_clocks` 须为 `8 / data_lanes` 的整数倍（最多 4 单元）；写数据上限 `min(max_tx, wire_payload_limit - 7 - addr_len)`。
- **片选时序与引脚仲裁**：GPIO 片选提供至少 2 个实际 SCLK 周期的建立与保持时间；实例 `0` 与调试接口共享引脚，须互斥使用。GPIO 与 SPI 有序联用见 [ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md#gpio-与-spi-有序执行扩展)。

**HSLink Pro v1.0 / v1.2.1 / v1.3.1** 默认将 SPI2 映射为逻辑实例 0。TCK/PB11 接 SCLK，TDI/PB13 接 MOSI，TDO/PB12 接 MISO，TMS/PA29 接低有效 CS。打开前须匹配 VTref。`GET_CAPS` 前四字节为 `01 0f 37 00`，地址和数据线宽掩码均为 `01`，不支持 `CONFIG_IO`。akaLink Lite 不提供此隧道。两者 USB 产品名同为 ProbeX Lite，主机应通过 `ENUM_TUNNELS` 判断是否支持 SPI。

### 8.4 GPIO、模拟/PWM 与 CAN 通道索引

- **GPIO/PIN（`0x12` v1.1）**：每逻辑实例对应一根物理引脚，帧头 `aux` 填逻辑实例号；详见 [ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md)。
- **ADC / DAC / PWM（`0x13–0x15` 草案）**：详见 [ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md)。
- **CAN（`0x16` 草案）**：经典 CAN、CAN FD 与 SocketCAN 桥接，详见 [ProbeX-CAN-Protocol.md](ProbeX-CAN-Protocol.md)。

---

## 附录 A：时钟频率档位与实际分频说明

以下 **12 个亚 MHz 档位**依次对应 128 位频率位图的 `bits 101–112`，具体档位由板卡按接口上报：

`100`、`125`、`200`、`250`、`300`、`400`、`500`、`600`、`700`、`750`、`800`、`900` kHz。

| 调试接口 | 支持的整数 MHz 档位 | 总档位数（含亚 MHz） |
|---|---|---:|
| JTAG、Arm JTAG、cJTAG、Arm SWD（参考 EVK 板卡；HSLink Pro / akaLink Lite 的 cJTAG 同此） | 1、2、3、4、5、6、8、9、10、12、15、18、20、25、30 | 各 27 档 |
| Arm SWD（HSLink Pro / akaLink Lite） | 1、2、3、4、8、10、12、15、18、20、30 | 13 档（含 100 和 500 kHz） |
| WCH SDI（参考 EVK 板卡） | 1、2、3、4、5、6、7、8、9、10 | 22 档 |
| WCH SDI（HSLink Pro / akaLink Lite） | 1、2、5、6、9 | 7 档（含 100 和 500 kHz） |
| WCH RVSWD（FGPIO 参考 EVK 板卡） | 1、2、3、4、5、6、8、9、10、12、15、18、20、24 | 26 档 |
| WCH RVSWD（HSLink Pro / akaLink Lite） | 1、2、5、10、15、20 | 8 档（含 100 和 500 kHz） |

HSLink Pro 和 akaLink Lite 使用 FGPIO 时，四线 JTAG 和 Arm JTAG 均支持 100、500 kHz 以及 1、2、5、10、15、20、30 MHz；akaLink Lite 在这两个接口上还额外支持 3、4、8、12、18 MHz（共 14 档）。

ProbeX OB 使用 FGPIO 时，四线 JTAG 最高支持 30 MHz，cJTAG 最高支持 25 MHz。

30 MHz JTAG 是 ProbeX OB 的正式发布上限，不是实验性尝试档位。发布门禁使用 `hpm5100evk` 目标：单个 4 B 区域、5 µs 周期（200 kHz）、每帧 480 样本、两轮各 2,000,000 点，要求零晚帧且所有间隔在 ±5% 内；同时要求周期采样热路径驻留 ILM/RAM，否则发布打包直接失败。ProbeX OB 的 cJTAG OScan1 上限仍为 25 MHz。

- **25 MHz 实际分频**：JTAG / Arm JTAG / cJTAG / SWD 接受标称 `25,000,000 Hz`，在 360 MHz 主频下按 14 分频输出，实测约 **25.714 MHz**；30 MHz 按 12 分频。
- **FGPIO RVSWD 高速档**：24 MHz 数据阶段按 15 分频运行，18/20/24 MHz 采用窄低脉冲与下降沿后采样。
- **cJTAG 频率定义**：配置值为 `TCKC` 引脚时钟，OScan1 每逻辑位占 3 拍，有效逻辑位率约为 `TCKC / 3`。
- **WCH SDI 频率定义**。配置值是探针生成脉冲的参考频率。下图用 `T` 表示该频率的倒数。图示标称槽长为 `12T`。从机调试接口有独立时基，决定可识别的脉宽和停止条件。按 8 MHz 发送并延长帧间空闲只降低平均速率，不计入低档原生时序验收。

---

## 附录 B：物理层线端时序规格

以下波形图自左向右阅读，虚线表示省略的周期或数据段。

### B.1 四线 JTAG 与 Arm JTAG

![四线 JTAG 时序](figures/jtag.svg)

- `TCK` 低相位更新 `TMS`/`TDI`，目标上升沿锁存；高速档可在下一低相位回采前一位 `TDO` 补偿线延；移出末位同步拉高 `TMS` 进入 `Exit1`。
- RISC-V DMI 扫描长度随 `abits` 变化（7 位地址为 **41 位**：2 位 op + 32 位 data + 7 位 addr）；Arm JTAG-DP `DPACC`/`APACC` 为 **35 位**（3 位请求/ACK + 32 位数据）。

### B.2 两线 cJTAG（OScan1）

![cJTAG OScan1 时序](figures/cjtag.svg)

每个逻辑位展开为 3 个 `TCKC` 拍：第 1 拍驱动反相 `TDI`（`nTDI`）；第 2 拍驱动 `TMS`；第 3 拍释放 `TMSC` 采样 `TDO`。

### B.3 Arm SWD

![Arm SWD 读写时序](figures/swd.svg)

- 8 位请求头（`START(1), APnDP, RnW, A2, A3, Parity, STOP(0), PARK(1)`）→ 1 拍交接 → 3 位 `ACK`（`001`=OK、`010`=WAIT、`100`=FAULT）→ 32 位 LSB 优先数据 + 1 位偶校验（写事务在 ACK 后先经 1 拍交接）。
- 收到 `WAIT`/`FAULT` 时，是否补全数据相位由请求 `flags` 中的 `ORUNDETECT` 决定。

### B.4 WCH SDI（单线开漏脉宽编码）

![WCH SDI 开漏脉宽时序](figures/sdi.svg)

- T/BDT 004—2024 §6.3.2.2 规定复位后为普通 2X 模式。以从机调试接口周期 `Ts` 计，数据 1 的低电平为 `(1,4)Ts`，数据 0 为 `(6,64)Ts`，位间高电平为 `(1,16)Ts`，连续高电平达到 `18Ts` 产生 STOP。
- ProbeX 高位先行，用约 `1.125T` 和 `7T` 的低脉冲分别发送 1 和 0。读槽发短脉冲后释放 `SWIO`，通常在 `5T` 采样。线复位低脉冲约为 `512T`。
- HSLink Pro 释放线端复位脉冲后约 `3T` 检查 SWIO。若仍为低电平，主机在每个发送槽低脉冲结束时主动拉高约 100 ns 后释放，读槽则直接释放并在约 `8.5T` 采样。标准帧头按起始位、7 位地址、读写位发送。
- 标准帧为 `9` 头槽 + `32` 数据槽；启用 Bypass Packet 后头部压缩为 `1` 槽。

### B.5 WCH RVSWD（两线短帧）

![WCH RVSWD 短帧方向与时序](figures/rvswd.svg)

`SWCLK` 为高时 `SWDIO` 跳变标志 `START`/`STOP`；短帧固定 **52 位**（高位先行），末段附 1 拍时钟；状态码 `01`=成功、`11`=BUSY。

| 位号 | 短读帧（52 位） | 短写帧（52 位） |
|---|---|---|
| `0–6` | 调试器发 7 位 DMI 地址 | 调试器发 7 位 DMI 地址 |
| `7–8` | 读标志 `0` + 头偶校验 | 写标志 `1` + 头偶校验 |
| `9–13` | `9–11` 目标驱动交接，`12–13` 调试器重驱动 | 同左 |
| `14–46` | 目标返回 32 位数据 + 1 位偶校验 | 调试器发送 32 位数据 + 1 位偶校验 |
| `47–49` | 目标保留位 + 2 位状态码 | 目标保留位 + 2 位状态码 |
| `50–51` | 调试器发结束位 `11` | 调试器发结束位 `11` |

---

## 附录 C：参考板型能力对照矩阵

协议层完全通过 `GET_FIRMWARE_INFO`、`ENUM_TUNNELS`、`ENUM_DEBUG_TRANSPORTS`、`ELECTRICAL` 与 `GET_NATIVE_DEBUG_CAPS` 动态发现能力；下表仅作当前参考板型对照：

| 板型 | `profile` ID | 启动镜像 | 调试传输 | 虚拟串口 | 电气与 VTref（`0x27`） | 状态灯（`0x28/0x29`） | 外设隧道 |
|---|---:|---|---|---|---|---|---|
| **HPM5301EVK Lite** | `1` | `flash_xip` / `flash_uf2` | 全 6 种（30 / 24 / 10 MHz） | UART3 (`PB15/PB14`) | 固定 3.3 V，`flags=0`，`preset_mask=0x0001`（`3000–3600 mV`） | 不支持（`UNAVAILABLE`） | SPI `0x11`（实例 0；外部 QSPI 配置另含实例 1）、GPIO `0x12` |
| **HPM5300EVK**（HPM5361 仿真） | `2` | `flash_xip` / `flash_uf2` | 全 6 种 | UART3 | 固定 3.3 V，`flags=0` | 不支持（`UNAVAILABLE`） | SPI `0x11`（实例 0）、GPIO `0x12` |
| **ProbeX Lite（HSLink Pro v1.0 / v1.2.1 / v1.3.1）** | `3` | **必须 `flash_uf2`** | 全 6 种 + `nRESET`；硬件版本取 OTP 第 70 字高 24 位（全零按 `1.0.0`） | UART2 | 支持测量/掉压/多档/自动跟随，`preset_mask=0x0037`，默认 `5`（Auto） | 支持（熄/琥珀/绿/红，亮度 0–100%，PA02 默认 5%、PA07 默认 3%） | SPI `0x11`（默认构建，实例 0） |
| **ProbeX OB** | `4` | `flash_uf2` | RISC-V JTAG / cJTAG（不含 Arm 与 WCH） | UART2 | 依板载配置 | 依板载配置 | — |
| **ProbeX Plus** | `5` | `flash_xip` / `flash_uf2` | 高速 PLB JTAG（最高 50 MHz）与标准调试传输 | 依板型 | 依板载配置 | 依板载配置 | 依板型 |
| **ProbeX Lite（akaLink Lite）** | `6` | `flash_uf2`（TinyUF2） / `flash_xip` | 全 6 种 + `nRESET` | UART2 与 TDI/TDO 共用 | SN74LVC1T45 跟随 VTref（1.7–5.0 V），支持测量与掉压检测 | 蓝灯和黄灯 | — |
| **HPM5E00EVK（Ethernet + USB）** | `7` | `flash_xip` | 四线 JTAG（PLB 最高 50 MHz；USB `PXETH-` + TCP `:7799` 双传输） | 无（板载 FT2232 独立） | 固定 3.3 V（无 VTref 测量/电平转换） | 不支持 | SPI `0x11`（实例 0） |
| **ESP32-C6 Wi-Fi（`probex-firmware-esp`）** | `16` | ESP-IDF | 全 6 种（JTAG/SWD ≤ 20 MHz、cJTAG/WCH ≤ 10 MHz；TCP `:7799`，载荷上限 `4,092 B`） | 原生 USB Serial/JTAG 控制台 | 固定 3.3 V | 不支持 | SPI `0x11`（`x1`/`x2`）、私有 GPIO/复位 `0x80` |
| **ProbeX Pico 2（RP2350）** | `7` | RP2350 BOOTSEL UF2（`PXP2-`） | 全 6 种 + `nRESET`（PIO 最高 30 MHz；USB FS；支持 `Arm 0x10`、`RISC-V 0x3F/0x40`） | UART0（`GP0/GP1`） | 固定 3.3 V（无 VTref 测量） | 不支持 | — |

HPM5E00EVK 和 Pico 2 的固件均报告板型 ID `7`。主机可通过 USB 产品标识和上报的能力区分。
