# ProbeX ADC、DAC 与 PWM 隧道 v1.0 草案

拟分配 ADC `0x13`、DAC `0x14`、PWM `0x15`。三条隧道通过 `ENUM_TUNNELS` 独立发现，沿用 ProbeX V2.0 普通请求及响应。实例为 0，输入、输出和分组编号放在 Body 内。多字节字段为小端，按表中顺序紧密排列，保留字段填零。 [公共帧与状态码](ProbeX-Protocol.md#52-应用层帧格式与状态码)

## 共用操作与触发

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x04 ARM` | `job_id:u32, timeout_ms:u32` | `job_id:u32` |
| `0x05 STOP` | `job_id:u32` | 空 |
| `0x06 GET_STATUS` | `job_id:u32` | `job_id:u32, state:u8, primary:u8, cleanup:u8, flags:u8, completed:u64, start_tick:u64, end_tick:u64` |
| `0x07 GET_ROUTES` | 空 | `count:u8, zero:u8[3], Route[count]` |

- 每条隧道同时保留一项已配置或在运行的任务，任务 ID 在同一 USB 会话代际、同一隧道内递增且非零。`CONFIG` 校验并保存数据和参数。`ARM` 取得板级资源并接受任务，随后由本地调度或硬件触发。重复提交同一 ID 且内容一致的 `CONFIG` 或 `ARM` 返回已有结果。同 ID 内容不同回 `INVALID_ARGUMENT`。已被替换的旧 ID 返回 `INVALID_STATE`。已接受的任务仍在执行或释放资源时，新任务回 `BUSY`。
- `timeout_ms` 从首次 `ARM` 被接受起算，范围为 1 至设备公布的 `max_arm_ms`，覆盖等待与执行。任务结束前重复 `ARM` 沿用原截止点。达到截止点、主动停止、USB 会话重置或硬件出错时，停止本任务触发和 DMA，再恢复板级定义的输出状态并释放资源。
- `state` 的 0–4 依次表示已配置、已布防、运行中、清理中、已结束。`primary` 和 `cleanup` 用公共状态码，终态前填零。`flags` 的 bit 0、1 分别表示起始和结束 tick 有效，bit 2 表示起始 tick 来自硬件捕获。时间戳统一换算到 `HELLO.timebase_hz`。终止操作若来不及确认输出状态，通过 `cleanup` 报告并保留对应资源的占用。`STOP` 确认已接受停止请求，重复停止已结束的同一任务返回成功。探针保留终态及未被确认的数据，直到同一隧道接受下一任务或更换会话代际。
- 引脚、模拟通道、定时器、触发路由、DMA、参考电压和探针自身监测路径由板级仲裁。已有占用发生冲突时返回 `RESOURCE_CONFLICT`。无法满足并行时限时返回 `BUSY`。ADC 资源不得影响探针的 VTref 监测，PWM 资源须避开探针自身电源或采样定时器。

`Route=[route_id:u8, source_tunnel:u8, source_id:u8, event:u8, flags:u8, zero:u8[3]]`。路由 ID 1–31 由板型公布，同一板型的各隧道共用该编号空间。ID 0 表示 `ARM` 后本地启动，省略于列表。事件编号 0 为 `RUN_IO` 的触发，1/2 为 GPIO 上升/下降沿，3/4 为 PWM 周期起点/比较点。GPIO 的 `source_id` 为物理输入线 ID，PWM 的 `source_id` 为计数器组 ID，`RUN_IO` 事件的来源为 GPIO 隧道且 `source_id=0`。`flags` bit 0 表示板级已验证的硬件路由，bit 1 表示 ADC 可依据每个事件采一组。列表只公布本隧道可用的路由。任务接受布防完成后的新事件。

### 与 RUN_IO 联动

`RUN_IO` 拟新增步骤 `0x0A FIRE_ROUTE`，沿用 20 B 步骤格式。`mask=arg=timeout_us=0`，`value` 为已验证可由 `RUN_IO` 触发的路由 ID。主机先给 ADC、DAC 或 PWM 配置并布防同一路由，再用 GPIO/SPI 时序发出一次触发。探针在校验时绑定同一 USB 会话代际下已布防的接收任务，至少须匹配一项。同一个 `RUN_IO` 对同一路由可触发一次。序列占用该路由时，新的接收者布防返回 `BUSY`。触发前若任一已绑定任务失效，停止此序列并返回 `INVALID_STATE`。以该步骤为起点的硬件同步需要各接收端均公布对应能力，`REQUIRE_HW` 下路径不满足就拒绝任务。接收任务的完成结果仍通过各自的 `GET_STATUS` 查询。

## ADC（`0x13`）

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x01 GET_CAPS` | 空 | `input_mask:u32, max_group_hz:u32, max_buffered_groups:u32, max_arm_ms:u32, caps:u32` |
| `0x02 GET_INPUT` | `id:u8` | `AnalogLine` |
| `0x03 CONFIG` | `job_id:u32, input_mask:u32, requested_group_hz:u32, groups:u32, route:u8, mode:u8, avg_log2:u8, zero:u8` | `clock_hz:u32, period_counts:u32, group_bytes:u16, zero:u16` |
| `0x10 READ_GROUPS` | `job_id:u32, first:u64, ack_before:u64, max_groups:u16, zero:u16` | `job_id:u32, first:u64, produced:u64, count:u16, group_bytes:u16, Group[count]` |

`AnalogLine=[id:u8, bits:u8, flags:u8, label_len:u8, min_uv:i32, max_uv:i32, gain_num:i32, gain_den:u32, offset_uv:i32, name:u8[label_len]]`。v1 使用 1–16 位无符号码，`label_len` 范围 1–31，名称为 ASCII。电压范围为板级公布的外部接口范围。若 `flags` bit 0 置位，验证过的电压换算为 `round(raw × gain_num / gain_den) + offset_uv`，`gain_den` 非零。其余情况以原始码为准，换算字段清零。`GET_CAPS.caps` bit 0 为支持持续采集，bit 1 为支持每次外部事件采一组，bit 2 为支持多路扫描。

- `input_mask` 非零。`mode=0` 以配置周期采样，`route` 可启动采样时钟。单次读取用 `groups=1, requested_group_hz=0`。`mode=1` 每个路由事件采一组，要求 `route≠0, requested_group_hz=0` 且路由支持该模式，响应的 `clock_hz/period_counts` 为零。周期采样的实际组频率为 `clock_hz / period_counts`。`groups=0` 请求持续采集，在截止点、缓冲耗尽或停止请求到达时结束。`avg_log2` 表示每通道平均的转换次数为 `2^avg_log2`，不支持的组合在配置时拒绝。
- 每组为 `tick:u64, flags:u8, zero:u8, raw:u16[bit_count(input_mask)]`，按输入 ID 递增排列。`tick` 为组的转换触发时刻，`flags` bit 0 表示 tick 有效，bit 1 表示该时刻为硬件捕获或由已验证的硬件定时器推得，bit 2 表示该组有输入达到量程边界。多路扫描需公布实际通道间偏差。 `GET_STATUS.completed` 是已入缓冲的组数。
- 组序号从 0 开始。一次读取只回完整组，受协商载荷和 `max_groups` 限制，当前尚无数据时 `count=0`。`max_groups=0` 表示只确认已读数据。`ack_before` 释放小于该序号的组，并且不得超过 `first` 或探针已返回的最大尾游标。重复确认无额外效果。`first` 小于已释放游标或大于 `produced` 时返回 `INVALID_ARGUMENT`。
- 使用硬件定时和 DMA，把完整组发布给主机。缓冲满后停采并以 `OVERFLOW` 结束，同时保留已采数据。主机读回速率和 DMA 可持续采样率分别验证。

## DAC（`0x14`）

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x01 GET_CAPS` | 空 | `output_mask:u32, max_inline_points:u16, zero:u16, max_update_hz:u32, max_arm_ms:u32, caps:u32` |
| `0x02 GET_OUTPUT` | `id:u8` | `idle_mode:u8, zero:u8, idle_code:u16, AnalogLine` |
| `0x03 CONFIG` | `job_id:u32, output:u8, route:u8, count:u16, requested_update_hz:u32, repeats:u32, codes:u16[count]` | `clock_hz:u32, period_counts:u32` |

- `idle_mode=0` 表示板级禁用输出，`idle_code=0`。`idle_mode=1` 表示恢复板级定义的 `idle_code`。`AnalogLine` 描述可输出的范围和经验证的码值换算。`GET_CAPS.caps` bit 0 表示支持定时波形。固件先校验整段码值和缓冲容量，再接受任务。
- `requested_update_hz=0, count=1, repeats=1` 为静态输出，触发后保持到停止或到期。其他情况为预装的有限波形，要求 `requested_update_hz`、`count`、`repeats` 均非零，完成后恢复输出。`clock_hz / period_counts` 为实际更新频率，静态输出响应两值为零。`GET_STATUS.completed` 表示已确认提交到 DAC 输出级的更新数。需要验证电压或建立时间时，可将输出接入经校准的 ADC 通道采测。

## PWM（`0x15`）

| Opcode | 请求 Body | 成功响应 Body |
|---|---|---|
| `0x01 GET_CAPS` | 空 | `output_mask:u32, max_period_hz:u32, max_arm_ms:u32, caps:u32` |
| `0x02 GET_OUTPUT` | `id:u8` | `id:u8, group:u8, idle:u8, label_len:u8, name:u8[label_len]` |
| `0x03 CONFIG` | `job_id:u32, group:u8, route:u8, count:u8, zero:u8, requested_period_hz:u32, cycles:u32, sample_phase_ppm:u32, Line[count]` | `clock_hz:u32, period_counts:u32, sample_phase_counts:u32, Actual[count]` |
| `0x10 UPDATE` | `job_id:u32, update_id:u32, count:u8, zero:u8[3], Line[count]` | `update_id:u32` |
| `0x11 GET_UPDATE` | `job_id:u32, update_id:u32` | `state:u8, status:u8, count:u8, zero:u8, applied_tick:u64, Actual[count]` |

- `GET_OUTPUT.idle` 的 0/1/2 分别表示低、高和高阻。`name` 为 1–31 B ASCII。`Line=[id:u8, polarity:u8, zero:u16, duty_ppm:u32, phase_ppm:u32]`。`polarity=0` 为高有效，1 为低有效。`duty_ppm` 范围 0–1,000,000，`phase_ppm` 范围 0–999,999，均相对于计数周期。`Actual=[id:u8, zero:u8[3], active_counts:u32, phase_counts:u32]`。首发定义同计数器组输出，配置条目 ID 唯一且同组。`cycles=0` 保持到停止或到期，正数为有限周期。`GET_STATUS.completed` 为完成的周期数。
- `caps` 的 bit 0–3 为可设相位、有限周期、周期边界成组更新、可输出采样比较事件。`sample_phase_ppm=0xFFFFFFFF` 关闭比较事件，其他值选择周期内采样点，配置响应给出计数值。关闭时响应 `sample_phase_counts=0xFFFFFFFF`。应验证 0%/100% 占空比的静态电平与输出极性。
- `UPDATE` 修改已配置输出的占空比和相位，组配置、频率及极性沿用原值。`update_id` 在任务内递增且非零，同 ID 同内容查询原接收结果。`GET_UPDATE.state=0` 为待提交，`1` 为已结束，终态给出确认状态和实际计数。待提交或失败时 `count=0, applied_tick=0`。只允许一批待提交更新，设备在同一周期边界原子应用整批，否则返回 `UNAVAILABLE`。`CONFIG` 与 `UPDATE` 接受前均须核对其完整计数回执可放入协商响应窗。停止时取消尚未应用的更新。最近更新的回执保留至下一批更新被接受。

## 报文示例

以下是三个独立的 `CONFIG`。各隧道使用 `job_id=1`。它们分别准备 ADC 输入 0 的单次采样、DAC 输出 0 的静态码 512、PWM 组 0 的八个 1 kHz 周期（占空比 25%，采样比较点位于半周期）。输出或采样从后续 `ARM` 开始。

```text
13 00 01 00 14 00 03 00
01 00 00 00 01 00 00 00 00 00 00 00 01 00 00 00
00 00 00 00
```

```text
14 00 02 00 12 00 03 00
01 00 00 00 00 00 01 00 00 00 00 00 01 00 00 00
00 02
```

```text
15 00 03 00 20 00 03 00
01 00 00 00 00 00 01 00 E8 03 00 00 08 00 00 00
20 A1 07 00 00 00 00 00 90 D0 03 00 00 00 00 00
```

## 首批板型与验收

HPM5300EVK 是 ADC/DAC/PWM 联测候选。HPM SDK 文档列出了该板的 ADC、DAC 和 PWM 接插件，HPM5301EVK Lite 从可确认的 ADC 与定时器 PWM 开始。DAC 对外引出、输入保护、量程、输出驱动和复用关系按实际板修订版核对。测试包括 ADC 采样率及满缓冲停采、DAC 台阶和波形建立、PWM 频率及占空比偏差，并用仪器核对 PWM 比较点至 ADC 转换时刻的偏移与抖动。 [HPM5300EVK 接口](https://hpm-sdk.readthedocs.io/en/latest/boards/hpm5300evk/README_en.html) · [ADC16 DMA](https://hpm-sdk.readthedocs.io/en/latest/api_doc/group__adc16__interface.html) · [DAC 缓冲和触发](https://hpm-sdk.readthedocs.io/en/latest/api_doc/HPM5300_2ip_2hpm__dac__regs_8h_source.html)
