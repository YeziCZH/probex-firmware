![ProbeX — Open USB protocol and portable debug firmware](firmware/docs/figures/probex-header.svg)

[简体中文](README.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [Porting guide](firmware/ports/template/README.md) · [Downloads](https://github.com/probex-embedded/probex-firmware/releases/latest) · [BSD-3-Clause](LICENSE)

**ProbeX is an open USB protocol for debug probes, with a portable C11 firmware core.** Build a host client, bring up a probe on your own MCU, or use an existing board to debug a target.

A debugger can ask the probe to read a block of memory, capture a register snapshot or sample a variable while the target runs. The probe executes the low-level wire transactions locally. If your tool needs direct control of a scan chain, it can send raw JTAG or cJTAG scans over the same connection.

## Your first 13 bytes

A host starts a session with `HELLO`. Here is a complete request that requests no optional features and advertises an 8,180-byte receive window.

```text
00 00 01 00 05 00 01 00   02 02 00 f4 1f
└──── 8-byte header ───┘   └─── body ───┘
```

The first byte selects the control tunnel. The probe echoes tag `01 00` so the host can match the reply. Once the handshake succeeds, ask the probe what it supports.

| Host request | What the client learns |
|---|---|
| `GET_FIRMWARE_INFO` | Which firmware and board profile are running |
| `ENUM_TUNNELS` | Which command sets are available, including optional SPI and GPIO |
| `GET_LIMITS` | How large a request or reply can be and how many requests to queue |
| `ENUM_DEBUG_TRANSPORTS` | Which target interfaces the probe can drive |

The [wire specification](firmware/docs/ProbeX-Protocol.md) includes request bytes, response layouts and error handling. For a working implementation, follow [frame dispatch](firmware/src/protocol/tunnel_dispatch.c) into the [control handler](firmware/src/protocol/tunnel_control.c).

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
