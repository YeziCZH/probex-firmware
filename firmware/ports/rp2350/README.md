# 用 Raspberry Pi Pico 2 做 ProbeX 调试器

Pico 2 是 ProbeX 首款 USB 全速探针。刷入固件后，一根 USB 线就能同时调试目标板和查看串口日志。用它调试 STM32F103，SWD 和 JTAG 都能跑到 30 MHz，读 SRAM 约 **1.07 MB/s**。

## 刷入固件

1. 从 [GitHub Releases](https://github.com/probex-embedded/probex-firmware/releases) 下载 **`ProbeX-Pico2-RP2350.uf2`** 和 `ProbeX-Pico2-RP2350.uf2.sha256`。在下载目录运行 `sha256sum -c ProbeX-Pico2-RP2350.uf2.sha256`。
2. 如果 Pico 2 上还有要保留的程序或数据，先备份。按住 BOOTSEL 插入 USB，再松开按键。
3. 将 UF2 拖到新出现的 RP2350 启动盘。写入完成后，Pico 2 会自动重启。电脑上出现 **ProbeX Pico 2**，序列号以 `PXP2-` 开头，就可以连目标板了。

以后更新固件也用这三个步骤。自己编译时，用[构建](#构建)生成的 `firmware/build/pico2/probex.uf2`。

## 接线

仅接 **3.3 V 逻辑**，目标板独立供电并与探针共地。没有 VTref 检测、电平转换、目标供电或过压保护。下表为 Pico 2 排针，板尾三针 SWD 口用于调试 Pico 2 自身。

| Pico 2 | 排针脚号 | 目标板 |
|---|---|---|
| GP0 / UART0 TX | 1 | RX |
| GP1 / UART0 RX | 2 | TX |
| GND | 3 | GND |
| GP2 | 4 | JTAG TDI |
| GP3 | 5 | SWDIO / JTAG TMS / cJTAG TMSC / WCH SWIO |
| GP4 | 6 | SWCLK / JTAG TCK / cJTAG TCKC / RVSWD SWCLK |
| GP5 | 7 | JTAG TDO |
| GP6 | 9 | 可选 nRESET，开漏，目标侧上拉 |

### 接 STM32 的 20 针调试口

用 SWD 时，GP3 接 7 脚，GP4 接 9 脚，GND 接 4 脚。切换到 JTAG 时保留这三根线，再把 GP2 接到 5 脚、GP5 接到 13 脚。需要硬件复位时，将 GP6 接到 15 脚。

首次连接可以先选 1 MHz。读到 STM32F103ZET6 的 SWD DPIDR `0x1BA01477` 或 JTAG-DP IDCODE `0x3BA00477` 后，再把时钟调到 30 MHz。

## STM32F103ZET6 实测

### 读写 SRAM

用 30 MHz 的 SWD 或 JTAG 读取大块内存时，单次请求从 64 B 增加到 1 KiB，吞吐量就能从约 0.46 MB/s 提高到 1 MB/s。再增加到 4 KiB，读取速度达到 1.07 MB/s。

下表按主机实际收发的有效数据计算，包含 USB 往返，单位为 MB/s。测试使用固件 `3c4825a`，暂停 STM32 后交替读写两段 SRAM，同时保持两个请求在途。每档预热 20 次，64 B 和 1 KiB 各测 500 次，4 KiB 测 300 次。

| 每次请求 | SWD 读 | SWD 写 | JTAG 读 | JTAG 写 |
|---|---:|---:|---:|---:|
| 64 B | 0.459 | 0.439 | 0.455 | 0.404 |
| 1 KiB | 1.022 | 0.835 | 1.023 | 0.830 |
| 4 KiB | 1.069 | 0.881 | 1.069 | 0.880 |

单请求 64 B 读 / 写 P99 分别为 SWD 303 / 318 µs、JTAG 298 / 309 µs。上述吞吐使用双请求，延迟单独测量。

### 连续观察五个变量

假设你想同时看一个结构体里的四个字段和另一个全局变量。把结构体的 16 B 和全局变量的 4 B 分成两个区域交给探针，主机每次就能收到完整的一组值。用 SWD 采样时，这种布局每秒能读到 3.8 万组。把五个变量都拆到不同地址，每秒读到 2.36 万组。

测试时 STM32 持续更新五个 32 位变量。探针每批回传 51 组，每组带一个时间戳和 20 B 原始数据。以下各档都跑了 5 秒，主机校验了组序、地址标记和 CRC，期间没有丢组或漏周期。

| 布局 | SWD（千组/秒） | JTAG（千组/秒） |
|---|---:|---:|
| 5 个连续字 | 44.63 | 44.63 |
| 4 个连续字 + 1 个独立字 | 38.03 | 44.63 |
| 5 个独立字，间距 64 B | 23.58 | 39.95 |

如果更关心采样间隔，建议给每批最后一组留出时间。以 4+1 为例，上表速率下的跨批间隔误差 P99 为 SWD 7.23 µs、JTAG 7.88 µs。把 SWD 调到 28.84 千组/秒、JTAG 调到 32.60 千组/秒，两者的 P99 都降到了 0.04 µs。

## 接口与时钟

SWD 只需 GP3、GP4 和 GND。PIO0 SM0 执行 SWD 与四线 JTAG，支持 Arm、RISC-V JTAG 和 Raw JTAG。两种接口均可请求 100 kHz、500 kHz、1 至 12 MHz 的整数档以及 15、20、25、30 MHz。Arm JTAG 在 25 和 30 MHz 档每位用五个 PIO 周期，其他模式和档位每位用四个 PIO 周期。JTAG 每 16 位自动收发一组，使用 FIFO 流水传输。SWD 每组最多 64 位，由 PIO 控制 SWDIO 方向，换向或组间时钟可停低。档位代表引脚时钟。Raw JTAG 每拍发送两位 TMS/TDI 并返回一位 TDO，USB 带宽和命令往返都会限制端到端吞吐量。计时基于 1 µs 硬件计时器，协议周期数由微秒换算。

cJTAG OScan1 使用 GP3、GP4 和 GND，GP2 和 GP5 保持高阻。沿用 ProbeX Lite 的长格式激活序列，以约 100 kHz 进入 OScan1。PIO1 SM0 在每个逻辑位依次发送反相 TDI 和 TMS，在第三拍之前释放 GP3 并采样 TDO。TCKC 档位与 JTAG 相同，20 MHz 及以上旁路 GP3 输入同步器。30 MHz 对应连续扫描时 10 Mbit/s 的逻辑位速率。

WCH 两种传输共用 PIO2 SM0，GP2 和 GP5 保持高阻。连接目标前先移除回环跳线，共地并确认 3.3 V 电平。

- 单线 SDI 只用 GP3，开漏输出，GP4 保持高阻。支持接口复位、41 位常规帧、33 位旁路帧及 DATA0 批量传输。100 kHz 至 10 MHz 是脉宽基准，每位占 12 个基准周期，目标拉低 SWIO 时会延长。建议先用 1 MHz。仅靠板内弱上拉时，实测接 DSLogic 后释放到 1.5 V 约需 0.8 µs，会影响高速时的位判决。高速测试建议先确认目标侧上拉和波形，必要时在 GP3 和 3V3 之间加 2.2 kΩ 上拉。
- 双线 RVSWD 使用 GP3 和 GP4。沿用公共层的 52 位短帧，另发停止时钟。支持普通及窄回复、奇偶校验、应答检查和 SDI 切换后的连接。时钟为 1 至 6、8、9、10、12、15、18、20、25、30 MHz，换向和状态阶段有额外等待。两种传输均支持 100 至 900 kHz 的 100 kHz 整数档以及 125、250、750 kHz。SDI 另支持 1 至 10 MHz 的整数档。

CDC 默认 115200 8N1，打开 DTR 接收目标日志。UART 使用前台轮询，长时间扫描可能丢字节，无硬件流控。暂未启用 SPI 和 GPIO 隧道。

## 构建

在仓库根目录执行。准备 CMake、Ninja、主机 C/C++ 编译器、Python 3 和 Arm GNU Toolchain（验证版本 13.2.Rel1）。使用 Pico SDK 与 picotool 2.2.0。SDK 可以自动下载并构建 picotool，离线时传入 `-Dpicotool_DIR=/path/to/lib/cmake/picotool`。USB 使用 CherryUSB，SDK 关于 TinyUSB 子模块缺失的提示不影响本目标。

```sh
mkdir -p firmware/build/deps
git clone --depth 1 --branch 2.2.0 https://github.com/raspberrypi/pico-sdk.git firmware/build/deps/pico-sdk
git clone https://github.com/cherry-embedded/CherryUSB.git firmware/build/deps/CherryUSB
git -C firmware/build/deps/CherryUSB checkout b6076abe8b1ebd38416ceed27b30d9533f870970
cmake -S firmware -B firmware/build/pico2 -G Ninja \
  -DPROBEX_PORT=rp2350 -DPICO_SDK_PATH="$PWD/firmware/build/deps/pico-sdk" \
  -DPROBEX_CHERRYUSB_DIR="$PWD/firmware/build/deps/CherryUSB"
cmake --build firmware/build/pico2
```

适配层使用 CherryUSB RP 驱动内部端点状态，升级前要复查复位、重复配置和 DATA0 切换。HPM SDK 内置的精简 CherryUSB 缺少此驱动。USB 使用仓库原型 VID/PID `34b7:8003`，量产前需配置获授权的标识。

## 固件实现

固件保存在 Flash，启动时通过 Pico SDK 的 `copy_to_ram` 布局将 USB、协议分发、DAP 等代码复制到 SRAM。主栈预留 16 KiB。启用 Cortex-M 原生调试和最多 32 项的只读寄存器窗口。SWD 和 JTAG 对同一 AP 的多项 32 位 MEM-AP 批处理共用 CSW 配置，逐项检查状态。SWD 只在同一批内复用相同地址的 TAR，每项都重新访问 DRW 并检查状态。带错误恢复标志的操作仍走通用路径。

Vendor IN（EP1）和 OUT（EP2）各使用两个 64 字节的 USB DPRAM 硬件缓冲区。EP1 IN 占用 CherryUSB 原有 1024 字节预留区的前 128 字节，EP2 OUT 使用接下来的 128 字节。端点中断在清除完成位之前读取缓冲区编号。CDC 和 EP0 仍由原驱动处理。构建时从 CherryUSB 生成本地中断适配文件，更新依赖时须检查预留区和中断入口。

主机可用两个不同的 tag 连续提交独立请求，再按序接收回复。USB 发送第一个应答时，固件可在第二个缓冲区构建下一帧。每次最多连续处理两帧，保留 CDC 和看门狗服务机会。双请求会增加排队时间，依赖前一项结果的操作仍应逐项等待。

## ARM 双核调度

默认启用 `PROBEX_PICO2_ARM_WORKER`。Core 0 解析请求并借出请求和回复缓冲区，通过共享 SRAM 发布一个命令后用 WFE 等待通知，USB 中断仍可收发数据。Core 1 使用独立的 16 KiB 栈和 SRAM 中的专用中断向量表，执行 ARM 隧道处理器，包括 SWD/JTAG、寄存器、运行控制、周期采样和 RTT，处理完成后用 SEV 唤醒 Core 0。USB 复位在任务执行期间通过硬件门铃通知 Core 1 释放调试引脚。空闲时的会话管理和其他隧道留在 Core 0。

每次只有一个 ARM 命令占用调试总线，定时采样的时间戳在探针上产生。RTT 与寄存器请求须等待采样批次完成，USB 可同时传输上一批结果。可用 `-DPROBEX_PICO2_ARM_WORKER=OFF` 构建单核对照版。

## 连接检查

1. 断开调试客户端，安装 PyUSB 和 libusb 后运行 `python3 firmware/tests/pico2_usb_smoke.py`。它会新建会话，检查 HELLO、64/128/129 字节请求和固件信息。拔插后重复一次。
2. 如果连接不稳定，先降到 100 kHz，再用逻辑分析仪核对 SWDIO 换向、TDO 采样与 nRESET 释放。串口单独验证时断开目标 UART，短接 GP0 和 GP1，关闭终端本地回显后测试。

断开外部目标后，运行 `python3 firmware/tests/pico2_usb_smoke.py --wch-unconnected` 核对 WCH 能力位图、全部 22 档 SDI 和 27 档 RVSWD 的无应答处理及非法频率拒绝。此测试会发送接口复位和配置写入。接真实目标后还需检查 SDI CPBR、RVSWD DMSTATUS 和 DMI 读写。

## 参考板测试

在 RP2350 上用独立的 PIO1 以 150 MS/s 采样 GP4。测量程序从 SRAM 执行。10 MHz 和 12 MHz 档分别测得 32,704 个 JTAG 上升沿，首末沿间隔分别为 490,545 和 408,787 个采样周期。通过 GP2 输入路径回采 TDI，两个档位均为零误码。SWD 输出 32 位时，首末沿间隔分别为 465 和 387 个采样周期。

SWD 板内测试在 10、12、15、20、25、30 MHz 各进行 32,768 次模拟读取和 32 位输出回采，均无错误。另测了 1 至 64 位序列、错误奇偶校验、WAIT 和 FAULT。SRAM 测试程序在接收阶段将 GP3 输出切到 PIO1 生成应答，由 PIO0 采样并检查方向状态。

SWD 在 100 kHz 至 6 MHz 档用产生 SWCLK 上升沿的同一条 PIO 指令采样，避免错过 STM32F103 的应答。Arm JTAG 在 25 和 30 MHz 档用产生 TCK 下降沿的指令采样 TDO，延长目标输出的建立时间。其余四线 JTAG 档位和 7 MHz 及以上的 SWD 在上升沿后一个 PIO 周期采样。20、25、30 MHz 档对相应输入（GP3 SWDIO 或 GP5 TDO）旁路 PIO 输入同步器，要求数据满足同步采样时序。

OScan1 仅在 TDO 拍采样。RVSWD 的普通应答与窄应答分别保持各自的低电平宽度，换向等待至少 300 ns，状态等待至少 1.5 µs。下表中的周期指状态机周期，频率仅限各自支持的档位。

| 时钟 | 每个物理时钟的 PIO 周期数 | OScan1 TDO 和 RVSWD 普通应答 | RVSWD 窄应答 |
|---|---:|---|---|
| 至 6 MHz | 4 | 上升沿 | 上升沿 |
| 高于 6 MHz 至 20 MHz | 4 | 上升沿后 1 周期 | 上升沿后 2 周期 |
| 25、30 MHz | 5 | 上升沿后 2 周期 | 上升沿后 4 周期 |

25、30 MHz 连续段在下降沿采样。RVSWD 各阶段的最后一位保持相同采样偏移并延长高电平，避免额外时钟。可在构建后运行 `python3 firmware/tests/pico2_pio_sampling_test.py firmware/build/pico2/pioasm/pioasm` 检查汇编后的周期、方向和采样位置。

接入支持 30 MHz 的 SWD 目标后，可用 `python3 firmware/tests/pico2_usb_smoke.py --swd-target` 正反向遍历 18 档并核对 DPIDR。连接 STM32F103ZE 后也可用 `--f103-jtag` 通过 Arm JTAG-DP 核对 IDCODE 和 CPUID。这两项检查均不写目标内存。

验证外部回环时，断开目标，短接 GP2 和 GP5，执行以下命令。测试覆盖 18 个时钟档位，每档 16 种长度，逐位比较 TDI 与 TDO。连接目标前移除短接线。

```sh
python3 firmware/tests/pico2_usb_smoke.py --loopback
```

用逻辑分析仪复测时共地，D0 接 GP4，D3 接 GP3，其余通道按需接 GP2、GP5。建议 500 MS/s、1.5 V 阈值，高速档可用 1 GS/s。按单次扫描首末上升沿计算线速，单独统计含 USB 往返的主机吞吐量。

不接目标时，运行 `python3 firmware/tests/pico2_usb_smoke.py --oscan1` 检查 18 档激活、逃逸、重新进入、零位扫描与 16 种扫描长度。此测试只检查命令状态、响应长度和填充位。接入目标后还要验证 IDCODE 和 DTMCS。

以下命令各发两秒测试波形，运行前断开目标。cJTAG 每次扫描 8,192 个逻辑位，依次遍历四种 TDI/TMS 组合。JTAG 每次扫描 8,192 位，TMS 保持高电平，TDI 每拍翻转。SWD 每次发送 8 组 64 位交替数据。脚本打印的速率包含 USB 往返时间。

```sh
python3 firmware/tests/pico2_usb_smoke.py --wave jtag --mhz 30
python3 firmware/tests/pico2_usb_smoke.py --wave swd --mhz 30
python3 firmware/tests/pico2_usb_smoke.py --wave cjtag --mhz 30
```

### USB 批量传输

Pico 2 使用全速 USB，每个 OUT 包最多 64 字节。接收队列有 130 个包位，调试口处理上一条命令时可继续接收一个完整的 8,188 字节请求。对互相独立的连续内存块，主机可以先发两条请求，每收一条回复再补发一条，最后排空所有回复。使用不同的非零 tag，逐条核对回复的 tag、状态和长度。若后续写入依赖上一条成功，请逐条等待确认，已发出的第二条命令可能在主机看到第一条错误之前执行。

SWD MEM-AP 每条命令最多传输 2,042 个 32 位字，固件在 1 KiB TAR 边界重新设置地址。JTAG DMI 流水线保留协商的空闲时钟和末次应答。统计主机有效吞吐时，从提交第一条请求开始，到最后一条回复校验完成为止，只计有效数据字节。运行默认 USB 冒烟测试可检查两个满长请求的回复顺序，无需连接目标。

### RVSWD 固定寄存器批量访问

Pico 2 扩展命令使用 RISC-V 调试隧道 `0x01`、操作码 `0x3F`。先配置 RVSWD 传输类型 6。可用单字 DMSTATUS 读取探测支持情况，旧版本可能返回 UNSUPPORTED_OPCODE。多字节字段均为小端。

| 请求字段 | 类型 | 含义 |
|---|---|---|
| address | u8 | 7 位 DMI 寄存器地址，整批固定 |
| direction | u8 | 0 读，1 写 |
| count | u16 | 1 至 2,044 个 32 位字 |
| data | u32[count] | 仅写请求携带 |

回复以 u16 已确认字数开头。读回复随后返回这些字，写回复仅含计数。读请求需满足 `2 + 4 × count` 不超过协商的回复上限。参数或长度错误发生在执行前，回复体为空。执行中遇到 BUSY、错误应答或读奇偶校验错误时立即停止，返回错误状态及已确认前缀。未确认的写入可能已到达目标，避免自动重放。独立批次可使用两个在途请求。

原始命令逐帧检查 RVSWD 应答，直接重复访问同一寄存器。启用 autoexec 时应使用带 ABSTRACTCS 检查的 DATA0 流路径，确保上一项抽象命令完成后才开始下一项。目标已连接且支持 30 MHz 时，可以运行 `python3 firmware/tests/pico2_usb_smoke.py --rvswd-batch` 检查 DMSTATUS 读取和批量边界。

### WCH SDI 固定寄存器批量访问

配置 SDI 传输类型 5 后，使用 RISC-V 调试隧道 `0x01`、操作码 `0x40`。请求和回复布局、字数限制与上面的 RVSWD 命令相同。SDI 没有逐字 ACK，计数表示探针已发送或采样的字数，无法据此判断目标是否接受写入。需要确认写入时应按寄存器语义检查目标状态。

每批首字发送完整的 41 位帧。只有连接时验证了对应方向的旁路能力，后续同地址访问才使用 33 位短帧。地址 `0x7C` 至 `0x7F` 始终使用完整帧。启用 autoexec 时请使用 DATA0 流路径，每组最多 16 字，组后读取 ABSTRACTCS，下一组重新发送完整帧。

SDI 配置频率为 100 kHz 至 10 MHz 的时序基准，每位占 12 个周期，开漏上升等待会进一步延长帧时间。连接支持 4 MHz 基准的目标后，可运行 `python3 firmware/tests/pico2_usb_smoke.py --sdi-batch` 检查 DMSTATUS 和批量边界。

### Dual-core continuous sampling

With PROBEX_PICO2_ARM_WORKER enabled, select SWD or JTAG first. Send ARM
opcode 0x10 once via exchange_stream_into. The little-endian request body
is Hz:u32 (30000000), AP:u8, aligned address:u32, sample count:u32
(256 to 5999872 in multiples of 256), encoding:u8 (0 raw, 1 timing, 2 timing + adaptive values).
Each read is one fixed-address MEM-AP word. The stream owns the bus until
the terminal frame or session reset. Check terminal status before using data.

Core 1 issues posted reads on a 1500-cycle grid. Its private 150 MHz SysTick
timestamps the software issue point, not the external clock edge. Core 0
copies ready blocks into USB TX slots. If all 64 single-word SRAM slots are occupied,
sampling continues and discards a complete block, preserving sample indices.

Successful stream bodies excluding opcode and status are distinguished by length.

* 2052 bytes contain a zero-based first index followed by 256 pairs of u32
  cycle timestamp and u32 value. Subtract timestamps modulo 2^24.
* 1287 bytes contain first index, first timestamp, 256 u32 values and
  255 signed byte interval residuals in cycles relative to 1500. Any
  residual outside [-128,127] selects raw for the whole block.
* 12 terminal bytes contain three u32 counters for total reads, discarded
  reads and missed time slots. Time slots = total reads + missed slots.
  Check index gaps against discarded reads. Never join timestamps across gaps.

Encoding 2 additionally permits a body of 336–1286 bytes. The first three
little-endian u32 fields are index, timestamp and word for sample 0. Byte
12 selects the predictor (0 ZigZag of modulo-32-bit difference, 1 XOR
with previous word). Bytes 13–76 contain two-bit tags, low bits first.
Tag i selects the number of bytes (0/1/2/4) used by sample i's encoded
change, with tag 0 reserved as zero. Changes start at offset 77 in little
endian. The last 259 bytes are 255 timing residuals followed by the IEEE
CRC32 of the reconstructed 2052-byte raw layout. Core 0 chooses the
shorter predictor independently for each block, breaking ties in favor of
ZigZag. It falls back to the 1287-byte timing layout if packing does not
save bytes, or to raw if any timing residual cannot fit. Always check
length before decoding and verify the CRC for packed blocks.

### Banked multi-word sampling

Append a u8 lane mask (1–15) and u8 period in microseconds (5 through 10)
to the 14-byte ARM 0x10 body. Use encoding 2 and a 16-byte aligned base.
Bit i selects the word at base + 4*i using BD0–BD3. Each 256-frame block
shares a time axis. Four lanes need at least 7 us. Dedicated PIO0 programs
pace banked reads at 30 MHz with two idle clocks per word, holding the clock
low for the remaining budget. Core 1 timestamps the first RX FIFO result
of the first scan in the group, before publishing the prior block. This
includes FIFO polling jitter and is not a physical pin timestamp. Reads are
ordered by address, sequential, and not an atomic snapshot. The period is
a request. Check terminal counters for overruns on the actual target.
A JTAG WAIT retries the same read up to eight times. The probe temporarily
disables DP ORUNDETECT and restores it at exit. Each WAIT increases IDLE
up to 16 clocks. Every 24 successful scans reduce IDLE toward its minimum. FIFO starvation or a blocked
RX push invalidates the capture. Target response latency and USB bandwidth
both constrain the usable rate.

Each vector body starts with first group index and first timestamp (u32),
mask, period and time width (u8 each). Next come 255 signed byte residuals
relative to period * 150 cycles for width 1, or 255 absolute u32 timestamps
for width 4. For each enabled lane, read a u16 payload length, that many
bytes, then a u32 CRC32 over the reconstructed single-lane raw block. Length
1024 means 256 raw words. Shorter payloads use the first word, predictor,
64 tag bytes and encoded changes as above. The 12-byte terminal counters
are in groups. The original 14-byte command and responses are unchanged.

### Encoding 3 for banked streams

Use the same 16-byte body with encoding 3. For one selected word only,
period code 1 requests 300 kS/s (500 cycles), and 0 runs freely with no
added hold. Codes 5–10 retain their microsecond meaning. Free JTAG starts
with six IDLE clocks to reduce WAIT on STM32F103. SWD and timed JTAG keep
a minimum of two. Single-word streams buffer 64 blocks, multi-word streams
16. USB throughput depends on compressibility.

The response echoes the period code. Width 1 uses the nominal cycle count
from the terminal frame. Width 0 encodes timestamps as steps starting from
the header timestamp. A four-byte lane payload repeats one word. Predictor
2 encodes steps following the first word and predictor byte. Other layouts
match encoding 2.

A step sequence contains a u32 reference increment, 128 bytes of nibbles
and an exception list. For indices 1–255 use the low nibble for even indices
and high for odd (index zero unused). Codes 0–14 add the increment plus
code minus seven to the previous sample modulo 24 bits for timestamps or
32 bits for values. Code 15 consumes the next absolute u32 exception.

The 28-byte terminal body contains seven u32 fields in order, group count,
discarded groups, missed periods (zero for free running), JTAG retries,
maximum consecutive WAITs, peak IDLE clocks and nominal cycles per group.
Measure free-running rate from consecutive timestamps, excluding index gaps.

### Encoding 4 for a periodic single word

Use the 16-byte vector request with encoding 4 and exactly one selected
lane. Period code 1 means 300 kS/s, codes 5–10 specify microseconds, and
codes 100–199 request (code + 100) kS/s rounded to the nearest 150 MHz
tick. Free running requires encoding 3.

Each response starts with first index u32, first timestamp u32, interval
in ticks u16 and exception count u8. Each exception is one little-endian
u32 with the sample index (1–255) in the low byte and its absolute 24-bit
timestamp in the upper bits. In index order, add the interval to the
previous reconstructed timestamp modulo 2^24, replacing the result at
each exception. The first timestamp of every block is measured independently.
The lane length, values, CRC and terminal counters follow encoding 3.
CRC covers the reconstructed block. The largest header with 255 exceptions
is 1031 bytes, the same bound as encoding 3.

The encoder retains deviations greater than eight ticks from the predicted
timestamp and reanchors the grid there. Reconstructed times can differ from
FIFO observations by up to 53.34 ns. Use encoding 3 to measure fine jitter.
The core 1 missed-period counter always uses the original observations.

For encoding 4 at 250 kS/s and above, the probe groups up to five
individually framed blocks in one bulk IN transfer. Parse wire lengths
independently of USB transfer boundaries. Uncompressed 32-bit values
normally produce 5245 bytes in 82 packets. The next slot can be armed
directly from the completion interrupt. The final partial group is flushed
before the terminal frame. Grouping adds up to four block periods of
buffering before the first submission (4.096 ms at 250 kS/s).

### Encoding 5 for uncompressed values

For a single periodic word use encoding 5 with period code 150 for
250 kSa/s (600 ticks, 4 us), or code 5 for 200 kSa/s (750 ticks, 5 us).
Requests and timing metadata follow encoding 4. The probe skips all value
predictors and always writes length 1024 followed by 256 little-endian
u32 values and the block CRC, even for a constant input. Select the rate
per request. There is no automatic rate fallback.

### Encoding 6 for sparse raw periodic reads

Use ARM 0x10 at 30 MHz. Supply 2, 4, 8 or 16 word-aligned addresses
on one MEM-AP. The little-endian body contains Hz (u32), AP (u8),
first address (u32), group count (u32), 6 (u8), period in 150 MHz ticks
(u16), then all remaining addresses (u32 each). Length is 12 + 4*N.
Group count must be a positive multiple of G = 256/N, up to 6000000.
The minimum accepted period of 400*N ticks is a request validation
bound. Check actual counters on the connected target.

The probe copies the list to core 1 before releasing the command.
Each group reads the words sequentially in list order, with no sorting,
merging or deduplication. Use ordinary RAM or registers safe for repeated
reads. The non-incrementing AP keeps the first address ready between
groups. JTAG retires each read during the next TAR write. SWD reads
RDBUFF before writing TAR. Both check sticky status once per 256 words
before releasing a block. Discard partial streams on terminal error.

Each data body contains the first group index (u32), G uncompressed
timestamps (u32, low 24 bits of the 150 MHz counter), 256 uncompressed
words in group order and IEEE CRC32 (u32) over all preceding body bytes.
Timestamps mark group dispatch, not physical pin edges or atomic snapshots.
The terminal contains seven u32 fields in order, total groups, discarded
groups, missed periods, extra JTAG sparse scans after WAIT, N, maximum
group read ticks excluding the block status check, and requested period.
Batch boundaries can increase jitter even with no missed periods.

### Encoding 7 for raw periodic region lists

ARM 0x10 accepts a list of 1–16 regions on one MEM-AP, totaling 2–16
32-bit words. All fields are little-endian. The request body is Hz (u32,
30000000), AP (u8), first address (u32), group count (u32), encoding (u8,
7), period in 150 MHz ticks (u16), first length in bytes (u16), then
zero or more (address u32, length in bytes u16) pairs. Region addresses
and nonzero lengths must be multiples of four. The minimum requested
period is 400 ticks per word. Actual sustainable rates depend on layout.

Words are read in request order. Adjacent words share a DRW burst
within a 1 KiB TAR window, even across adjacent descriptors. Gaps,
backward jumps, repeated addresses and window crossings reload TAR.
No padding or gap data is returned. Use memory safe for repeated reads.
Reads within a group happen sequentially.

For N words per group, G = floor(256/N). The positive group count must
be a multiple of G and at most 6000000. Data blocks follow encoding 6
with G raw timestamps and G*N raw values, totaling 8 + 4*G*(N+1) bytes
including the index and CRC. Terminal counters follow encoding 6.

For example, (0x20008400, 16) followed by (0x20008440, 4) returns
five words per group. Each block holds 51 timestamps and 255 words.
The second region starts at output offset 16 within each group.

### RISC-V mixed-region sampling

Use the existing RISC-V 0x2D request. For 8–64 bytes of aligned 32-bit
SBA reads, adjacent words share one SBADDRESS0 write, including across
descriptor boundaries. Regions retain request order. The probe verifies
READONDATA and SBAUTOINCREMENT with READONADDR off before the first read.
Unsupported modes fall back to explicit address writes. Purely sparse
sets retain their existing path. The last value is collected only after
checked shutdown of automatic reads.

For N words in R contiguous runs, the steady-state loop issues N+R DMI
requests per set instead of 2N. Four adjacent words and one isolated word
take seven requests instead of ten. This count excludes frame setup,
status, drain, the final data read and USB.

For these layouts with a nonzero period up to 250 us and automatic frame
sizing, the first sample is returned immediately. Later frames target
up to 1 ms of requested samples, capped at 32 sets and the negotiated
payload limit. Explicit frame limits still apply. Each set carries a raw
64-bit timestamp and uncompressed values. Capture uses the foreground
DMI pipeline. The probe reads each word in sequence.
