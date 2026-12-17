# ProbeX GPIO/PIN 隧道 v1.1

## 通道与资源

GPIO 使用通道 `0x12`、版本 `1.1`。主机完成 `HELLO` 后，用 `ENUM_TUNNELS` 发现通道，从实例 0 的 `GET_CAPS` 读取实例位图，再将逻辑实例号填入每个请求帧头的 `instance`。每个实例对应一根物理引脚。GPIO 可以在 DUT 未上电、未附接调试时打开。后续 GPIO、调试和 SPI 命令复用同一条 USB 会话。重新 `HELLO` 会开启新的会话代际并释放旧资源。 [公共帧、状态码和会话规则](ProbeX-Protocol.md#52-应用层帧格式与状态码)

SPI、调试和 GPIO 能否同时使用，由板型的引脚复用、电气路径和外设资源决定。`ENUM_TUNNELS` 表示各通道可用，并行条件由板级资源仲裁判定。当前 HPM5300EVK 和 HPM5301EVK Lite 的 SPI0 与 RISC-V、Arm、WCH 调试及原始 JTAG/cJTAG 共用调试引脚。在这两种板型上，切换前须先关闭或释放原接口。SPI 和调试使用独立资源的板型可以同时保持两个接口打开。

GPIO 也按板级资源仲裁。对于复用资源，已有占用方保持配置，后申请方得到 `RESOURCE_CONFLICT`。此规则双向生效，包含 SPI 打开时占用的配置脚。独立 GPIO 可以与其他通道共存，前提是该板型的定时器和中断资源也满足并行要求。无法满足采样时限时拒绝启动新操作，返回 `BUSY`。已接受任务的查询与取消必须保持可用。GPIO 命令须保留无关的 SWJ/DAP 和 SPI 会话状态。

引脚只从板级白名单枚举，最多 32 个实例。每个实例恰有一个 `line_id`，其值等于实例号。引脚位图的 bit *n* 对应 `line_id=n`。同一板型和硬件版本上的 ID 对应同一个针脚。线协议统一使用**物理电平** `0=低、1=高`，边沿以物理电平为准。上位机夹具配置负责将 `USER_KEY`、`PWR_EN` 等用途映射到实际针脚，并转换有效极性。额定 I/O 电压来自板级能力，电源状态应通过夹具反馈信号验证。

## 编码与命令

字段按列出顺序紧密排列，多字节值为小端，无对齐填充。`zero` 字段和未定义标志位均填零。沿用非零 USB 帧 `tag` 和既有帧头状态码。每条请求返回一条普通 `RESP`。探针缓存结果供主机分页拉取。

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x01 GET_CAPS` | 空 | `line_mask:u32, max_steps:u16, edge_slots:u16, max_run_us:u32, max_lease_ms:u32, min_pulse_us:u32, min_edge_pulse_us:u32, instance_mask:u32` |
| `0x02 GET_PIN` | 空 | `Line` |
| `0x03 ACQUIRE` | `lease_id:u32, lease_ms:u32, mode:u8, bias:u8, initial:u8, zero:u8` | `lease_id:u32, granted_mask:u32, now_tick:u64, expires_tick:u64` |
| `0x04 RENEW` | `lease_id:u32, requested_expires_tick:u64` | `now_tick:u64, expires_tick:u64` |
| `0x05 RELEASE` | `lease_id:u32` | `cleanup_status:u8, zero:u8[3], unconfirmed_mask:u32` |
| `0x06 READ` | `lease_id:u32, mask:u32` | `tick:u64, output_mask:u32, output_high:u32, sampled_mask:u32, sampled_high:u32` |
| `0x10 RUN` | `lease_id:u32, op_id:u32, timeout_us:u32, rising_mask:u32, falling_mask:u32, debounce_us:u32, count:u16, zero:u16, Step[count]` | `op_id:u32` |
| `0x11 GET_RESULT` | `op_id:u32, kind:u8, zero:u8, cursor:u16, max_records:u16, zero:u16` | 56 B `ResultHeader` 后接 `count` 条记录 |
| `0x12 CANCEL` | `op_id:u32` | 空 |

- `max_steps` 为单个 `RUN` 的步数上限，且须满足 `28 + 20 × max_steps ≤ GET_LIMITS.req_max`。`edge_slots` 为单次运行可留存的边沿条数，`0` 表示该板型无边沿采集。`min_pulse_us` 为最小可请求输出脉宽，`0` 表示不支持定时脉冲。`min_edge_pulse_us` 为当前板型已验证可捕获的最短脉宽，`0` 表示尚无已验证的下限。高负载下的计时误差和可持续边沿速率随板型验收公布。
- `instance_mask` 的 bit *n* 表示逻辑实例 *n* 可用。每个实例的 `line_mask` 只置同编号的一位。帧头中的未实现实例返回 `UNAVAILABLE`。
- `GET_PIN` 返回该实例的唯一引脚描述。
- `READ` 的 `mask` 须非零且为租约的子集。`output_*` 表示请求的输出状态，`sampled_*` 表示实际针脚采样。每个 `*_high` 中对应 `*_mask` 之外的位为零。一次批量采样用首路的采样时刻作为 `tick`。
- `*_tick` 均使用 `HELLO.timebase_hz` 对应的探针单调时钟。微秒、毫秒参数换算为时钟 tick 时向上取整。MCP 可用同次操作 ID 关联 GPIO、UART 和 RTT 结果。只有已知时钟映射的数据可用于精确跨通道排序。

### 引脚描述和租约

`Line` 由 16 B 固定前缀和两个字符串组成。

```text
id:u8, caps:u8, release_mode:u8, release_bias:u8,
release_level:u8, atomic_group:u8, io_domain:u8, shared_mask:u8,
nominal_mv:u16, min_mv:u16, max_mv:u16, name_len:u8, connector_len:u8,
name:u8[name_len], connector:u8[connector_len]
```

- `caps` 的 bit 0–7 依次是输入、推挽、开漏、上拉、下拉、输出针脚回读、边沿采集、硬件边沿时间戳。输出无法回读的引脚仍可返回请求的输出状态。
- `release_mode`、`release_bias`、`release_level` 按 `ACQUIRE` 的引脚配置字段编码，表示板级定义的释放状态。v1.1 的单引脚实例将 `atomic_group` 填零。`io_domain` 标识板内电压域，`0` 表示未指定。`nominal_mv` 为板级额定 I/O 电压，`min_mv/max_mv` 为支持的 I/O 电平档位范围，各值未知时填零。
- `shared_mask` 的 bit 0–3 依次表示与 SPI、调试传输、CDC、板级复位共享资源。`name` 和 `connector` 为 ASCII，长度各为 0–31 B，不含 NUL。`name` 须非空且在同一板型中唯一。`connector` 示例为 `J3.11`。

引脚配置由 `mode`、`bias` 和 `initial` 组成。模式 `0` 为输入、`1` 为推挽、`2` 为开漏。偏置 `0` 为无内部上下拉、`1` 为上拉、`2` 为下拉。输入的 `initial=0`。推挽的 `initial` 是物理电平，开漏的 `0` 表示拉低，`1` 表示释放。释放后能否读到高电平取决于线路实际状态。

- 每个 GPIO 实例在一个 USB 会话代际内各持有一个租约。主机为 `ACQUIRE` 分配非零、递增的 `lease_id`。帧头的逻辑实例号指定物理引脚。`lease_ms` 范围为 1 至 `max_lease_ms`。探针先校验模式和租用时限，再取得资源并配置引脚。切换输出时先写初始值，再启用输出驱动。
- 同一生效租约的相同 `ACQUIRE` 请求返回当前租约时刻，避免重复配置或延长租期。同 ID 但 Body 不同回 `INVALID_ARGUMENT`。已有租约时，新 ID 申请返回 `BUSY`。已关闭的 ID 返回 `INVALID_STATE`。已开始配置后发生 I/O 故障也消耗该 ID。探针恢复全部受影响引脚，回 `IO_FAULT`，Body 为 `cleanup_status:u8, zero:u8[3], unconfirmed_mask:u32`。同一失败请求在下一次取得租约前可查回这份错误应答。
- `RENEW` 请求绝对到期 tick，上限为当前时刻加 `max_lease_ms`。同一有效租约的目标到期时间早于或等于当前到期时间时返回当前值。续租无法复活已过期的租约。
- `RELEASE` 对最近一次已释放的 `lease_id` 返回原释放结果。任务运行中返回 `BUSY`，主机先 `CANCEL` 并查询完成状态。释放、任务失败、取消、租约到期和会话重置统一恢复板级定义的状态。固件须独立推进取消、到期和恢复，即使主机停止回读。恢复失败时置相应 `unconfirmed_mask` 位，相关引脚在后端确认恢复前保留占用。任务失败引起的自动释放同样保存释放结果，可用 `RELEASE` 查询。

### 定时序列

每个租约同时接受一个 `RUN`。所有读写和监听的引脚必须属于该租约。`RUN` 校验静态参数和能力后立即回 `op_id`。总超时从接受任务开始计，范围为 1 至 `max_run_us`，且截止点须在当前租期内。`count` 范围为 1 至 `max_steps`。每步按 0 起始的索引依序执行。延时和等待期间让出前台调度，边沿中断只记录采集所需信息。任务到达截止点后停止普通步骤并进入恢复。前一步失败后，剩余普通步骤同样跳过并恢复租约内引脚。成功后租约继续生效。仅采集一段时间的边沿可提交单步 `DELAY`。

`Step` 固定 20 B。

```text
kind:u8, zero:u8[3], mask:u32, value:u32, arg:u32, timeout_us:u32
```

| kind | 操作 | 字段约定 |
|---|---|---|
| `0x01 SET` | 设置电平 | `mask` 选择本实例引脚，`value` 为目标电平位图。开漏高位表示释放。`arg=timeout_us=0`。 |
| `0x02 SAMPLE` | 采样电平 | `mask` 选择本实例引脚。`value=arg=timeout_us=0`。 |
| `0x03 DELAY` | 等待固定时间 | `arg` 是正数微秒。`mask=value=timeout_us=0`。 |
| `0x04 PULSE` | 驱动后恢复 | `mask` 选择输出，`value` 为目标电平位图。`arg` 是正数脉宽，从设置输出完成时起算，达到时恢复该步之前的输出请求值。`timeout_us=0`。 |
| `0x05 WAIT_LEVEL` | 等待稳定电平 | `mask` 选择输入，所有引脚均须达到 `value`。同时满足并持续 `arg` 微秒即成功，`arg=0` 时可立即匹配。 |
| `0x06 WAIT_EDGE` | 等待新边沿 | `mask` 恰选一路已布防输入。`value=1` 选上升沿，`2` 选下降沿，`3` 选其中任意一个。`arg` 选时间起点。 |

除 `DELAY` 外，每步的 `mask` 须非零。值为位图时，`mask` 外的位须为零。两个 `WAIT` 的 `timeout_us` 须非零，从该步开始，与全局超时取最早截止点。可等待的脉冲宽度和输入采样精度受板级能力约束。若 `PULSE` 的请求宽度小于板级下限，整个序列在开始前拒绝。

两个布防掩码均为空时，`debounce_us` 填零且跳过布防。其余情况，探针在首个步骤前为 `rising_mask | falling_mask` 中支持边沿采集的输入完成布防，记录基线电平与 `armed_tick`。布防边界之前的历史事件清空。去抖从基线电平开始，新电平维持 `debounce_us` 后才更新确认电平。按布防掩码记录相应方向，时间戳使用新电平开始的时刻。候选在确认前返回原电平时丢弃。`debounce_us=0` 时立即处理。收到超过记录区容量的事件时，保留已有记录，终止任务并回 `OVERFLOW`。缓冲区未溢出也须遵守板级最小脉宽和速率限制。

`WAIT_EDGE.arg=0` 从布防开始，`1..当前步骤索引` 引用更早步骤的起始时刻（编号为该步索引加一），`0xFFFFFFFF` 只接受当前等待步骤开始后的边沿。历史边沿仍可在等待开始时匹配。探针按记录顺序取符合条件的首个边沿，其序号须大于本次运行已由 `WAIT_EDGE` 匹配过的最大序号。已为该步选定的方向须包含在对应的布防掩码中。等待电平可直接匹配当前状态，等待边沿须有新的采集记录。

### 回执、分页与错误

`ResultHeader` 固定 56 B。

```text
op_id:u32, state:u8, primary:u8, cleanup:u8, flags:u8,
failed_step:u16, completed:u16, lease_id:u32,
started_tick:u64, ended_tick:u64, armed_tick:u64,
baseline_valid:u32, baseline_high:u32,
step_records:u16, edge_records:u16, next_cursor:u16, count:u16
```

- `state=0` 为已接受，`1` 为执行或恢复中，`2` 为已结束。`started_tick` 从开始布防或执行起记录，`ended_tick` 在恢复结束后记录。未发生的时刻填零。`flags` 的 bit 0–2 为已布防、边沿缓冲溢出、已尝试恢复。基线的有效范围来自所监听的输入。到达终态前 `primary`、`cleanup` 填零，`failed_step=0xFFFF`。终态使用公共状态码，`failed_step` 为失败所在步骤的索引，无法归因到某一步时填 `0xFFFF`。`completed` 为成功完成的步骤数。
- `kind=0` 每条返回 32 B 步骤记录 `index:u16, status:u8, zero:u8, start_tick:u64, end_tick:u64, sampled_mask:u32, sampled_high:u32, edge_seq:u32`。每个已结束的步骤产生一条记录。采样字段由 `SAMPLE` 或 `WAIT_LEVEL` 填写，超时时保留最后一次有效采样。成功的 `WAIT_EDGE` 返回匹配的 `edge_seq`，其他情况其值为零。脉冲的起止 tick 为探针动作时刻，针脚脉宽可用外部采集验证。
- `kind=1` 每条返回 16 B 边沿 `seq:u32, line_id:u8, level:u8, zero:u16, tick:u64`。`seq` 从 1 开始，按写入顺序递增。`level` 为边沿后的电平。`tick` 来自该线公布的硬件捕获或软件采集时基。只记录开始布防至任务结束或开始恢复的事件。
- `cursor` 是所选记录类型从零开始的索引。`max_records=0` 仅查询摘要。`next_cursor=cursor+count`。结果头的计数与记录取同一次快照。记录尚未产生时可稍后用同一游标查询。游标超过当前已记录条数时回 `INVALID_ARGUMENT`。
- `RUN` 的 `op_id` 由主机分配，同一实例和 USB 会话代际内非零且严格递增。探针保留当前或最近一次接受的序列及回执，直到接受下一序列或更换会话代际。相同 ID 且 Body 完全相同的重试返回原 ACK，无论任务运行中、结束或租约已释放。相同 ID 但 Body 不同回 `INVALID_ARGUMENT`。更早的 ID 回 `INVALID_STATE`。`GET_RESULT`、`CANCEL` 查不到该 ID 时回 `UNAVAILABLE`。`CANCEL` 匹配已结束的任务时返回成功。对未完成的任务仅确认收到停止请求，最终状态以回执为准。
- 帧头状态表示该请求是否成功执行。参数、长度、资源、会话校验采用公共状态码。GPIO 取得引脚时的 `RESOURCE_CONFLICT` Body 为 `owner_tunnel:u8, owner_instance:u8, conflicting_mask:u32`。回执记录本实例引脚的占用方及对应引脚位。无隧道对应的板载资源使用 `owner_tunnel=0xFF, owner_instance=0`。现有隧道继续使用各自的冲突应答格式。生命期或并行条件暂时不满足时可回 `BUSY`。
- 已接受的任务用回执内的 `primary/cleanup` 表示超时、取消、I/O 故障等执行结果，主机只有在终态且两个状态均为 `OK` 时才将任务标记为成功。会话代际变更后原回执不可用，主机先核对夹具状态，再决定是否重做动作。

## 报文示例

空 Body 的 `GET_CAPS` 请求（`tag=1`）。

```text
12 00 01 00 00 00 01 00
```

以下报文查询实例 1 的能力，帧头最后一字节为逻辑实例号。

```text
12 00 02 00 00 00 01 01
```

## EVK 实现

| 逻辑实例与 line_id | 引脚 | HPM5300EVK | HPM5301EVK Lite | 用途 |
|---|---|---|---|---|
| 0 | PA27 | P1.23 | J3.23 | 输入、推挽、开漏 |
| 1 | PA28 | P1.21 | J3.21 | 输入、推挽、开漏 |

两个实例可以在同一 USB 连接下分别租用和运行。两路租约与操作编号各自独立，释放、取消或到期只恢复对应引脚。PA31 继续由 SPI0 的 `CONFIG_IO` 管理。释放状态为输入，关闭内部上下拉。机器计时器总是安排下一次租约到期，GPIO 边沿中断按针脚分发给相应实例。两实例共享前台调度，两条使用同一个 SPI 实例的序列互斥。GPIO 租约和严格周期采样互斥。

EVK 的输出定时由前台状态机执行，最短请求脉宽为 100 µs。边沿由 GPIO 中断取软件时间戳，支持每次运行 64 条记录。可保证捕获的最窄脉冲和抖动上界仍待用外部信号测量。EVK 的 RUN_IO 支持 DELAY_TICKS 和指定 SPI 实例的 SPI_TX，单步 SPI 线路时间上限为 1 ms，单次申请可预装 1024 B。GET_IO_CAPS 公布实际步骤位图。超出探针能力的硬件同步请求返回 UNAVAILABLE。

MCP 工具 `probex_gpio` 的 `capabilities` 返回 `instances`。用 `open` 指定 `instance` 和 `mode`，获得该引脚的 `gpio_session`。用同一探针打开另一实例时复用 USB 会话。`run` 中的 `set`、`pulse`、`wait_level` 使用单个物理 `level`。后续用 `result` 查询，再用 `close` 释放该实例。`open` 可带 `spi_hz` 和 `spi_instance`，供后续 `spi_tx` 使用。

## 上位机与实板验收

MCP 和 CLI 可共享同一个 GPIO 客户端。MCP 枚举逻辑实例，按会话句柄运行任务，按操作 ID 查询和取消。主机负责极性转换和夹具版本校验，探针负责输出时序、资源仲裁、采集和失联后的租约到期处理。

首批实现为 HPM5300EVK 和 HPM5301EVK Lite。边沿最小脉宽、输出偏差及并行时序按板型验收。验收包括按键响应、启动条件切换、丢回包查原回执、租约到期和拔插恢复。用逻辑分析仪测输出毛刺、脉宽及抖动、成组切换偏差、可捕获最短脉宽和边沿溢出。对每个板型验证 SPI 与各调试接口的共享资源冲突或独立资源并行，并测独立 GPIO 与 CDC、调试、周期采样的并行组合。测试结果决定各板型公布的能力和时限。

## GPIO 与 SPI 有序执行扩展

主机把需要严格排序的 GPIO、定时和 SPI 操作一次提交给探针。探针先解析整批步骤，检查引脚租约、SPI 配置、时限、数据长度及资源组合，再生成板级执行计划。线上步骤使用引脚 ID、数据偏移和时序参数。DMA 描述符、寄存器地址、触发路由和缓冲区由探针配置。

### 线格式

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x07 GET_IO_CAPS` | 空 | `step_mask:u32, max_inline_tx:u16, caps:u8, zero:u8` |
| `0x13 RUN_IO` | 与 `RUN` 相同，末尾的 `zero:u16` 改为 `flags:u16`，在 `Step[count]` 后追加 `tx_data[]` | `op_id:u32` |

- `GET_IO_CAPS` 返回成功即表示支持 `RUN_IO`。`step_mask` 的 bit `kind-1` 对应支持的步骤。`max_inline_tx` 是探针可保持到任务结束的最大 TX 数据量。实际可用空间同时受 `28 + 20 × count + tx_len ≤ GET_LIMITS.req_max` 限制。`caps` 的 bit 0 表示支持 `REQUIRE_HW`。
- 序列可用 `0x01–0x06` 的现有步骤及下表新增步骤。各字段沿用原有小端序和 20 B 大小。数值量纲以步骤定义为准。扩展沿用 `RUN` 的超时、取消、租约恢复和回执。两条提交命令共用同一会话代际下递增的 `op_id`。重试匹配同时比较 Opcode 与完整 Body。
- `flags` 的 bit 0 为 `REQUIRE_HW`。bit 8–10 为 `SPI_TX` 使用的逻辑 SPI 实例，未填写时为实例 0。实例字段只在序列含 `SPI_TX` 时可非零。置位 `REQUIRE_HW` 时，`PULSE` 的两端、`DELAY_TICKS` 的结束及该间隔后的首个物理动作、带 `START_BY` 的动作起点须有板级已验证的硬件执行路径。路径缺失时整批返回 `UNAVAILABLE`。路径存在但资源忙时返回 `BUSY`。未置位时可用硬件段和短前台步骤组合执行，所有步骤仍须遵守已接受的时序约束。

| kind | 功能 | 20 B 步骤字段 |
|---|---|---|
| `0x07 DELAY_TICKS` | 等待精细间隔 | `mask=value=timeout_us=0`。`arg` 为正数 tick，从前一步结束起算。作为首步时从任务开始执行时起算。 |
| `0x08 SPI_TX` | 发送预装数据 | `mask` 仅含 SPI `BEGIN=1` 和 `END=2` 标志。`value` 为 `tx_data` 的字节偏移，`arg` 为长度。`timeout_us` 为该步的时限，`0` 继承任务时限。 |
| `0x09 START_BY` | 限定下一物理输出的最晚开始时间 | `mask=timeout_us=0`。`value=0` 引用本次任务最近一次匹配的边沿，其他值引用已完成步骤的编号（索引加一），取该步结束 tick。`arg` 是从引用时刻起算的正数 tick。下一步须为 `SET`、`PULSE` 或非空 `SPI_TX`。 |

模拟采集、波形输出和 PWM 可用预先布防的路由联动。可选步骤 `0x0A FIRE_ROUTE` 的格式与资源约束见 [ADC、DAC 与 PWM 触发协议](ProbeX-Analog-PWM-Protocol.md#与-run_io-联动)。

序列按步骤完成顺序推进。GPIO 写完成后才开始计算 D/C 建立时间。精细间隔按不短于请求值执行，误差取决于板级计时和执行路径。非空 `SPI_TX` 在 SPI 移出最后一位后才完成，DMA 完成事件只表明搬运阶段结束。`START_BY` 以 GPIO 输出提交或 SPI 首个 SCK 为动作起点。探针须在不可再撤销动作前判断是否能满足期限。无法满足时停止在该输出步骤并记录 `TIMEOUT`，动作起始时刻标记为无效。若后端无法在启动前约束所请求的起点时限，整批返回 `UNAVAILABLE`。最近边沿引用必须有更早的 `WAIT_EDGE`，该步未匹配则后续动作也不会执行。

包含 `SPI_TX` 的任务须持有同一 USB 会话内已打开的 SPI。探针在接受任务时锁定本次 SPI 配置及引用的 GPIO。整个任务从片选无效开始并以片选无效结束。`BEGIN` 要求当前片选无效，数据发送和 `END` 要求片选已有效或由同一步的 `BEGIN` 建立。允许片选保持期间执行 GPIO 或定时步骤。零长度仅用于单独的片选转换，要求 `value=0` 且恰有一项标志。数据范围须满足 `value ≤ tx_len` 且 `arg ≤ tx_len - value`。已接受的数据保留至 DMA 停止。执行中冲突的 SPI 或 GPIO 命令返回 `BUSY`。取消或超时时，先阻断新触发，再停止本任务的 DMA 和 SPI 并释放片选，最后恢复 GPIO 并生成回执。

`RUN_IO` 的 `GET_RESULT(kind=2)` 返回与 `kind=0` 同一索引顺序的 32 B 执行记录。原有结果头及分页规则适用，记录总数使用 `step_records`。普通 `RUN` 的回执请求 `kind=2` 时返回 `INVALID_ARGUMENT`。

```text
index:u16, engine:u8, flags:u8, confirmed_tx:u32,
deadline_tick:u64, start_tick:u64, end_tick:u64
```

`engine` 为 `0` 前台执行、`1` 硬件执行、`2` 两者组合。`flags` 的 bit 0–2 表示三个 tick 字段分别有效，bit 3 表示起始 tick 为硬件捕获，bit 4 表示结束 tick 为硬件捕获，bit 5 表示 SPI 可能有未确认的部分发送。未开始步骤的 `engine=0` 且起止有效位清零。未使用字段清零。`confirmed_tx` 报告探针能确认已在线上完成的字节数。由软件估计的起止时刻使用实板公布的误差。无法确认的时刻清除对应有效位。

### HPM 板级执行

- **定时 GPIO** 可用 GPTMR 比较、重载或输入事件，经 DMAMUX 触发 HDMA 写 GPIO。面板 TE 若接在可用的 TRGM 输入，可将其路由至 GPTMR 或 DMA 请求。选择 DMA 可访问的 GPIO 寄存器地址并验证实际接插件路由。任意 GPIO 能做边沿中断，不代表该针脚具备上述硬件路由。 [HPM SDK 定时器触发 DMA 示例](https://hpm-sdk.readthedocs.io/en/v1.10.0/samples/drivers/dma/dma_use_gptmr_event_transfer/README_en.html) · [HPM5301 触发路由](https://hpm-sdk.readthedocs.io/en/v1.10.0/_static/api_doc/html/HPM5300_2HPM5301_2hpm__trgmmux__src_8h_source.html)
- **SPI 分段** 在兼容的 SPI 握手阶段用 HDMA 链式描述符装载控制和数据。SDK 有 `TRANSCTRL → CMD → DATA` 的链式实现。D/C 翻转和片选释放以 SPI 线上完成为准。跨 IP 的完成事件要核对芯片实际路由。无法直接硬件联动时，允许短前台步骤推进，并在未达成硬件时限能力前保留软件或组合执行报告。 [HPM SDK SPI 链式实现](https://github.com/hpmicro/hpm_sdk/blob/main/components/spi/hpm_spi.c) · [ProbeX SPI 完成判断](../boards/common/spi0_dma.c#L203)
- **资源与验收** 按板型分配 DMA 通道、定时器、TRGM 路由及缓冲区。当前 EVK 的 CDC 和 SPI 已占用各自的 HDMA 通道，周期采样也有定时器和服务时限。取消只回收本任务占用的通道。分别在空载和 CDC/采样负载下测 GPIO 边沿间隔、TE 至首个 SCK 的延迟、SPI 末位至 D/C 与 CS# 的间隔，并验证超时时无后续输出。按实测组合决定可公布的硬件执行能力。 [EVK 的 CDC 通道分配](../boards/common/board_pins_evk.h#L29) · [周期采样定时器](../boards/common/jtag_paced.c#L52)

## SPI 与 GPIO 联用

SPI 屏是组合验收场景。SPI 控制 `SCK`、`MOSI`、可选的 `MISO` 和 `CS#`。同一 USB 会话持有独立 GPIO 租约，控制 `D/C`、`RESET#`、可选的 `BL_EN`，通过输入捕获屏的 `TE`。背光由外部驱动电路供电。夹具配置记录面板的 I/O 电压、信号极性、复位时序、D/C 建立与保持时间以及 TE 模式。允许组合的 HPM 板型须确认独立可用的引脚。当前 EVK 的 SPI0 打开时还会占用 FPGA 配置脚 `PA31/PB11`，应计入仲裁。 [SPI 屏接口说明](https://docs.espressif.com/projects/esp-iot-solution/en/latest/display/lcd/lcd_guide.html) · [SPI 配置脚](ProbeX-Protocol.md#spi-通道tunnel-0x11)

### 初始化与普通更新

上位机通过 GPIO 序列完成复位和背光控制，按面板时序切换 D/C 并通过 SPI 命令发送初始化、窗口地址和像素数据。面板允许在片选期间暂停 SCK 时，可用 SPI 的 `BEGIN` 和 `END` 保持片选跨越数据分段，并在前一段 SPI 完成后切换 D/C。GPIO 写入成功后才能提交下一段 SPI。数据传输仍使用 SPI 隧道的 DMA 和主机分块队列，USB 往返及分段间停钟计入普通更新耗时。

### TE 同步更新

GPIO/PIN v1.1 的序列只引用一个 GPIO 实例。面板的 D/C 与 TE 使用各自的 GPIO 实例和租约。可以先启动 TE 输入实例的边沿任务，再依据它的终态触发 D/C 实例的 SPI 更新。硬件级 TE 到首个 SCK 的期限需要已验证的跨实例硬件触发路径，当前能力表保留此扩展。
