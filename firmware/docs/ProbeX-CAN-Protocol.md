# ProbeX CAN 隧道 v1.0 草案

拟使用通道 `0x16`、版本 `1.0`、实例 `0`，由 `ENUM_TUNNELS` 发现。一个物理端口的控制器、收发器和可选终端电阻由板型共同定义。端口 ID 在 Body 内。整数为小端，紧密排列，保留位与字段填零。响应使用 ProbeX V2.0 普通帧，沿用当前 Vendor Bulk 端点。

## 控制面

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x01 GET_CAPS` | 空 | `port_mask:u32` |
| `0x02 GET_PORT` | `port:u8` | `caps:u32, max_nominal_bps:u32, max_data_bps:u32, max_lease_ms:u32, rx_slots:u16, max_tx_batch:u16, max_filters:u16, termination_ohms:u16` |
| `0x03 OPEN` | `lease_id:u32, lease_ms:u32, port:u8, mode:u8, flags:u8, termination:u8, Timing` | `lease_id:u32, now_tick:u64, expires_tick:u64, ActualTiming` |
| `0x04 RENEW` | `lease_id:u32, requested_expires_tick:u64` | `now_tick:u64, expires_tick:u64` |
| `0x05 CLOSE` | `lease_id:u32` | 空 |
| `0x06 GET_STATUS` | `lease_id:u32` | `state:u8, flags:u8, tec:u16, rec:u16, zero:u16, next_rx_seq:u64, rx_lost:u64, rx_hw_overruns:u64, tick:u64` |
| `0x07 SET_FILTERS` | `lease_id:u32, count:u16, zero:u16, Filter[count]` | 空 |
| `0x08 RESTART` | `lease_id:u32, restart_id:u32` | `restart_id:u32` |

`Timing=[nominal_bps:u32, data_bps:u32, nominal_point_permille:u16, data_point_permille:u16]`。`ActualTiming` 的布局相同，字段为已配置的实际值。位速率须与请求匹配，采样点由分频取整并回传，千分数可传 0 请求板级默认。经典 CAN 的数据段两字段为零。启用 CAN FD 时须给出非零数据段位速率。

- `caps` 的 bit 0–5 依次为 CAN FD、控制器内部回环、一次发送模式、硬件时间戳、可切换终端、硬件过滤。监听模式为基础能力。`max_data_bps=0` 表示无 CAN FD。终端未声明时 `termination_ohms=0`。
- `mode=0` 为只听，1 为正常，2 为内部回环。只听模式保持接收，禁止主动发送和 ACK。内部回环的 TX 回执表示控制器内部完成。 `flags` bit 0 启用 CAN FD，bit 1 启用一次发送模式。`termination` 的 0/1/2 依次为沿用板级默认、关闭、使能。探针按能力验证，结束会话时恢复板级默认。
- 每个物理端口同时服务一个租约。主机在同一 USB 会话代际内分配递增且非零的 `lease_id`。重复相同请求返回已有租约，保留原设置和到期时间。同 ID 不同请求返回 `INVALID_ARGUMENT`。`RENEW` 的时限及幂等规则沿用 GPIO 租约。到期、关闭、USB 重置或收发器故障时停止接收新发送请求，取消未完成的发送并释放端口。板级资源冲突返回 `RESOURCE_CONFLICT`。
- `GET_STATUS.state` 的 0–4 依次为停止、错误主动、错误警告、错误被动、bus-off。`flags` bit 0 表示控制器错误计数有效。`tec/rec` 为控制器的 TX/RX 错误计数。 `rx_lost` 为软件队列丢帧数，`rx_hw_overruns` 为硬件报告的接收溢出事件数，均从租约开始计。硬件无法提供具体丢帧数时以溢出事件报告。
- `Filter=[can_id:u32, can_mask:u32]`。多条过滤规则按 OR 匹配，单条匹配式为 `(id & can_mask) == (can_id & can_mask)`。空列表接收全部数据帧，错误报告独立保留。变更整组过滤条件时须保持已排队数据，可用硬件过滤的组合由板型验证。
- `RESTART` 用于 bus-off 后显式重新启用控制器。请求 ID 在租约内递增且非零，重复同一 ID 返回原结果。不能直接重发恢复前的队列。只有确认能重新接收或发送后才回成功。

## 数据面

`Frame=[can_id:u32, len:u8, flags:u8, zero:u16, data:u8[data_len]]`。`can_id` 沿用 SocketCAN 的 11/29 位 ID 和 bit 31 扩展帧、bit 30 RTR、bit 29 错误帧标志。普通经典帧的长度为 0–8，FD 为 0–8、12、16、20、24、32、48、64。RTR 的 `len` 表示请求长度，且 `data_len=0`。其余情况 `data_len=len`。`flags` 的 bit 0–2 分别为 FD、BRS、ESI。BRS 和 ESI 只能与 FD 同时出现，FD 与 RTR 互斥。ESI 及错误帧仅由接收端报告，错误帧的数据区为 SocketCAN 定义的 8 B。

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x10 TX_SUBMIT` | `lease_id:u32, batch_id:u32, timeout_ms:u32, count:u16, zero:u16, Frame[count]` | `batch_id:u32` |
| `0x11 TX_RESULT` | `lease_id:u32, batch_id:u32, cursor:u16, max_frames:u16` | `batch_id:u32, state:u8, zero:u8, total:u16, next:u16, count:u16, TxRecord[count]` |
| `0x12 RX_READ` | `lease_id:u32, first:u64, ack_before:u64, max_frames:u16, zero:u16` | `next:u64, produced:u64, rx_lost:u64, rx_hw_overruns:u64, count:u16, zero:u16, RxRecord[count]` |

- `TX_SUBMIT` 先校验整批帧、路数及队列容量，再接受并按列表顺序提交。当前批次结束前拒绝新的批次。超时从接受起计且在租期内。普通模式下已仲裁成功且完成总线发送的帧才记录为成功。`batch_id` 在租约内严格递增。同 ID 同 Body 返回原 ACK，同 ID 不同 Body 返回 `INVALID_ARGUMENT`，已接受的旧 ID 不会再次发送。
- `TxRecord=[index:u16, status:u8, flags:u8, tick:u64]`，按提交顺序给出终态。`flags` bit 0 表示 tick 有效，bit 1 表示时间戳由硬件采集，bit 2 表示无法确认该帧是否已经发出。一个失败或到期的批次会取消尚未发送的帧。已进入控制器且无法确认取消的帧须明确标记。`TX_RESULT.state` 的 0/1 为进行中/已结束，`next=cursor+count`。固件保留最近一批直到下一批被接受，关闭租约后的回执保留到该端口下一租约被接受或会话代际更换。 `max_frames=0` 仅查询状态。回执按协商载荷分页。
- `RxRecord=[seq:u64, tick:u64, time_flags:u8, zero:u8[3], Frame]`。`time_flags` 的 bit 0/1 表示 tick 有效/硬件采集。时间戳对应 `HELLO.timebase_hz`。序号从 0 开始。分帧只回完整记录，主机推进到 `next`，并用 `ack_before` 确认已经保存的页。`ack_before` 须小于等于 `first` 及已返回的最大 `next`。队列满时保留未确认的数据并丢弃新帧，同时推进序号并计数。下个可用序号大于 `first` 时按已有记录顺序返回，主机可从中识别缺口。`produced` 等于下一个将分配的序号，`first` 不得超过 `produced`，也不得早于当前已确认游标。返回记录时 `next` 为末条序号加一，否则指向 `produced`。`max_frames=0` 仅确认且 `next=first`。
- bus-off 暂停提交并终止当前批次，接收与错误队列按硬件状态报告。CAN 的仲裁和应答来自物理总线，`TX_SUBMIT` 的 ACK 只表示探针已接收该批任务。

## 报文示例

已打开 lease 1 后，提交批次 1，时限 100 ms。该批只包含一条经典 CAN 标准帧，ID 为 `0x123`，数据为 `11 22`。

```text
16 00 04 00 1A 00 10 00
01 00 00 00 01 00 00 00 64 00 00 00 01 00 00 00
23 01 00 00 02 00 00 00 11 22
```

## Linux SocketCAN

Linux 侧使用一对 `vxcan` 设备和用户态桥。应用绑定其中一端，继续使用 `PF_CAN`、`CAN_RAW`、`CAN_RAW_FD_FRAMES`、`candump`、`cansend` 和现有 SocketCAN 库。桥接进程在另一端读写帧，通过 ProbeX 守护进程的同一 USB 会话访问 CAN 隧道。ProbeX 守护进程仲裁 MCP 与桥的物理端口占用，调试和其他隧道按各自的板级资源判断能否同时运行。CAN 位速率、只听、终端设置、物理 bus-off、真实 TX 完成和硬件时间戳从 ProbeX 配置及状态接口获取。应用向虚拟端口写成功表示本地已排队。接收条件及错误转换须通过实测后公布。 [Linux SocketCAN](https://docs.kernel.org/networking/can.html) · [Linux vxcan 驱动](https://github.com/torvalds/linux/blob/master/drivers/net/can/vxcan.c)

桥接层验证普通帧与 CAN FD 的能力。CAN FD 的应用长度若落在两个 DLC 长度之间，向上选择可编码的长度并填充零字节。桥只转发应用请求的总线数据帧，控制器错误帧按接收方向交付。桥用非阻塞的有限批次转发数据，避免 CAN 等待占住 ProbeX USB 调度。

## 首批板型与验收

首批在 HPM5300EVK 上验证。该板使用 HPM5361，SDK 将板载 CAN 接口接到 MCAN3，J9 提供 CAN_H/CAN_L。HPM5301EVK Lite 的 HPM5301 缺少片上 CAN 控制器。外接 CAN 控制器的版本须另行实现后端并通过资源和总线测试。CAN FD 的数据段位速率按控制器、收发器及实际布线验收。 [HPM5300EVK 接口](https://hpm-sdk.readthedocs.io/en/latest/boards/hpm5300evk/README_en.html) · [HPM5301 SDK 能力表](https://github.com/hpmicro/hpm_sdk/blob/main/soc/HPM5300/HPM5301/hpm_soc_feature.h)

用独立 CAN 节点核对经典 CAN 和可用的 CAN FD、标准和扩展 ID、过滤、发送回执、只听行为、溢出和 bus-off 恢复，再用 SocketCAN 应用跑双向测试。记录满负载丢帧、时间戳偏差及 CDC 和调试并行时的吞吐。
