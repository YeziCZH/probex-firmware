![ProbeX — Open USB protocol and portable debug firmware](firmware/docs/figures/probex-header.svg)

[简体中文](README.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [Porting guide](firmware/ports/template/README.md) · [Downloads](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX is an open USB debug protocol. The host describes a task and the probe runs timing-sensitive operations close to the target.** This repository contains the protocol specification and a portable C11 firmware core.

## Why run debug tasks on the probe?

When the host requests each sample separately, USB latency and host scheduling affect the time between readings.

With ProbeX timed capture, the host sends the address, interval and sample count in one request. The probe schedules reads on its own clock and returns samples in batches. On supported targets, the CPU can keep running throughout the capture.

## How one protocol serves different probes

- **Fewer USB round trips.** For a memory block or register snapshot, the probe performs the individual target accesses locally and returns the results together.
- **Capabilities discovered at connection time.** Each probe reports its debug interfaces, transfer limits and optional peripherals. A single host tool can enable the features that each board supports.
- **Direct control when needed.** Use memory and register operations for routine debugging. FPGA tools and custom debug sequences can also drive a scan chain through raw JTAG or cJTAG scans.

Building a host client? The [wire specification](firmware/docs/ProbeX-Protocol.md) covers session setup, frame layouts, complete examples and error handling. Follow the [command dispatcher](firmware/src/protocol/tunnel_dispatch.c) to see how the firmware routes requests.

## Bring ProbeX to another MCU

The host speaks the same protocol across probe designs. The [shared core](firmware/src/) handles sessions, command routing and target operations for Arm, RISC-V and WCH. A port supplies timing, interrupts and USB support through the [platform interface](firmware/src/pal/probex_pal.h). The [board interface](firmware/boards/board_hal.h) controls pins, electrical capabilities and scan operations.

Build the core as a static library with the [template port](firmware/ports/template/README.md). Set `CHERRYUSB_DIR` to a local CherryUSB checkout. This build needs no board SDK.

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

See the [Cortex-M7 example](firmware/ports/cortex_m7/README.md) for a cross-build. Run `./scripts/check_portability.sh` from `firmware/` to check feature combinations and run offline tests.

## Use a reference board

The current HPM53xx port includes HSLink Pro, akaLink Lite, ProbeX OB, HPM5300EVK and HPM5301EVK Lite. Check the [board and wiring guide](firmware/README.md) before choosing a [firmware image](https://github.com/probex-embedded/probex-firmware/releases/latest). On HSLink Pro, use the matching UF2 application to preserve CherryUF2.
