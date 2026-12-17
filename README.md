![ProbeX — Open USB protocol and portable debug firmware](firmware/docs/figures/probex-header.svg)

[简体中文](README.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [Porting guide](firmware/ports/template/README.md) · [Downloads](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX is an open USB debug protocol. The host describes a task and the probe runs timing-sensitive operations close to the target.** This repository contains the protocol specification and a portable C11 firmware core.

## Why run debug tasks on the probe?

Imagine a motor controller that occasionally misses a feedback update. A breakpoint changes the timing of the control loop. Reading a variable over USB one sample at a time makes the interval depend on host scheduling and USB latency.

On a probe and target that support timed capture, the host specifies the memory address, sampling interval and sample count. The probe reads the variable on its own clock and sends samples back in batches. The controller keeps running while the host plots what happened around the missed update.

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
