# ProbeX 固件

[English](README.md) | [简体中文](README.zh-CN.md)

ProbeX 的 [USB 协议](docs/ProbeX-Protocol.zh-CN.md)定义主机和调试探针之间的通信方式。可移植的 C11 内核负责会话、命令分派和目标访问。移植到其他 MCU 时，从[移植模板](ports/template/README.md)开始，实现平台接口、USB 驱动和板级引脚控制。

使用 Raspberry Pi Pico 2？直接看 [刷写和接线步骤](ports/rp2350/README.md)。  
使用 AGM AG32（`AG32VF303` / `AG32VF407` / `AG32VH407`）？直接看 [AG32 片上 FPGA 移植指南](ports/ag32/README.zh-CN.md)（[English](ports/ag32/README.md)）。

下文介绍当前 HPM53xx 参考移植的接线、调试能力和固件安装。各板型支持的通道不同，主机应在连接时查询。

---

## 核心亮点

- **一根 USB 线覆盖全套调试与外设接口**：
  - **Arm**：SWD、JTAG
  - **RISC-V**：四线 JTAG、两线 cJTAG（OScan1）、WCH 单线 SDI、WCH 两线 RVSWD
    - WCH SDI 和 RVSWD 均声明 ProgBuf 按字访问能力。显式读写的地址和长度均为 4 的倍数时，ProbeX 主机使用 32 位访问，其他情况仍按字节访问。
  - **原始扫描**：Raw JTAG、Raw cJTAG（FPGA 与通用 TAP 链）
  - **外设与串口**：硬件隔离 CDC ACM 虚拟串口、SPI（`0x11`）与 GPIO（`0x12`）夹具隧道
- **实测高速端到端吞吐**（360 MHz 参考硬件，USB 端到端净载荷）：
  - **Arm**：
    - **Arm SWD（30 MHz）**：SRAM 读/写 `2.32 / 2.31 MB/s` · SEGGER RTT 上/下行 `2.01 / 1.96 MB/s` · 单点采样 `381 kS/s`
    - **Arm JTAG（30 MHz）**：SRAM 读/写 `2.00 / 1.99 MB/s` · SEGGER RTT 上/下行 `1.71 / 1.68 MB/s` · OpenOCD Raw JTAG `862 kB/s`
  - **RISC-V**：
    - **RISC-V 四线 JTAG（30 MHz）**：SBA 读/写 `1.85 / 1.82 MB/s` · SEGGER RTT 上/下行 `1.47 / 1.49 MB/s` · 单点采样 `202.8 kS/s`
    - **RISC-V 两线 cJTAG（30 MHz TCKC）**：SBA 读/写 `627 / 628 kB/s` · SEGGER RTT 上/下行 `557 / 568 kB/s` · 单点采样 `75.7 kS/s`
    - **WCH RVSWD（24 MHz）**：CH32X315 `700.6 kB/s` · CH32V407 `575.1 kB/s` · 单会话 SDI → RVSWD 切换
    - **WCH SDI（10 MHz）**：CH32X315 `76.6 kB/s` · 全 22 档实测通过 · Bypass 加速与接口寄存器读写
  - **Raw 原始扫描（30 MHz）**：四线 Raw JTAG `3.48 MB/s` · 两线 Raw cJTAG `1.06 MB/s`
- **不停机观测与高效内核调试**：
  - 硬件定时周期内存采样（最多 16 个非连续区域，不停机）
  - Cortex-M / RISC-V 有序寄存器与 CSR 批量读写（批量读取 16 个寄存器，Arm 约 `0.52 ms`，RISC-V 约 `0.58–0.63 ms`）
  - CMSIS-Pack DFP 线上批处理（SWDv2 `TARGETSEL`、DPv3 APv2、64 位 MEM-AP、`__errorcontrol`）
  - 事务式硬件断点、观察点、RAM `EBREAK` 软件断点与一键 `STEP_PAST`
- **开箱即用与便捷升级**：
  - Windows WinUSB（MS OS 2.0）免驱枚举
  - 拖拽 `.uf2` 到 `HPMBOOT` 虚拟 U 盘即可升级，无需外接烧录器

---

## 典型使用场景

| 使用场景 | 推荐硬件 | 解决什么问题 |
|---|---|---|
| **多架构研发工位** | **HSLink Pro**（1.7–5.0 V 自动电平）或 **HPM5301EVK Lite**（3.3 V） | 一台调试器同时调试 Arm Cortex-M、HPM/GD32 RISC-V 和 WCH CH32，同一根 USB 线顺带看串口日志。 |
| **不停机实时观测与波形抓取** | Arm SWD/JTAG 或 RISC-V JTAG/cJTAG | 目标核全速运行时，以 `1.5–2.0 MB/s` 跑 **SEGGER RTT**，或以最高 `381 kS/s` 周期抓取最多 16 路内存变量。 |
| **FPGA 烧录与外部 Flash 编程** | **HPM5301EVK Lite** / **HPM5300EVK**（Raw JTAG + SPI `0x11`） | 用 `openFPGALoader -c probex` 高速下比特流（`3.48 MB/s`），或经由分阶段 DMA SPI + `CDONE`/复位脚直烧 NOR Flash 与被动配置 FPGA。 |
| **产测工装与硬件夹具** | EVK 板卡（SPI `0x11` + GPIO `0x12`） | 在同一条 USB 会话里控制复位/D-C/配置脚、捕获边沿，或提交 GPIO + SPI 有序组合序列。 |
| **开发板板载调试器** | **ProbeX OB**（`HPM5100EVKRevB`） | 开箱即用的板载 RISC-V JTAG / cJTAG 调试器，带 UART2 串口与拖拽式 UF2 升级。 |

---

## 内核级调试原语（固件本地闭环）

相比传统调试器让 GDB / IDE / 自动化脚本把几十步底层总线操作拆散了在 USB 上来回折腾，ProbeX 把高频、强时序的内核调试原语直接做进固件闭环执行，并通过 `GET_NATIVE_DEBUG_CAPS` 向主机动态公布能力——往返更少、现场更稳、丢包可查回执：

### Arm Cortex-M 原语

| 原语能力 | 固件本地完成的工作 |
|---|---|
| **运行控制与停机快照** | 支持停核、等待停机以及带 `stop_id` 前置校验的恢复/单步（防止对过期停机现场误放行），单次应答直接带回 `CPUID`、`DHCSR`、`DFSR`、`PC` 与 `stop_id`。 |
| **事务式 FPB / DWT 断点与观察点** | 查询比较器槽位，原子安装/清除 FPB 执行断点与 DWT 读/写/读写观察点；自带回读校验、必要时临时停核并在清理通过后自动恢复，支持按 `token` 查询缓存回执避免重复执行。 |
| **核心寄存器有序批量读写** | 单次 USB 往返混合读写最多 16 个核心/浮点寄存器，只读批可扩展至最多 **32 个寄存器**（由 `GET_DFP_CAPS` 位 14 公布，HSLink Pro、akaLink Lite、HPM5301EVK Lite 与 HPM5300EVK 均已启用并结合 MEM-AP 分组快路径加速；akaLink Lite 在 30 MHz 下批量读取 R0–R15 的中位耗时为 SWD **518 µs**、JTAG **517 µs**），自动检测 FPU（`MVFR0`）并自动保存/恢复 `DCRDR`。 |
| **CMSIS-Pack DFP 线上批处理** | 支持 SWDv2 `TARGETSEL`、DPv3 APv2、8/16/32/64 位扩展 MEM-AP、显式多 TAP JTAG 链以及 `__errorcontrol` 可恢复容错执行。 |

### RISC-V 原语（RV32 / RV64）

| 原语能力 | 固件本地完成的工作 |
|---|---|
| **RV32 停机快照与批读** | JTAG 和 cJTAG 共用 DM 命令。停机快照（`0x3C`）返回原因、8 个寄存器和最多 8 对经 CFI 验证的栈记录。批读（`0x3B`）读取选定 GPR 和最多 32 段 CPU 地址空间内的 RAM。指针追踪（`0x3D`）在同一次现场保护下执行根读取和最多三跳间接读取。多 hart 会话也可对当前已选中且已确认是 RV32 的 hart 使用 `WAIT_STOP_SNAPSHOT`（`0x3E`，能力位 63）在确认停机的同一次 USB 往返中取得寄存器和获准预读的栈帧。重复请求可在寄存器和栈帧匹配时合并有界指针追踪。每次都重新读取目标数据。 |
| **Hart 控制与带触发器归因的等待停核** | 多 hart 选择、停核、恢复、单步、复位，以及 `WAIT_HART_STOP` 一次返回 `dpc`、`dcsr` 与命中触发器归因，自动保护并验证还原 `tselect`。 |
| **RV32 触发器与 RAM 软件断点事务** | 1–4 槽硬件触发器链的事务式安装/校验/撤销（可检出外部篡改冲突）、候选触发器槽取证，以及带指令比对和受保护 `FENCE.I` 的 16/32 位 RAM `EBREAK` 软件断点替换。 |
| **一键单步越过硬件断点（`STEP_PAST`）** | 单次请求自动完成“临时禁槽 → 遮蔽中断单步 → 复原槽并保持停机”，将传统 **8 次 USB 往返压成 1 次**（单步延迟降低 10%–33%），且支持幂等回执查询。 |
| **通用寄存器与有序 CSR 批量读写** | 全位宽支持 RV32/RV64，单次往返批量读写 GPR 或最多 16 项有序 CSR（低至 `0.58–0.63 ms`），执行前完成整批合法性与 `misa` 排序校验。 |
| **原子复位事务与 Exact 不重放内存访问** | 支持 NDM / TAP / Hart / SoC 寄存器 / GPCR 五种复位机制（NDM 和 Hart 可选复位后停核）、受保护 `FENCE.I`，以及面向 MMIO 的 **Exact** 严格不重放读写（出错时准确回报已完成项数）。 |

**HPM5300 RV32 停机快照。** 默认构建在成功绑定 JTAG 或 cJTAG 的打包扫描器后，将 DATA0 和 COMMAND 流水执行。探针在取用每次结果前检查 ABSTRACTCS。1 MHz 及以下或不满足绑定条件的扫描链沿用常规 DMI 路径。构建时检查快照入口与寄存器流水线是否位于 ILM，并检查启动例程能否在拷贝前执行。

USB 计时诊断默认关闭。构建时用 `-DPROBEX_USB_STOP_TRACE=ON` 开启，可记录 48 条 UST1 记录，每条包含 OUT 收包、命令处理结束、IN 提交和 IN 完成四个时刻。

---

## 支持硬件

| 硬件型号 | 支持的调试传输 | 电气能力与扩展外设 | 固件格式 |
|---|---|---|---|
| **HSLink Pro v1.0 / v1.2.1 / v1.3.1** | 全 6 种（Arm SWD/JTAG、RISC-V JTAG/cJTAG、WCH SDI/RVSWD）+ `nRESET` + SPI2 | 外部 VTref ADC 采样（`1.7–5.0 V`）、`1.8/2.5/3.3/5.0 V` 与 `Auto` 自动跟随、RGB 状态灯、UART2 串口。 | **`.uf2`（CherryUF2，强制）** |
| **HPM5301EVK Lite** | 全 6 种 | 固定 3.3 V I/O（`3.0–3.6 V`，无 VTref 采样）、UART3 串口、**SPI `0x11`**（实例 0；可选外部 QSPI 实例 1）、**GPIO `0x12`**。 | `.uf2`（TinyUF2）/ `flash_xip` |
| **HPM5300EVK** | 全 6 种 | 固定 3.3 V EVK 电平、UART3 串口、**SPI `0x11`**（实例 0）、**GPIO `0x12`**。 | `.uf2`（TinyUF2）/ `flash_xip` |
| **ProbeX OB**（`HPM5100EVKRevB`） | RISC-V JTAG 与 cJTAG（OScan1） | 板载 RISC-V 调试器，配 UART2 串口（不含 Arm 与 WCH）。 | `.uf2`（TinyUF2） |
| **akaLink Lite** | Arm SWD/JTAG、RISC-V 四线 JTAG 与 cJTAG（OScan1）、Raw JTAG/cJTAG、WCH SDI 与 RVSWD | 20-pin `J103` 目标接口经 SN74LVC1T45 电平转换：A 侧固定 3.3 V，B 侧跟随目标 `VTref`；`PB10` ADC 采样 `VTref`（5.1k/5.1k 分压，`1.7–5.0 V`）并检测掉压；`PA26`/Q104 控制 `nSRST`；状态灯 `PB11`/`PB12`；UART2 CDC（`PA08`/`PA09`）与 TDI/TDO 共用。无可编程目标供电。 | .uf2 (TinyUF2) / `flash_xip` |
| [**Raspberry Pi Pico 2 (RP2350)**](ports/rp2350/README.md) | Arm SWD / JTAG、RISC-V JTAG / cJTAG、WCH SDI / RVSWD | 固定 3.3 V，nRESET、UART0，USB 全速 | BOOTSEL，独立 UF2 |
| [**AGM AG32（`AG32VF303` / `VF407` / `VH407`）**](ports/ag32/README.zh-CN.md) | Arm SWD / JTAG、RISC-V JTAG、WCH SDI / RVSWD | 固定 3.3 V，nRESET、UART0、I2C0，USB 全速，8 脚纯 C `PIN_MUX` + 0-LUT GPIO 降级 | 单文件 `.bin`（`L100`/`L48`/`Q32`，内嵌 FPGA 比特流） |

**Pico 2 是 ProbeX 首款 USB 全速探针。** 在 STM32F103ZET6 上用 30 MHz 时钟连续读写 SRAM，每次传 4 KiB，同时保留两个请求。计入 USB 往返后，SWD 读写分别达到 **1.069 和 0.881 MB/s**，JTAG 为 **1.069 和 0.880 MB/s**。

HPM53xx 发布配置使用 FGPIO 扫描。[发布打包脚本](scripts/package_release.sh) 会核对 CMake 记录的后端，并将其写入发布清单。

**HPM5300EVK 与 HPM5301EVK Lite** 共用四线 RISC-V JTAG 的 FGPIO 定时采样实现。采集单个 4 字节区域时，符合时钟和周期要求的短帧、跨帧及连续采集均可使用 GPTMR1，默认配置为 4 个缓冲区。HPM5300EVK 使用 HPM5361 模拟 Lite，构建时将 `PROBEX_BOARD` 和 `BOARD` 都设为 `hpm5300evk`，以保留该板的时钟初始化和板型标识。

**ProbeX Lite** 是产品系列名。HSLink Pro（`hslink_pro`，板型 ID 3）和 akaLink Lite（`akalink_lite`，板型 ID 6）共用这个 USB 产品名。按板型选择固件，通过 `ENUM_TUNNELS` 确认外设能力。

HSLink Pro v1.0、v1.2.1 和 v1.3.1 共用 `hslink_pro` UF2。固件读取 eFuse（OTP 第 70 字的高 24 位）识别硬件。v1.3.1 需要 `0x010301`，其他 1.3.x 版本保持目标端口关闭。未写入版本时沿用 v1.0 配置。

v1.0 的电平转换器通过 R13 直接接到 `TRANS_VCC`，没有独立的 `PORT_EN`。固件仍会检查 VTref 和内部电压是否匹配。端口关闭表示停止通信，不能隔离目标引脚。PA31 控制的目标供电保持关闭。

v1.3.1 的 `ADC_TVCC`（`PB09`）采样的是 `P_EN`（`PY00`）开关之后的 `TVCC_OUT` 而非 `TRANS_VCC`，`PORT_EN` 移至 `PA31`、`UART_EN` 位于 `PA04`。选择固定电压档位或 `Auto` 检测到有效外部 VTref 且稳定后，固件会打开 `P_EN`；若端口启用期间出现持续掉压，固件会锁存关闭 `P_EN`。v1.0 与 v1.2.1 的 `P_EN` 保持关闭。

使用 cJTAG 后，首次请求 TAP 复位的四线 JTAG 配置会在识别目标前额外发送 23 个 TMS 高电平时钟和 1 个低电平时钟，使目标从 OScan1 回到四线模式。释放引脚或重建 USB 会话仍会保留同步请求，整个过程不触发 nRESET。

**HSLink Pro 外部 SPI** 使用调试口上的 SPI2，对应逻辑实例 0。TCK（PB11）接 SCLK，TDI（PB13）接 MOSI，TDO（PB12）接 MISO，TMS（PA29）接低有效片选，同时连接地线与 VTref。使用前先释放调试会话。默认固件支持单线 SPI 模式 0–3、DMA、全双工、半双工、跨帧保持片选和分阶段传输。不支持双线、四线或 FPGA 配置 GPIO。

**ProbeX Lite（akaLink Lite）** 与 HSLink Pro 共用 FGPIO 扫描引擎。四线 JTAG 支持 100、500 kHz 以及 1、2、3、4、5、8、10、12、15、18、20、30 MHz；Arm SWD 支持 100、500 kHz 以及 1、2、3、4、8、10、12、15、18、20、30 MHz。Arm SWD、Arm JTAG、RISC-V JTAG 和 cJTAG OScan1 的频率范围为 100 kHz 至 30 MHz，WCH SDI 参考时钟为 100 kHz 至 9 MHz，短帧 RVSWD 为 100 kHz 至 20 MHz。另支持 Raw JTAG 和 cJTAG。SWIO 接 J103.7，SWCLK 接 J103.9。akaLink Lite 默认构建 TinyUF2 应用。
```sh
cmake -S . -B build/akalink-lite-uf2 -G Ninja -DCMAKE_BUILD_TYPE=Release -DTOOLCHAIN=nds-gcc \
      -DPROBEX_BOARD=akalink_lite -DBOARD=hpm5301evklite -DHPM_BUILD_TYPE=flash_uf2
cmake --build build/akalink-lite-uf2
```

akaLink Lite 将低速 JTAG、cJTAG 和 SWD 扫描循环常驻 ILM。Auto 每次尝试或回退时，和固定档一样按实际协议及频率选取内核。所有优化镜像共享一个 ILM 槽位，同时只加载一个。SDI 各档共用一个定时内核。与 HPM5301EVKLite 不同，J103 不能直接复用为完整的硬件 SPI 总线。PA27/PA28 可作 SPI1 的 SCLK/MISO，PA08/PA09 仅提供 SPI3 的片选。

<a id="akalink-lite"></a>

**akaLink Lite 指示灯**（应用固件）

| 蓝灯 LED1（PB11） | 黄灯 LED2（PB12） | 含义 |
|---|---|---|
| 灭 | 灭 | USB 尚未完成配置 |
| 慢闪（1 Hz） | 灭 | 等待目标板参考电压稳定 |
| 常亮 | 灭 | 调试就绪 |
| 常亮 | 闪烁 | 调试扫描。短操作亮 80 ms，连续操作时亮、灭各 80 ms。 |
| 灭 | 常亮 | ADC 故障或 VTref 持续超出范围，请检查 J103.1 和地线。 |

指示灯将低于 0.5 V 的 VTref 视为未接目标板。调试仍要求 VTref 在 1.7–5.0 V 范围内。单独使用 CDC 串口不会触发黄灯。

**USB 更新**　在 ProbeX Desktop 中按序列号选择 akaLink Lite 板卡，点击“进入 UF2 Bootloader”。确认 `HPMBOOT/INFO_UF2.TXT` 中的板型为 `akalink_lite`，将 `build/akalink-lite-uf2/output/probex.uf2` 复制到该盘，等待自动重启。PA09 接 TDO，不能使用 EVK 的按键方法。

**首次安装**　可使用发布包中的 `boot/akalink_lite_bootloader.bin`，也可单独构建。
```sh
cmake -S uf2_boot -B build/boot-akalink-lite -G Ninja -DUF2_BOOT_BOARD=akalink_lite -DCMAKE_BUILD_TYPE=Release
cmake --build build/boot-akalink-lite
```

先备份探针。将 `build/boot-akalink-lite/output/akalink_lite_bootloader.bin` 写入 `0x80000000`，将 `flash_uf2` 构建的应用 `probex.bin` 写入 `0x80020000`。若应用签名无效，引导程序自动挂载为 `HPMBOOT`。烧录独立的 `flash_xip` 镜像会覆盖引导程序。

akaLink Lite 每 5 ms 轮询一次 VTref。连续三次采样缺失或超出范围时，固件判定参考电压丢失，释放调试引脚和复位信号。上电或参考电压丢失后，需连续两次采样在范围内才允许调试。
上游 `application_5301` 固件按 HPM5301 配置，akaLink Lite 板实际主控为 `HPM5301IEG1`，与本移植使用的 SDK 配置一致。akaLink Lite BOM 中没有外部 Flash，而上游 `Flash_Memory_Map.md` 描述了外置 Flash。上游 LED 文档把 `VTref` 分压写为 10k/10k，原理图实际为 5.1k/5.1k（`R117`/`R133`），本移植按原理图实现。

**ProbeX OB 的正式性能上限（FGPIO 发布版）为四线 JTAG `30 MHz`、cJTAG OScan1 `25 MHz`。** 30 MHz JTAG 的发布门禁使用 ProbeX OB + HPM5100EVK：单个 4 B 区域、5 µs 周期（`200 kHz`）、每帧 480 样本、两轮各 2,000,000 点，要求零晚帧且所有间隔在 ±5% 内。发布打包脚本还会要求周期采样热路径符号全部驻留 ILM/RAM。

ProbeX OB 与 Lite 共用 RV32 原生调试命令和 JTAG/cJTAG 连续采样逻辑。OB 的 Control `0x2A` 只声明 RISC-V JTAG 与 cJTAG。四线 JTAG 在 30 MHz 下以 5 µs 周期采集单个 4 字节区域时，若请求至少两个样本且能在协商的一帧内返回，定时器会直接填充该帧。跨帧和无限采集沿用 OB 的连续流路径，默认使用八个缓冲区。

### 接线与安全要点

- **HSLink Pro**：务必通过 `HPMBOOT` 拖入 `.uf2` 升级，以保留板载 CherryUF2 引导器。接 WCH 目标时，`SWIO` 接 `J1.7`（SDI 建议外接约 `1 kΩ` 上拉电阻），RVSWD 另接 `SWCLK` 至 `J1.9`，并接通 `VTref` 与 `GND`。PA29 的 22 kΩ 内部上拉位于电平转换器内侧。若目标侧已有弱上拉，固件可检测慢上升沿并在发送时短暂拉高。CH32X315 已实测无需额外电阻即可连接。读应答期间仍由目标侧上拉，悬空线路不能依赖此功能。 在 CH32X315 和 CH32V407 上，SDI 的 7 档（100 kHz 至 9 MHz）和 RVSWD 的 8 档（100 kHz 至 20 MHz）均通过了连接、停机、单步和恢复测试。
- WCH SDI 和 RVSWD 根据芯片 ID 在 CH32X315 的全部 64 KiB SRAM 和 CH32V407VET6 的全部 200 KiB SRAM 上启用批量传输。芯片 ID 未知或地址位于 SRAM 以外时，保留请求的访问宽度。
- WCH SDI 和 RVSWD 支持 RV32 原生触发器事务、RAM 软件断点、单步越过执行断点及停机上下文采集。通过 `Control 0x2A` 和 `RISC-V 0x01` 查询固件能力，实际槽位和观察点支持取决于目标内核。
- HSLink Pro 在 RVSWD 模式下以推挽方式驱动 SWCLK。20 MHz 常规和窄应答模式下，SRAM 连续传输在换向时采样 SWIO，线电平持续为低时保留完整等待。读写均逐帧检查 ACK，每组最多 32 字节，组末读取 ABSTRACTCS。读取结果在整组检查通过后交付。Release UF2 固件在 HSLink Pro v1.2.1 与暂停的 CH32X315 上实测 30 组，每组每方向传输 8 次 16 KiB，读取中位数为 558.1 kB/s，写入中位数为 571.3 kB/s。CH32V407 在相同条件下保留窄应答采样，读取和写入中位数分别为 555.0 和 618.9 kB/s。
- **HSLink Pro 的 RVSWD 时钟**支持 100 kHz、500 kHz、1 MHz、2 MHz、5 MHz、10 MHz、15 MHz、20 MHz。
- **HSLink Pro 的 SDI 时序参考频率**支持 100 kHz、500 kHz、1 MHz、2 MHz、5 MHz、6 MHz、9 MHz。
- **HSLink Pro 复位极性**按探针硬件版本选择。释放 `nRESET` 时，v1.0 的 PB15 输出高电平，v1.2.1 和 v1.3.1 的 PB15 输出低电平。OTP 未写入硬件版本时按 v1.0 处理。
- **HPM5301EVK Lite / HPM5300EVK**：调试口为固定 3.3 V 逻辑电平且无 VTref 互锁，接 1.8 V 等非 3.3 V 目标须外加电平转换。SPI 实例 0 与调试口共用引脚（Lite 对应 `J5.13` CS#、`J5.5` SCK、`J5.9` MISO/IO1、`J5.7` MOSI/IO0），固件自动互斥；FPGA 配置复位为 `J3.11`，默认 `CDONE` 为 `J3.13`。
- **akaLink Lite**：目标 JTAG 使用 20-pin `J103` IDC 接口并经 SN74LVC1T45 电平转换：`J103.5` TDI = `PA08`（`U110`）、`J103.7` TMS/SWDIO = `PA28`（`U111`，方向由 `PA30` 控制）、`J103.9` TCK = `PA27`（`U112`）、`J103.13` TDO = `PA09`（`U113`）、`J103.15` nSRST 由 `PA26` 经 Q104 开漏拉低（`PA26` 高电平断言复位），`J103.1` `VTref` 接电平转换器 B 侧和 `PB10` ADC0.2 分压输入。`J102`（`PA04–PA07`、`RESETN`）是探针 MCU 自身的烧录调试口，不是目标接口。调试采集和 `nRESET` 断言要求 `VTref` 处于匹配范围（`1.7–5.0 V`）；持续掉压会释放目标侧引脚并重置会话。SWD 模式下，相邻请求之间会保持 `SWCLK` 输出低电平，空闲 10 ms 后或显式释放/紧急禁用时再释放。A 侧固定为 3.3 V，目标侧由硬件跟随 VTref。`Control 0x27` 只上报只读 Auto（预设 5，掩码 `0x0020`），`io_mv` 取自 VTref，不提供可编程目标供电。UART2 CDC 与 TDI/TDO 共用 `PA08`/`PA09`，仅在 SWD、SDI、RVSWD 或 cJTAG 会话中且主机置位 DTR 时启用。其他情况下保留 CDC 枚举，丢弃主机写入的数据，引脚由 GPIO 控制。通过 `enter_bootloader` 可分别选择 TinyUF2 或 ROM ISP。

---

## 统一编译与打包

在 `firmware/` 下运行。准备 Python 3.9+、Bash、CMake、Ninja 和 HPM SDK 所需依赖，设置 `HPM_SDK_BASE`、`GNURISCV_TOOLCHAIN_PATH` 和 `HPM_SDK_TOOLCHAIN_VARIANT=nds-gcc`。

```sh
python3 scripts/build_release.py
python3 scripts/build_release.py --list
python3 scripts/build_release.py --images-only -o dist/images.zip
python3 scripts/build_release.py hslink_pro probex_ob -j 4 -o dist/probes.zip
```

默认构建 7 个 Release 应用和 4 个 TinyUF2 引导程序。HSLink Pro、OB 和 akaLink Lite 生成 UF2，两款 HPM53xx EVK同时生成 UF2 和 XIP。每个配置使用独立的临时目录。全部成功后替换 `dist/probex-firmware.zip`，可用 `-o` 另指定文件。包内含 `images/` 下的应用镜像、`packages/` 下的完整应用发布包和 `SHA256SUMS`。

公开分发镜像时可用 `--images-only` 省略 `packages/`。完整包中的 ELF、链接映射和栈用量报告可能包含本机绝对路径。两种 ZIP 均包含项目 [BSD-3-Clause 许可证](../LICENSE)、所选目标的依赖许可文本（`licenses/`）和校验清单。

指定 UF2 应用时，脚本自动把配套引导程序放入 `boot/`。HSLink Pro 保留 CherryUF2，不生成引导程序。也可用 `boot-*` 目标单独构建引导程序。

从应用通过 `enter_bootloader` 进入 TinyUF2 需要支持软件请求的引导程序和对应的 `.uf2` 应用。只更新应用不会升级旧引导程序。`-xpi0.bin` 从 XPI0 偏移 0 开始，写入会覆盖 TinyUF2。脚本不执行烧录。

## 快速上手：UF2 安装与连接

1. **获取对应板型的 `.uf2` 固件**：从发布包中取出匹配硬件的 `.uf2` 文件并核对 `SHA256SUMS`。
2. **进入 UF2 引导模式**（电脑将出现 `HPMBOOT` 虚拟 U 盘）：
   - **软件触发**：通过 ProbeX CLI / Desktop / MCP 工具执行进入引导器命令（`enter_bootloader`，`destination="uf2"`）。
   - **硬件按键**：按住板载引导键并重新上电或复位（ProbeX OB 为 `PA10`，EVK Lite/5300EVK 复位时拉低 `PA09`，HSLink Pro 按住板载 Boot 键）。
3. 将 `images/` 中匹配板型和后端的 `.uf2` 文件复制到对应的 UF2 盘，等待设备自动重启。
4. **确认 USB 枚举正常**：
   - **VID / PID**：`0x34B7` / `0x8003`（Windows 下 WinUSB 免驱）。
   - **USB 接口**：`ProbeX WinUSB Tunnel`（调试与外设通道）+ `ProbeX Target UART`（CDC ACM 虚拟串口）。
5. **接入常用工具链**：
   - **OpenOCD**：使用 `hpm_probex`（RISC-V / WCH）或 `hpm_probex_dap`（Arm SWD / JTAG）。
   - **probe-rs**：使用 `hpmprobe`（支持 `jtag`、`cjtag`、`armswd`、`armjtag`、`wchsdi`、`wchrvswd`）。
   - **openFPGALoader**：使用 `openFPGALoader -c probex`。
   - **自研上位机 / 产测自动化**：直接对接公开的 [ProbeX USB 通信协议](docs/ProbeX-Protocol.zh-CN.md)。

HPM 板卡的 CDC 串口默认使用 115200 8N1，只有 akaLink Lite 要求 DTR 为高才能收发。固件每毫秒检查
连续 UART RX 的进度，USB 直接从 DMA 接收缓冲区发送。缓冲容量有限，若主机长时间
停读且对端无流控并持续发送，UART 可能发生溢出。

---

## 文档导航

| 文档 | 内容范围 |
|---|---|
| **[ProbeX USB 通信协议规格书](docs/ProbeX-Protocol.zh-CN.md)**（[English](docs/ProbeX-Protocol.md)） | 冻结的线协议帧格式、会话状态机、Control / RISC-V / Arm / Raw / WCH / SPI 命令参考、完整报文示例与物理层时序。 |
| **[GPIO/PIN 隧道 `0x12` 规格书](docs/ProbeX-GPIO-Protocol.md)** | 引脚租约、定时动作、边沿采集以及 GPIO + SPI 有序联用。 |
| **[ADC / DAC / PWM（`0x13–0x15`）](docs/ProbeX-Analog-PWM-Protocol.md) 与 [CAN（`0x16`）](docs/ProbeX-CAN-Protocol.md)** | 扩展外设隧道协议草案。 |
