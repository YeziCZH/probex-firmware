# ProbeX on Raspberry Pi Pico 2（RP2350）

实验移植，使用 Pico 2 的 Cortex-M33 核心 0、150 MHz 系统时钟和 USB Full Speed。构建目标是非无线版 Pico 2。当前通过交叉编译和离线测试，尚待实板验证。独立构建，不包含在 HPM 发布包中。

## 接线

仅接 **3.3 V 逻辑**，目标板独立供电并与探针共地。没有 VTref 检测、电平转换、目标供电或过压保护。下表为 Pico 2 排针，板尾三针 SWD 口用于调试 Pico 2 自身。

| Pico 2 | 排针脚号 | 目标板 |
|---|---|---|
| GP0 / UART0 TX | 1 | RX |
| GP1 / UART0 RX | 2 | TX |
| GND | 3 | GND |
| GP2 | 4 | JTAG TDI |
| GP3 | 5 | SWDIO / JTAG TMS |
| GP4 | 6 | SWCLK / JTAG TCK |
| GP5 | 7 | JTAG TDO |
| GP6 | 9 | 可选 nRESET，开漏，目标侧上拉 |

SWD 只需 GP3、GP4 和 GND。PIO0 SM0 执行 SWD 与四线 JTAG，支持 Arm、RISC-V JTAG 和 Raw JTAG。可请求 100 kHz、500 kHz 或 1 至 5 MHz 的整数档。每位用四个 PIO 周期，SWD 每 32 位、JTAG 每 16 位最多一组，组间时钟可停低。档位代表组内时钟，实际吞吐量受组间停顿影响。计时基于 1 µs 硬件计时器，协议周期数由微秒换算。

CDC 默认 115200 8N1，打开 DTR 接收目标日志。UART 使用前台轮询，长时间扫描可能丢字节，无硬件流控。暂未启用 cJTAG、WCH、SPI、GPIO 隧道和硬件定时采样。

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

## 首次验证

1. 先备份板内程序和数据。按住 BOOTSEL 插入 USB，松开后将 `firmware/build/pico2/probex.uf2` 复制到 RP2350 启动盘。这会覆盖原固件。需要恢复时可以再次按住 BOOTSEL 上电。
2. 配置完成后板载 LED 亮，USB 产品名为 `ProbeX Pico 2`，序列号以 `PXP2-` 开头，固件 profile ID 为 7。确认选中此探针，避免同 VID/PID 的其他探针被误用。
3. 断开调试客户端，安装 PyUSB 和 libusb 后运行 `python3 firmware/tests/pico2_usb_smoke.py`。它会新建会话，检查 HELLO、64/128/129 字节请求和固件信息。拔插后重复一次。
4. 首次连接目标从 100 kHz 开始。SWD 读取 DPIDR，JTAG 读取 IDCODE，再逐档升频。用逻辑分析仪核对 SWDIO 换向、TDO 采样与 nRESET 释放。串口单独验证时断开目标 UART，短接 GP0 和 GP1，关闭终端本地回显后测试。
