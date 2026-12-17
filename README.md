![ProbeX — Open USB protocol and portable debug firmware](firmware/docs/figures/probex-header.svg)

[简体中文](README.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [Porting guide](firmware/ports/template/README.md) · [Downloads](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX is an open USB protocol for communicating with debug probes.** Debuggers, programmers and test tools can share one communication layer across target architectures, scan chains and board peripherals. This repository provides the protocol specification and a portable C11 firmware core.

## How ProbeX works

### Portability across probes and targets

When a host connects, it asks the probe which interfaces, command sets and transfer limits it supports. A tool can adapt to a new probe without maintaining a feature table for every board.

Hosts can use commands specific to Arm, RISC-V or WCH targets, or issue raw JTAG and cJTAG scans for direct control of a scan chain. All of these operations share session management, request matching and error handling.

### Extensibility through independent tunnels

ProbeX groups related commands into logical tunnels. Each tunnel has its own identifier, version and command set. A board can expose SPI or GPIO alongside debugging without changing the meaning of existing debug commands.

To add a feature, firmware advertises a custom tunnel and supplies a handler through the [tunnel extension hooks](firmware/src/protocol/tunnel_dispatch.c). Clients that understand the new tunnel can discover and use it. Other clients can keep using the tunnels they know.

### Fewer USB round trips

A memory block read or register snapshot can take many bus transactions. The host submits the operation once. The probe performs those transactions locally and returns the results together. For continuous data such as RTT logs and timed samples, the probe can stream batches within the host’s negotiated receive limit.

## Where to start

- **Build a host client.** Read the [wire specification](firmware/docs/ProbeX-Protocol.md) for capability discovery, frame layouts, command examples and error handling.
- **Extend a peripheral.** See how [GPIO and SPI](firmware/docs/ProbeX-GPIO-Protocol.md) coordinate operation sequences and share pins.
- **Use an existing probe.** Check the [board and wiring guide](firmware/README.md) and [download a matching image](https://github.com/probex-embedded/probex-firmware/releases/latest).

## Bring ProbeX to another MCU

The [shared core](firmware/src/) handles sessions, command routing and target operations for Arm, RISC-V and WCH. A port supplies timing, interrupts and USB support through the [platform interface](firmware/src/pal/probex_pal.h). The [board interface](firmware/boards/board_hal.h) controls pins, electrical capabilities and scan operations.

Build the core as a static library with the [template port](firmware/ports/template/README.md). Set `CHERRYUSB_DIR` to a local CherryUSB checkout. This build needs no board SDK.

```sh
cmake -S firmware -B firmware/build/core -G Ninja \
  -DPROBEX_PORT=template -DPROBEX_CHERRYUSB_DIR="$CHERRYUSB_DIR"
cmake --build firmware/build/core --target probex_core
```

See the [Cortex-M7 example](firmware/ports/cortex_m7/README.md) for a cross-build. Run `./scripts/check_portability.sh` from `firmware/` to check feature combinations and run offline tests.

## Use a reference board

The current HPM53xx port includes HSLink Pro, akaLink Lite, ProbeX OB, HPM5300EVK and HPM5301EVK Lite. Check the [board and wiring guide](firmware/README.md) before choosing a [firmware image](https://github.com/probex-embedded/probex-firmware/releases/latest). On HSLink Pro, use the matching UF2 application to preserve CherryUF2.
