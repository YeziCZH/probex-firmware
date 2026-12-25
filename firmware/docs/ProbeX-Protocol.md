# ProbeX V2.0 Wire Protocol Specification (USB & TCP)

> **Protocol Baseline**: ProbeX Wire V2.0 (`PROBER_PROTOCOL_MAJOR = 2, MINOR = 0`) · **Revision**: v2.2 (2026-12-25) · **Language**: [简体中文](ProbeX-Protocol.zh-CN.md)<br>

---

## Table of Contents

- [1. Protocol Overview & Tunnel Index](#1-protocol-overview--tunnel-index)
  - [1.1 Stability & Extension Policy](#11-stability--extension-policy)
  - [1.2 Logical Tunnel Index](#12-logical-tunnel-index)
- [2. Transport Bindings (USB & TCP) & Common Frame Format](#2-transport-bindings-usb--tcp--common-frame-format)
  - [2.1 USB Bulk Transport Binding](#21-usb-bulk-transport-binding)
  - [2.2 TCP Stream & Dual-Transport Binding](#22-tcp-stream--dual-transport-binding)
  - [2.3 Common Application Frame Format](#23-common-application-frame-format)
  - [2.4 Status Codes & Error Payload Rules](#24-status-codes--error-payload-rules)
- [3. Session Lifecycle & Resource Arbitration](#3-session-lifecycle--resource-arbitration)
  - [3.1 Session States & Pre-HELLO Exemptions](#31-session-states--pre-hello-exemptions)
  - [3.2 Debug Transport Activation, Mutual Exclusion & Release](#32-debug-transport-activation-mutual-exclusion--release)
  - [3.3 Concurrency Gates & Reset Matrix](#33-concurrency-gates--reset-matrix)
- [4. Control Tunnel (`0x00` v2.0)](#4-control-tunnel-0x00-v20)
  - [4.1 Command Reference](#41-command-reference)
  - [4.2 Handshake, Limits & Diagnostics](#42-handshake-limits--diagnostics)
  - [4.3 Debug Transport Enumeration & Feature Flags](#43-debug-transport-enumeration--feature-flags)
  - [4.4 Electrical Control, Status LED & Native Debug Capabilities](#44-electrical-control-status-led--native-debug-capabilities)
- [5. Reference Attach & Memory Sequences (Full Wire Frames)](#5-reference-attach--memory-sequences-full-wire-frames)
  - [5.1 RISC-V JTAG / cJTAG](#51-risc-v-jtag--cjtag)
  - [5.2 Arm SWD](#52-arm-swd)
  - [5.3 Arm JTAG](#53-arm-jtag)
  - [5.4 WCH RVSWD](#54-wch-rvswd)
  - [5.5 WCH SDI](#55-wch-sdi)
- [6. RISC-V Debug Tunnel (`0x01` v1.31)](#6-risc-v-debug-tunnel-0x01-v131)
  - [6.1 Command Reference](#61-command-reference)
  - [6.2 Interface Discovery (`0x01`) & 128-bit Capability Mask](#62-interface-discovery-0x01--128-bit-capability-mask)
  - [6.3 DM (`0x05`), Hart Status, Triggers (`0x18–0x1B`), Reset (`0x2C`) & `FENCE.I` (`0x30`)](#63-dm-0x05-hart-status-triggers-0x180x1b-reset-0x2c--fencei-0x30)
  - [6.4 Memory Extensions: Exact, Streaming (`0x15–0x17`), Batch & Ring (`0x29–0x2A`)](#64-memory-extensions-exact-streaming-0x150x17-batch--ring-0x290x2a)
  - [6.5 Ordered CSR Batch (`0x39`)](#65-ordered-csr-batch-0x39)
  - [6.6 RV32 Native Debug Transactions (`0x3A`)](#66-rv32-native-debug-transactions-0x3a)
  - [6.7 SEGGER RTT (`0x31` / `0x38`) & Multi-Region Periodic Sampling (`0x2D`)](#67-segger-rtt-0x31--0x38--multi-region-periodic-sampling-0x2d)
- [7. Arm CoreSight Tunnel (`0x03` v1.1)](#7-arm-coresight-tunnel-0x03-v11)
  - [7.1 Command Reference](#71-command-reference)
  - [7.2 Cortex-M Core Register Batch (`0x09`)](#72-cortex-m-core-register-batch-0x09)
  - [7.3 Arm DFP Wire Batching (`0x0A` / `0x0B`) & SWJ Pins (`0x0D`)](#73-arm-dfp-wire-batching-0x0a--0x0b--swj-pins-0x0d)
  - [7.4 Cortex-M Native Debug Transactions (`0x0E`)](#74-cortex-m-native-debug-transactions-0x0e)
  - [7.5 Periodic Memory Read (`0x07`), SEGGER RTT (`0x08`) & Strict Paced Capture (`0x0F`)](#75-periodic-memory-read-0x07-segger-rtt-0x08--strict-paced-capture-0x0f)
- [8. Raw Scan & Peripheral Tunnels (`0x02` / `0x04` / `0x05` / `0x11`–`0x16`)](#8-raw-scan--peripheral-tunnels-0x02--0x04--0x05--0x110x16)
  - [8.1 Raw JTAG (`0x02`) & Raw cJTAG (`0x05`)](#81-raw-jtag-0x02--raw-cjtag-0x05)
  - [8.2 WCH Direct Tunnel (`0x04` v1.0)](#82-wch-direct-tunnel-0x04-v10)
  - [8.3 SPI Tunnel (`0x11` v1.3)](#83-spi-tunnel-0x11-v13)
  - [8.4 GPIO, Analog/PWM & CAN Tunnel Index](#84-gpio-analogpwm--can-tunnel-index)
- [Appendix A: Clock Frequency Steps & Divider Notes](#appendix-a-clock-frequency-steps--divider-notes)
- [Appendix B: Physical Wire Timing](#appendix-b-physical-wire-timing)
- [Appendix C: Reference Board Capability Matrix](#appendix-c-reference-board-capability-matrix)

---

## 1. Protocol Overview & Tunnel Index

### 1.1 Stability & Extension Policy

**The ProbeX V2.0 wire protocol is frozen.** Hosts use the V2.0 frame format starting from the very first `HELLO` request:

- **Frozen surface**: The 8-byte little-endian common frame header, maximum `8,180 B` body (`8,188 B` total frame), assigned tunnel IDs, opcodes, field layouts, status codes, and streaming reply semantics.
- **Backward-compatible extensions**: New features are introduced via new opcodes, new tunnels, or capability bits discovered after `HELLO`. Reserved fields must be sent as `0`. If a future minor revision appends fields to an existing reply, hosts must tolerate longer replies and ignore unknown trailing bytes (treating missing trailing bytes from older firmware as `0`).
- **Breaking changes**: Modifying existing field semantics requires incrementing `PROBER_PROTOCOL_MAJOR`.
- **Transport independence**: Application frames and tunnel commands are transport-agnostic. [Section 2.1](#21-usb-bulk-transport-binding) specifies the USB Bulk binding and [Section 2.2](#22-tcp-stream--dual-transport-binding) specifies the stream framing used by Ethernet and Wi‑Fi probes and local Unix proxies, along with TCP-specific behavior. All bindings reuse the same framing and commands while negotiating payload limits and queue depth via `HELLO` and `GET_LIMITS`.

### 1.2 Logical Tunnel Index

Actual available tunnels depend on firmware build features and board profile. Hosts must query `Control 0x02 (ENUM_TUNNELS)` rather than hardcoding tunnel presence.

| `tunnel_id` | Tunnel Name | Version | Spec Location / Purpose |
|---:|---|---:|---|
| `0x00` | Control | `2.0` | [Section 4](#4-control-tunnel-0x00-v20): session handshake, discovery, transport config, electrical & diagnostics |
| `0x01` | RISC-V Debug | `1.31` | [Section 6](#6-risc-v-debug-tunnel-0x01-v131): DTM/DMI, DM, register/CSR batches, memory/streams, triggers, RTT, sampling |
| `0x02` | Raw JTAG | `1.4` | [Section 8.1](#81-raw-jtag-0x02--raw-cjtag-0x05): IEEE 1149.1 4-wire JTAG packed & sequence scans |
| `0x03` | Arm CoreSight | `1.1` | [Section 7](#7-arm-coresight-tunnel-0x03-v11): SWD/JTAG DP/AP, MEM-AP, core register batch, DFP batching, native debug, capture |
| `0x04` | WCH Direct | `1.0` | [Section 8.2](#82-wch-direct-tunnel-0x04-v10): WCH SDI interface registers (`CPBR` / `CFGR` / `SHDWCFGR`) |
| `0x05` | Raw cJTAG | `1.4` | [Section 8.1](#81-raw-jtag-0x02--raw-cjtag-0x05): IEEE 1149.7 2-wire OScan1 scans and cJTAG primitives |
| `0x11` | SPI | `1.3` | [Section 8.3](#83-spi-tunnel-0x11-v13): multi-instance SPI master, DMA transfers, phased read/write, FPGA config I/O |
| `0x12` | GPIO/PIN | `1.1` | Separate spec: [ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md) |
| `0x13` | ADC | `1.0` (draft) | Separate spec: [ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#adc0x13) |
| `0x14` | DAC | `1.0` (draft) | Separate spec: [ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#dac0x14) |
| `0x15` | PWM | `1.0` (draft) | Separate spec: [ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md#pwm0x15) |
| `0x16` | CAN | `1.0` (draft) | Separate spec: [ProbeX-CAN-Protocol.md](ProbeX-CAN-Protocol.md) |

---

<a id="2-usb-transport-binding--common-frame-format"></a>

## 2. Transport Bindings (USB & TCP) & Common Frame Format

<a id="21-usb-enumeration--endpoints"></a>

### 2.1 USB Bulk Transport Binding

The probe enumerates as a USB 2.1 composite device (IAD `0xEF/0x02/0x01`, VID `0x34B7`, PID `0x8003`; hosts may also retain transitional recognition of legacy PID `0xE001`) with BOS and MS OS 2.0 descriptors for driverless WinUSB on Windows. Ethernet/dual-transport builds without a target UART expose only Interface `0`.

| USB Interface | Class & Interface String | Endpoints | Max Packet (HS / FS) | Notes |
|---|---|---|---|---|
| Interface `0` | Vendor Specific (`0xFF/0x00/0x00`)<br>`ProbeX WinUSB Tunnel` | Bulk OUT `0x02`<br>Bulk IN `0x81` | 512 B / 64 B | Carries all ProbeX application frames |
| Interface `1–2` | CDC ACM Virtual Serial<br>`ProbeX Target UART` | Interrupt IN `0x85`<br>Bulk OUT `0x04`<br>Bulk IN `0x83` | 512 B / 64 B | Independent serial bridge, isolated from debug endpoints (omitted on builds without CDC) |

- **Framing & Zero-Copy Borrowing**: Application frames may span multiple USB packets or be coalesced into one OUT transfer, but **hosts are strongly advised to submit one complete frame per Bulk OUT transfer**. Single-frame submissions let the firmware borrow directly from the USB RX ring with zero copy; split frames fall back to a reassembly buffer and increment `rx_copy_fallbacks`.
- **ZLP Rule**: If a Bulk OUT transfer length is an exact multiple of the endpoint max packet size (512 B HS / 64 B FS), the host must append a Zero-Length Packet (ZLP). **An `8,188 B` max frame spans 16 HS packets with a 508 B final packet, avoiding ZLP overhead.** On Bulk IN, ZLP only marks transfer termination.
- **Pipelining Depth**: Query `Control 0x05 (GET_LIMITS)` (`max_in_flight = 1` on IN, `recommended_queue_depth = 2` for outstanding host requests). Concurrent requests must carry distinct non-zero `tag` values.
- **Multi-Frame Bulk IN Coalescing**:
  - *Optional OScan1 reply pairing*: A host able to consume multiple independently framed replies from one Bulk IN may request `HELLO.options & 0x01`. Only the echoed bit enables pairing. For consecutive complete OScan1 EXECUTEs (tunnel `0x05`, opcode `0x02`, 1–256 cycles) in one OUT, the probe may append a second reply to the first, without padding. Each frame carries its own header, tag, length and status. Advance by `8 + body_length` bytes. The probe never waits for a second request. Hosts must also accept individual replies, including at slow clocks. This option does not change stream framing.
  - *High-rate Arm sample streams (`Arm 0x10`)*: On dual-core Full-Speed probes (e.g., Pico 2 RP2350), `Arm 0x10` encoding 4 at ≥ 250 kS/s may coalesce up to 5 independently framed `STREAM` blocks into one Bulk IN transfer. Always advance by `8 + payload_length` rather than assuming one frame per USB transfer.
- **EP0 Protection**: The USB stack validates `SET_CONFIGURATION` direction, value, index, and length; malformed requests return EP0 STALL without tearing down an active debug session.

![USB packets and ProbeX application frame boundaries](figures/usb-packets-en.svg)

### 2.2 TCP Stream & Dual-Transport Binding

Network-enabled probes (`probex-firmware-eth` over Ethernet, `probex-firmware-esp` over Wi‑Fi) and local stream proxies (`unix://`) carry raw **ProbeX V2.0** application frames directly over a byte stream with **no extra length prefix or encapsulation**:

- **Endpoint & Socket Options**:
  - Default IPv4 TCP port is **`7799`** (host URI `tcp://<host>:<port>`).
  - Both probe and host **must disable Nagle's algorithm (`TCP_NODELAY`)** so short control/SWD/DMI frames do not stall behind delayed ACKs.
  - **Stream Framing**: A single `read()`/`recv()` may return a partial header, a partial body, or multiple concatenated frames. Hosts must read the 8-byte header first, decode `payload_length` (little-endian `u16` at offset 4, bounded by the negotiated payload limit), and then read exactly `payload_length` body bytes.
  - **Payload Limit Negotiation**: Constrained targets may advertise a smaller `probe_payload_max` in `HELLO` and `GET_LIMITS` (for example, `4,092 B` on ESP32-C6 vs `8,180 B` on HPM5E00EVK). Hosts must always honor `min(host_rx_max, probe_payload_max)`.
- **Single-Client Exclusivity & Watchdogs**:
  - Only **one** TCP client may own the probe session at a time. Additional incoming connections are rejected (`tcp_abort`) while a session is active, resetting, or owned by USB.
  - **Handshake & Stall Watchdog (`5 s`)**: After TCP accept (and after a successful `Control 0x09 RESET_SESSION`), the client must complete `Control 0x01 HELLO` within **5 seconds**. The probe also aborts the connection and resets session state if an incomplete request frame receives no further bytes for 5 seconds, if outbound data remains unacknowledged/stalled for 5 seconds, or if the network link drops.
  - **TCP Keepalive**: Enabled on the probe side with `10 s` idle, `3 s` interval, and `3` probes to reclaim dead peers and release target pins.
- **TCP-Specific Command & Coalescing Behavior**:
  - **`Control 0x0A (ENTER_BOOTLOADER)`**: Rejected/unsupported on TCP sessions (the TCP transport refuses to submit replies with a pending bootloader reboot).
  - **ESP32-C6 RISC-V read reply batching**. In `probex-firmware-esp`, if the TCP RX ring already holds the next complete request with the same opcode (`0x03 DMI_READ`, `0x07 GET_HART_STATUS`, `0x10 READ_REGISTER`, or `0x1C READ_REGISTERS_BATCH`), the firmware can defer output for the current complete reply of up to 128 B using `TCP_WRITE_FLAG_MORE`. Pending output is flushed after about `2 ms`. Hosts continue to parse the byte stream using application frame headers.
- **Dual-Transport Ownership Arbitration (USB + TCP)**:
  - On probes exposing both USB Bulk and TCP simultaneously, both transports share one protocol engine and target debug pins, with strict mutual exclusion:
    1. **Acquisition**: USB enumeration alone does **not** claim ownership. The first TCP connection or the first USB Bulk OUT request claims the probe.
    2. **Exclusion**: While TCP owns the probe, USB Bulk OUT completions are dropped and queued USB RX is flushed before re-opening USB after TCP cleanup. While USB owns the probe, incoming TCP connections are aborted.
    3. **USB Release**: Because USB has no socket-close notification, USB releases ownership (resetting the protocol engine and flushing queued USB RX) upon any of: (a) a successful `Control 0x09 RESET_SESSION` reply draining, (b) a USB bus reset or disconnect, or (c) **30 seconds of USB inactivity** outside active streams and reset transactions. Hosts that detect a dual-transport USB probe (e.g., `PXETH-` / `ProbeX Ethernet`) should send `RESET_SESSION` on close to return ownership immediately.
    4. **Fresh Handshake**: Any host taking over after an ownership handoff must perform a fresh `HELLO`.
- **Security Notice**: TCP port `7799` transmits **unencrypted, unauthenticated** ProbeX frames. Use only on isolated lab networks; never expose or port-forward it to untrusted networks.

<a id="22-common-application-frame-format"></a>
<a id="52-应用层帧格式与状态码"></a>

### 2.3 Common Application Frame Format

Each frame consists of a fixed **8-byte header** followed by **0–8,180 bytes of payload (Body)**, up to **8,188 bytes** total. All multi-byte integers are **little-endian** unless explicitly specified as wire-ordered (e.g., SPI address bytes).

| Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 1 | `tunnel_id` | Target logical tunnel ID, see [Section 1.2](#12-logical-tunnel-index) |
| `1` | 1 | `flags` | `bits[1:0]` class: `0`=REQ, `1`=RESP, `2`=EVENT, `3`=STREAM; `bit[2] (0x04)`=ERROR; `bit[3] (0x08)`=MORE; `bits[7:4]` **must be 0** (non-zero reserved bits are rejected) |
| `2` | 2 | `tag` | Host-assigned correlation tag (`1–65535`; `0` is invalid for requests). RESP and STREAM frames echo the originating `tunnel_id`, `opcode`, and `tag` |
| `4` | 2 | `payload_length` | Body length in bytes following the 8 B header (`0–8,180`) |
| `6` | 1 | `opcode` | Tunnel-specific command opcode |
| `7` | 1 | `aux` | **REQ**: Logical instance number (`instance`) for SPI (`0x11`) and GPIO (`0x12`); must be `0` for all other tunnels.<br>**Host STREAM / EVENT**: `0`.<br>**RESP / Device STREAM**: Status code `probex_status_t` (`0x00` = `OK`) |

#### Standard `flags` Combinations

| `flags` | Symbolic Value | Direction & Meaning |
|---:|---|---|
| `0x00` | `REQ` | Standard host request, or opening frame of RISC-V stream write (`0x17`) |
| `0x01` | `RESP` | Successful device response |
| `0x05` | `RESP \| ERROR` | Error device response (`aux` holds non-zero status) |
| `0x0B` | `STREAM \| MORE` | Intermediate device stream/capture chunk |
| `0x03` | `STREAM` | Normal terminal device stream chunk, or host continuation fragment for `0x17` |
| `0x07` | `STREAM \| ERROR` | Abnormal terminal device stream frame (`aux` holds error status) |

#### Write Payload Alignment Conventions

To support word-aligned DMA/memcpy on the probe MCU, bulk memory write commands align data offsets as follows:

| Command | Body Metadata | Write Data Start (Frame Offset) |
|---|---|---:|
| RISC-V generic / explicit-path writes (`0x13`/`0x1F`/`0x28`/`0x2F`) | 11 B header + 1 B zero pad (`body[11]=0`) | `+20` |
| Arm MEM-AP block write (`Arm 0x04`) | 12 B naturally aligned header | `+20` |
| RISC-V stream write (`0x17`) | Fragment header + 1 B trailing zero pad | `+40` |

<a id="23-status-codes--error-payload-rules"></a>

### 2.4 Status Codes & Error Payload Rules

#### Status Codes (`probex_status_t`)

| Code | Name | Meaning |
|---:|---|---|
| `0x00` | `OK` | Success |
| `0x01` | `UNSUPPORTED_OPCODE` | Opcode not supported by tunnel or current transport |
| `0x02` | `INVALID_ARGUMENT` | Invalid argument (unsupported clock, misaligned address, out-of-range value, non-zero reserved bit) |
| `0x03` | `INVALID_STATE` | Disallowed in current session or target state (e.g., pre-`HELLO`, hart not halted, RTT descriptor modified) |
| `0x04` | `BUSY` | Probe or target busy (active stream/capture/reset transaction, or SWD `WAIT`) |
| `0x05` | `TIMEOUT` | Target transaction, wire wait, or paced deadline timed out |
| `0x06` | `CANCELLED` | Operation cancelled (host cancel, reset, or prior batch failure) |
| `0x07` | `RESOURCE_CONFLICT` | Pin or shared peripheral ownership conflict |
| `0x08` | `IO_FAULT` | Low-level wire I/O failure (parity error, SWD `FAULT`, target unresponsive) |
| `0x09` | `LENGTH_MISMATCH` | Request body length mismatch, or header `payload_length > 8,180` |
| `0x0A` | `NOT_CONFIGURED` | Debug transport not configured or not attached |
| `0x0B` | `SAFETY_INTERLOCK` | Safety interlock tripped (e.g., VTref loss or voltage mismatch) |
| `0x0C` | `OVERFLOW` | Reply exceeds negotiated host limit or device TX buffers exhausted |
| `0x0D` | `UNAVAILABLE` | Tunnel, board feature, or target resource (e.g., FPU) unavailable |
| `0x0E` | `VERSION_MISMATCH` | Incompatible protocol major version |
| `0x0F` | `INTERNAL_FAULT` | Firmware internal error |

#### Non-Empty Error Payloads & Session-Level Framing Faults

Most error responses carry an empty body, except for the following structured cases that host parsers must handle:

1. **Session-Level Framing Fault (`SESSION_FAULT`)**: If a malformed header (such as `payload_length > 8,180`) breaks frame synchronization, the firmware emits one session-level feedback frame before resetting the session:
   - Header: `tunnel_id = 0x00`, `flags = 0x05 (RESP | ERROR)`, `tag = 0x0000`, `payload_length = 0`, `opcode = 0x00`, `aux = 0x09 (LENGTH_MISMATCH)`.
   - The firmware then flushes RX and resets session state. Hosts receiving `tag = 0, opcode = 0x00` must treat the session as reset and re-run `HELLO`.
2. **Pin Ownership Conflict (`0x07 RESOURCE_CONFLICT`)**: When a debug tunnel (`0x01`–`0x05`) is blocked because SPI instance `0` holds the shared pins, the error body carries 2 bytes `[owner_tunnel_id:u8, owner_instance:u8]` (e.g., `11 00`).
3. **Partial-Result Error Replies**:
   - `Control 0x21 (CONFIGURE)` still returns the 12 B current transport status when clock/transport configuration fails.
   - `Arm 0x01/0x02` may return a 1 B or 4 B ACK on wire failure; `Arm 0x09/0x0B` preserve completed item results on mid-batch failure.
   - `RISC-V 0x03/0x04` (DMI) may include a 1 B raw DMI response code; `0x1C/0x1D/0x39`, Exact memory operations, and `0x30 FENCE.I` preserve per-item or stage progress in the body.

> [!WARNING]
> **Write Timeout Recovery**: If a memory write, register write, or RTT down-write returns `TIMEOUT (0x05)` or is interrupted by USB disconnect, part of the write may already have reached the target. Always read back or inspect target state before retrying non-idempotent regions.

---

## 3. Session Lifecycle & Resource Arbitration

### 3.1 Session States & Pre-HELLO Exemptions

```mermaid
stateDiagram-v2
    [*] --> Uninitialized : Power-on / USB Reset / RESET_SESSION / SESSION_FAULT
    Uninitialized --> Ready : Control 0x01 HELLO (OK)
    Ready --> TransportActive : Control 0x21 CONFIGURE / Arm 0x01,0x06,0x0C
    TransportActive --> Streaming : RISC-V 0x15,0x17,0x2D / Arm 0x0F
    Streaming --> TransportActive : Stream Complete / CANCEL / ABORT
    TransportActive --> Ready : Control 0x23 RELEASE
    Ready --> Uninitialized : Control 0x09 RESET_SESSION / USB Disconnect
```

While `Uninitialized` (before `HELLO` succeeds), **only three Control commands are permitted**; all other commands return `0x03 INVALID_STATE`:

- `Control 0x01 (HELLO)`: Establishes or re-establishes the session and returns an incremented `nonce`.
- `Control 0x07 (GET_SESSION_NONCE)`: Reads the current `nonce` (`0` before `HELLO`), allowing hosts to detect unexpected probe resets.
- `Control 0x09 (RESET_SESSION)`: Explicitly resets session state.

### 3.2 Debug Transport Activation, Mutual Exclusion & Release

Only one physical debug transport may be active at a time:

| `kind` | Transport | Activation / Attach Entry | Release Entry | Notes |
|---:|---|---|---|---|
| `0x01` | RISC-V JTAG | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | Enables `0x01` (RISC-V) and `0x02` (Raw JTAG) |
| `0x02` | RISC-V cJTAG | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | Enables `0x01` (RISC-V) and `0x05` (Raw cJTAG) |
| `0x03` | Arm SWD | No `0x21` needed; send `Arm 0x01`/`0x02`/`0x0B` with `clock_hz` | `Control 0x23 (RELEASE)` | Automatically reuses MEM-AP batch state across queued reads |
| `0x04` | Arm JTAG | `Arm 0x06` or `Arm 0x0C` | `Control 0x23 (RELEASE)` | Subsequent Arm commands must match the attached `clock_hz`; blocks RISC-V tunnel (`RESOURCE_CONFLICT`) |
| `0x05` | WCH SDI | `Control 0x21 (CONFIGURE)` | `Control 0x23 (RELEASE)` | Enables `0x01` (RISC-V) and `0x04` (WCH Direct) |
| `0x06` | WCH RVSWD | `Control 0x21 (CONFIGURE)`, `mode=0` (short frame) | `Control 0x23 (RELEASE)` | Enables `0x01` (RISC-V); `0x04` unsupported |

### 3.3 Concurrency Gates & Reset Matrix

#### Request Admission While Active

| Active State | Permitted Requests | Rejected Requests Return |
|---|---|---|
| **Arm strict capture (`Arm 0x0F`) active** | `Control 0x09 (RESET_SESSION)`, eligible RTT up-channel reads, and continuous capture stop (see §7.5) | `0x04 BUSY` |
| **RISC-V paced capture (`0x2D`) active** | `Control` commands except `0x21 (CONFIGURE)`, and `RISC-V 0x16 (CANCEL)` | `0x04 BUSY` |
| **RISC-V reset transaction (`0x2C`) active** | `RISC-V 0x2C` only; in Recovery phase, `HELLO` / `RESET_SESSION` / `ENTER_BOOTLOADER` may take over | `0x04 BUSY` |
| **GPIO timed sequence running** | `GPIO` and `Control` commands | `0x04 BUSY` |
| **Any GPIO lease held** | Normal debug commands allowed; starting `Arm 0x0F` or `RISC-V 0x22/0x23/0x2D` is blocked | `0x04 BUSY` |
| **SPI instance `0` open** | `Control` / `SPI` / `GPIO` allowed; debug tunnels (`0x01`–`0x05`) blocked | `0x07 RESOURCE_CONFLICT` (Body: `11 00`) |
| **Abandoned USB IN frame (host read timeout)** | Autonomous stream/capture aborts only the stream (session survives); non-stream frame triggers full session reset | — |

#### Reset & Cleanup Scope

| Trigger | Release Debug Pins | Abort Streams / Capture | Close All SPI | Release GPIO Leases | Clear Arm Native / SWJ | Re-`HELLO` Required |
|---|:---:|:---:|:---:|:---:|:---:|:---:|
| `Control 0x23 (RELEASE)` | Yes | RISC-V paced only | No | No | Arm JTAG only | No |
| `Control 0x01 (HELLO)` | Yes | Yes | Yes | Yes | Yes | Is handshake |
| `Control 0x09 (RESET_SESSION)` | Yes | Yes | Yes | Yes | Yes | **Yes** |
| `Control 0x27` preset change (`reconnect=1`) | Yes | Yes | Yes | Yes | Yes | **Yes** (resets CDC bridge) |
| USB reset / disconnect / `SESSION_FAULT` | Yes | Yes | Yes | Yes | Yes | **Yes** |

---

## 4. Control Tunnel (`0x00` v2.0)

<a id="53-会话握手与能力发现"></a>

### 4.1 Command Reference

Recommended discovery sequence: `HELLO` → `GET_FIRMWARE_INFO` → `ENUM_TUNNELS` → `GET_LIMITS` → `ENUM_DEBUG_TRANSPORTS` (plus optional `GET_NATIVE_DEBUG_CAPS` and `ELECTRICAL`).

| Opcode | Command | Request Body | Success Response Body |
|---:|---|---|---|
| `0x01` | `HELLO` | `min_major:u8, max_major:u8, options:u8, host_rx_max:u16` | `major:u8, minor:u8, options:u8, probe_payload_max:u16, nonce:u32, timebase_hz:u32` (13 B) |
| `0x02` | `ENUM_TUNNELS` | Empty | `count:u8, [tunnel_id:u8, major:u8, minor:u8][count]` |
| `0x05` | `GET_LIMITS` | Empty | `req_max:u16, resp_max:u16, max_in_flight:u8, recommended_queue_depth:u8` (6 B) |
| `0x06` | `GET_STATS` | Empty | `rx_frames:u32, tx_frames:u32, session_faults:u32` (12 B) |
| `0x07` | `GET_SESSION_NONCE` | Empty | `nonce:u32` (4 B; allowed before `HELLO`) |
| `0x08` | `GET_USB_DIAGNOSTICS` | Empty | 11 × `u32` counters (44 B, see Section 4.2) |
| `0x09` | `RESET_SESSION` | Empty | Empty (resets session after reply; allowed before `HELLO`) |
| `0x0A` | `ENTER_BOOTLOADER` | Optional `destination:u8` (empty or `1`=ROM USB HID ISP, `2`=UF2 Bootloader) | Empty (releases pins, reboots after reply; UF2 returns `BUSY` if RISC-V stream active; unsupported over TCP) |
| `0x0B` | `GET_FIRMWARE_INFO` | Empty | `format:u8(1), profile:u8, ver_len:u8, sha_len:u8, utc_len:u8` + ASCII strings + optional `hw_major:u8, hw_minor:u8, hw_patch:u8` |
| `0x0C` | `GET_CDC_STATS` | Empty | 11 × `u32` counters (44 B, see Section 4.2) |
| `0x0D` | `FAULT_RECORD` | `action:u8` (`0`=read, `1`=read & clear) | `present:u8`; if `present=1`, followed by `cause:u32, pc:u32, trap_value:u32` (13 B) |
| `0x20` | `ENUM_DEBUG_TRANSPORTS` | Empty | `count:u8(6), reserved:u8[3], records[6]` (24 B each, 148 B total) |
| `0x21` | `CONFIGURE` | `kind:u8, mode:u8(0), reserved:u16(0), clock_hz:u32` (8 B) | `active_kind:u8, mode:u8, reserved:u16(0), generation:u32, clock_hz:u32` (12 B) |
| `0x22` | `STATUS` | Empty | `configured:u8, kind:u8, flags:u8, reserved:u8(0), generation:u32, clock_hz:u32` (12 B) |
| `0x23` | `RELEASE` | Empty | Empty |
| `0x27` | `ELECTRICAL` | Subcommand `0x00` caps / `0x01` status / `0x02 <preset:u8>` set preset | See [Section 4.4](#44-electrical-control-status-led--native-debug-capabilities) |
| `0x28` | `STATUS_LED_BRIGHTNESS` | Empty to read, `<percent:u8>` (`0–100`) to set | `percent:u8` (1 B); `UNAVAILABLE` if unsupported |
| `0x29` | `GET_STATUS_LED_STATE` | Empty | `state:u8` (`0`=off, `1`=waiting/amber, `2`=ready/green, `3`=fault/red) · [akaLink Lite LED patterns](../README.md#akalink-lite) |
| `0x2A` | `GET_NATIVE_DEBUG_CAPS` | Empty | `version:u8(1), cortex_m_links:u8, rv32_links:u8, reserved:u8(0), cortex_m_actions:u32, rv32_actions:u32` (12 B) |

> Note: Diagnostic trace builds may expose internal opcode `0x1E`, which is outside the public protocol surface.

### 4.2 Handshake, Limits & Diagnostics

- **`HELLO (0x01)`**:
  - Send `min_major = max_major = 2`, `options = 0x00`, `host_rx_max ≥ 256`. Effective response cap is `min(host_rx_max, probe_payload_max)`.
  - Standard request frame (`tag=1`, `host_rx_max=8180`): `00 00 01 00 05 00 01 00 02 02 00 F4 1F`.
  - `timebase_hz` reports the monotonic timer frequency (e.g., `HPM_MCHTMR`); `nonce` increments on every handshake.
- **`GET_LIMITS (0x05)`**: `req_max` (`8180`), `resp_max` (`8180`), `max_in_flight` (`1`), `recommended_queue_depth` (`2`; `0` means undeclared).
- **`GET_USB_DIAGNOSTICS (0x08)`** (44 B, 11 × `u32`): `vendor_out_retries`, `cdc_out_retries`, `vendor_zlp_retries`, `cdc_zlp_retries`, `vendor_tx_watchdogs`, `cdc_tx_watchdogs`, `uptime_ms`, `usb_resets`, `usb_disconnects`, `reset_flags`, `rx_copy_fallbacks`.
- **`GET_CDC_STATS (0x0C)`** (44 B, 11 × `u32`): `usb_to_uart_bytes`, `uart_to_usb_bytes`, `uart_rx_dropped_bytes`, `usb_out_backpressure_events`, `uart_rx_overrun_errors`, `uart_rx_framing_errors`, `uart_rx_parity_errors`, `uart_rx_break_events`, `dma_rx_errors`, `dma_tx_errors`, `line_coding_errors`.
- **`GET_FIRMWARE_INFO (0x0B)`**: `format = 1`; board `profile` IDs are listed in [Appendix C](#appendix-c-reference-board-capability-matrix). Boards with a non-zero hardware revision append 3 bytes (`major, minor, patch`) after the three ASCII strings.
- **USB Serial Number**: Derived from OTP/chip UID (falling back to OTP die trace on HPM parts if all-0 or all-1; omitted if blank). Standard format is `PX<Type>-<ID>` where `<Type>` identifies the product family (`OB`, `LITE`, `P2`, `ETH`) and `<ID>` is an 8-character uppercase CRC-32/ISO-HDLC over big-endian UID words. The ESP32-C6 Wi-Fi probe separately uses `PXESP-` followed by the last three bytes of its STA MAC as six uppercase hex digits.

### 4.3 Debug Transport Enumeration & Feature Flags

Full `0x20 ENUM_DEBUG_TRANSPORTS` request frame: `00 00 02 00 00 00 20 00`. Response contains a 4 B header (`count:u8, reserved:u8[3]`) followed by `count` 24-byte records:

| Record Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 1 | `kind` | `1`=RISC-V JTAG, `2`=RISC-V cJTAG, `3`=Arm SWD, `4`=Arm JTAG, `5`=WCH SDI, `6`=WCH RVSWD |
| `1` | 1 | `available` | `1` if compiled and supported; when `0`, remaining fields are zero |
| `2` | 1 | `flags` | Transport feature bitmap (see below) |
| `3` | 1 | `reserved` | Always `0` |
| `4` | 4 | `max_hz` | Nominal maximum frequency in Hz |
| `8` | 16 | `freq_bitmap` | 128-bit bitmap (`u32[4]`): `bit 0`=sub-MHz supported, `bits 1–100`=1–100 MHz, `bits 101–112`=12 sub-MHz steps in [Appendix A](#appendix-a-clock-frequency-steps--divider-notes) order |

#### Transport Feature Flags (`flags:u8`)

| Transport | Bit Definitions |
|---|---|
| **Arm SWD / Arm JTAG** | `bit 0`: DP/AP (`0x01/0x02`) · `bit 1`: MEM-AP block (`0x03/0x04`) · `bit 3`: board `nRESET` (`0x05`) · `bit 4`: periodic read (`0x07`) · `bit 5`: SEGGER RTT (`0x08`) · `bit 7`: core register batch (`0x09`)<br>(`0xB3` without `nRESET`, `0xBB` with `nRESET`) |
| **WCH SDI** | `bit 0` (`0x01`): supports `WCH Direct 0x01/0x02` |
| **WCH RVSWD** | `bit 0` (`0x01`): short-frame mode (long-frame `mode=1` returns `0x02`) |

#### `Control 0x22 (STATUS)` Flags (Offset 2)

Valid only when **WCH SDI** is active (zero for all other transports): `bit 0`=Bypass Read, `bit 1`=Bypass Write, `bit 2`=`DATA0` batching.

### 4.4 Electrical Control, Status LED & Native Debug Capabilities

#### Electrical Control (`0x27 ELECTRICAL`)

| Subcommand | Request Body | Success Response Body | Notes |
|---|---|---|---|
| `0x00` Capabilities | `00` | `version:u8(2), flags:u8, default_preset:u8, reserved:u8(0), preset_mask:u16, min_vref_mv:u16, max_vref_mv:u16` (10 B) | `flags` bits 0–3: VREF measurement, loss detection, read status, set preset. `preset_mask` bit `n` indicates support for preset `n` |
| `0x01` Read Status | `01` | `preset:u8, flags:u8, vref_mv:u16, io_mv:u16` (6 B) | `flags` bits 0–2: VREF valid, voltage matched, port enabled; returns `UNAVAILABLE` if unsupported |
| `0x02` Set Preset | `02 <preset:u8>` | `preset:u8, flags:u8` (2 B) | `flags` bit 0=1 indicates session reset after reply (host must re-`HELLO`). Poll `0x01` to confirm voltage settle. Returns `BUSY` during active RISC-V streams |

- **Voltage Presets (`preset`)**: `0`=3.3 V, `1`=1.8 V, `2`=5.0 V, `3`=1.2 V, `4`=2.5 V, `5`=Auto-follow VREF.

On **akaLink Lite** (profile 6), J103 pin 1 supplies the SN74LVC1T45 B side directly. The probe-side 3.3 V supply is internal. The target side follows VTref in hardware (1.7–5.0 V). A read-only Auto descriptor has `default_preset=5`, `preset_mask=0x0020` and flag bit 3 clear. Derive this behavior from the descriptor even if the board identity is unknown.

- Capabilities body (hex) is `02 07 05 00 20 00 A4 06 88 13`.
- Status uses preset 5. The target-side `io_mv` mirrors valid `vref_mv`, including out-of-range measurements, and is zero when invalid. Check the matched and enabled flags separately. A valid, matched and enabled 1.8 V response body is `05 07 08 07 08 07`.
- Setting a preset returns `UNAVAILABLE`, including attempts to set Auto. There is no programmable target supply.

#### Native Debug Capabilities (`0x2A GET_NATIVE_DEBUG_CAPS`)

Callable immediately after `HELLO` without attaching to a target. Bit `kind - 1` in `cortex_m_links` / `rv32_links` maps to transport `kind` (e.g., `bit 0`=RISC-V JTAG, `bit 1`=cJTAG, `bit 2`=Arm SWD, `bit 3`=Arm JTAG, `bit 4`=WCH SDI, `bit 5`=WCH RVSWD).

- **`cortex_m_actions`**: `bits 1–11` correspond to `Arm 0x0E` actions `1–11`. Bit 12 advertises the APv2 extensions in Section 7.4.
- **`rv32_actions`**: `bits 0–6` correspond to `RISC-V 0x3A` actions `0–6`; `bits 7–11` correspond to base RISC-V opcodes `0x07` (hart status), `0x08` (halt), `0x09` (resume), `0x0A` (step), `0x0C` (wait stop). Bits 12–15 advertise STOP_SNAPSHOT (0x3C), WAIT_STOP_SNAPSHOT (0x3E), DM_READV (0x3B) and DM_WALK (0x3D), respectively. Only available JTAG, cJTAG and direct DM links qualify. Older firmware may omit these bits. Check the attached interface before using fused commands.

---

## 5. Reference Attach & Memory Sequences (Full Wire Frames)

- **Legend**: `C`=Control (`0x00`), `R`=RISC-V Debug (`0x01`), `A`=Arm CoreSight (`0x03`), `W`=WCH Direct (`0x04`). Blue arrows denote USB transactions; green arrows denote target wire transactions.
- **Common Preamble**: Every session begins with `HELLO` and `ENUM_DEBUG_TRANSPORTS` (shown below), followed by a transport-specific sequence.
- **Frame Format**: Every table below shows **complete application frames including the 8-byte header**, ending with representative error branches (`flags=0x05`).

![Common USB handshake and transport discovery](figures/usb-common-en.svg)

### 5.1 RISC-V JTAG / cJTAG

![RISC-V JTAG and cJTAG attach and memory sequence](figures/usb-riscv-jtag-en.svg)

Configure `kind=01` (JTAG) or `kind=02` (cJTAG) via `Control 0x21`, then issue `RISC-V 0x01` and `RISC-V 0x05`. If `0x21` fails due to an invalid frequency, the error response still carries the 12 B current configuration. Example uses 30 MHz, 32-bit access, address `0x00200010`.

| Operation | OUT Frame (Full) | IN Frame (Full) |
|---|---|---|
| Configure JTAG, 30 MHz | `00 00 02 00 08 00 21 00 01 00 00 00 80 C3 C9 01` | `00 01 02 00 0C 00 21 00 01 00 00 00 01 00 00 00 80 C3 C9 01` |
| Get JTAG DTM Info | `01 00 03 00 00 00 01 00` | `01 01 03 00 29 00 01 00 01 1F 01 01 00 00 00 FF 9F 0F F8 3D 56 00 10 71 70 00 00 01 07 07 00 00 20 FF 9F 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| Configure cJTAG, 30 MHz | `00 00 04 00 08 00 21 00 02 00 00 00 80 C3 C9 01` | `00 01 04 00 0C 00 21 00 02 00 00 00 01 00 00 00 80 C3 C9 01` |
| Get cJTAG DTM Info | `01 00 05 00 00 00 01 00` | `01 01 05 00 29 00 01 00 01 1F 02 01 00 00 00 FF 9F 0F F8 3D 56 00 10 71 70 00 00 01 07 07 00 00 20 FF 9F 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| Query & Init DM | `01 00 06 00 00 00 05 00` | `01 01 06 00 1C 00 05 00 02 01 00 00 00 00 82 03 00 00 02 00 00 08 07 04 00 20 0B 00 00 00 02 08 20 07 00 00` |
| Read 1 × 32-bit Word | `01 00 07 00 0B 00 12 00 04 01 00 10 00 20 00 00 00 00 00` | `01 01 07 00 04 00 12 00 78 56 34 12` |
| Write 1 × 32-bit Word | `01 00 08 00 10 00 13 00 04 01 00 10 00 20 00 00 00 00 00 00 EF CD AB 89` | `01 01 08 00 00 00 13 00` |
| *Error*: invalid `width=3` | `01 00 09 00 0B 00 12 00 03 01 00 10 00 20 00 00 00 00 00` | `01 05 09 00 00 00 12 02` |
| *Error*: invalid 24 MHz JTAG | `00 00 0A 00 08 00 21 00 01 00 00 00 00 36 6E 01` | `00 05 0A 00 0C 00 21 02 00 00 00 00 00 00 00 00 00 00 00 00` |
| Release Transport | `00 00 0B 00 00 00 23 00` | `00 01 0B 00 00 00 23 00` |

### 5.2 Arm SWD

![Arm SWD attach and memory sequence](figures/usb-arm-swd-en.svg)

| Operation | OUT Frame (Full) | IN Frame (Full) |
|---|---|---|
| Probe SWD & Read `DPIDR` (30 MHz) | `03 00 02 00 04 00 01 00 80 C3 C9 01` | `03 01 02 00 08 00 01 00 01 00 00 00 77 24 A0 6B` |
| `ABORT` Clear Sticky Errors | `03 00 03 00 0C 00 02 00 80 C3 C9 01 00 00 00 00 1E 00 00 00` | `03 01 03 00 04 00 02 00 01 00 00 00` |
| `SELECT` DP Bank 0 | `03 00 04 00 0C 00 02 00 80 C3 C9 01 08 00 00 00 00 00 00 00` | `03 01 04 00 04 00 02 00 01 00 00 00` |
| `CTRL/STAT` Request Debug & Sys Power | `03 00 05 00 0C 00 02 00 80 C3 C9 01 04 00 00 00 00 00 00 50` | `03 01 05 00 04 00 02 00 01 00 00 00` |
| Read `CTRL/STAT` (Power Ack) | `03 00 06 00 08 00 02 00 80 C3 C9 01 06 00 00 00` | `03 01 06 00 08 00 02 00 01 00 00 00 00 00 00 F0` |
| Read 1 × 32-bit Word | `03 00 07 00 0C 00 03 00 80 C3 C9 01 04 00 0F 08 01 00 00 00` | `03 01 07 00 04 00 03 00 78 56 34 12` |
| Write 1 × 32-bit Word | `03 00 08 00 10 00 04 00 80 C3 C9 01 04 00 0F 08 01 00 00 00 EF CD AB 89` | `03 01 08 00 00 00 04 00` |
| *Error*: `CTRL/STAT` returns `WAIT` | `03 00 09 00 08 00 02 00 80 C3 C9 01 06 00 00 00` | `03 05 09 00 04 00 02 04 02 00 00 00` |
| *Error*: SWD probe returns `FAULT` | `03 00 0A 00 04 00 01 00 80 C3 C9 01` | `03 05 0A 00 01 00 01 08 04` |
| *Error*: unaligned address | `03 00 0B 00 0C 00 03 00 80 C3 C9 01 05 00 0F 08 01 00 00 00` | `03 05 0B 00 00 00 03 02` |

### 5.3 Arm JTAG

![Arm JTAG attach and memory sequence](figures/usb-arm-jtag-en.svg)

| Operation | OUT Frame (Full) | IN Frame (Full) |
|---|---|---|
| Attach Arm JTAG (30 MHz, `bypass_ir=18`) | `03 00 02 00 08 00 06 00 80 C3 C9 01 12 00 00 00` | `03 01 02 00 04 00 06 00 77 04 A0 6B` |
| Read 1 × 32-bit Word | `03 00 03 00 0C 00 03 00 80 C3 C9 01 04 00 0F 08 01 00 00 00` | `03 01 03 00 04 00 03 00 78 56 34 12` |
| Write 1 × 32-bit Word | `03 00 04 00 10 00 04 00 80 C3 C9 01 04 00 0F 08 01 00 00 00 EF CD AB 89` | `03 01 04 00 00 00 04 00` |
| *Error*: `clock_hz` mismatch | `03 00 05 00 0C 00 03 00 40 78 7D 01 04 00 0F 08 01 00 00 00` | `03 05 05 00 00 00 03 02` |
| *Error*: `bypass_ir_bits` out of range | `03 00 06 00 08 00 06 00 80 C3 C9 01 1D 00 00 00` | `03 05 06 00 00 00 06 02` |
| *Error*: scan or power-up failed | `03 00 07 00 08 00 06 00 80 C3 C9 01 12 00 00 00` | `03 05 07 00 00 00 06 08` |
| Release Transport | `00 00 08 00 00 00 23 00` | `00 01 08 00 00 00 23 00` |

### 5.4 WCH RVSWD

![WCH RVSWD attach and memory sequence](figures/usb-rvswd-en.svg)

| Operation | OUT Frame (Full) | IN Frame (Full) |
|---|---|---|
| Configure RVSWD Short Frame (FGPIO 24 MHz) | `00 00 02 00 08 00 21 00 06 00 00 00 00 36 6E 01` | `00 01 02 00 0C 00 21 00 06 00 00 00 01 00 00 00 00 36 6E 01` |
| Query Debug Module | `01 00 03 00 00 00 05 00` | `01 01 03 00 1C 00 05 00 02 00 00 00 00 00 82 03 00 00 02 00 00 08 00 00 00 00 03 00 00 00 02 08 00 00 00 00` |
| Read 1 × 32-bit Word | `01 00 04 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 01 04 00 04 00 12 00 78 56 34 12` |
| Write 1 × 32-bit Word | `01 00 05 00 10 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB 89` | `01 01 05 00 00 00 13 00` |
| *Error*: memory read I/O fault | `01 00 06 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 05 06 00 00 00 12 08` |
| Release Transport | `00 00 07 00 00 00 23 00` | `00 01 07 00 00 00 23 00` |
| *Error*: unsupported long frame | `00 00 08 00 08 00 21 00 06 01 00 00 00 36 6E 01` | `00 05 08 00 00 00 21 02` |

### 5.5 WCH SDI

![WCH SDI attach and memory sequence](figures/usb-session-en.svg)

| Operation | OUT Frame (Full) | IN Frame (Full) |
|---|---|---|
| Attach SDI (8 MHz timing ref) | `00 00 02 00 08 00 21 00 05 00 00 00 00 12 7A 00` | `00 01 02 00 0C 00 21 00 05 00 00 00 01 00 00 00 00 12 7A 00` |
| Read `CPBR` (`0x7C`) | `04 00 03 00 01 00 01 00 7C` | `04 01 03 00 04 00 01 00 03 84 53 11` |
| Read 1 × 32-bit Word | `01 00 04 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 01 04 00 04 00 12 00 78 56 34 12` |
| Write 1 × 32-bit Word | `01 00 05 00 10 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB 89` | `01 01 05 00 00 00 13 00` |
| *Error*: invalid 11 MHz step | `00 00 06 00 08 00 21 00 05 00 00 00 C0 D8 A7 00` | `00 05 06 00 0C 00 21 02 00 00 00 00 00 00 00 00 00 00 00 00` |
| *Error*: invalid reg `0x7F` | `04 00 07 00 01 00 01 00 7F` | `04 05 07 00 00 00 01 02` |
| *Error*: memory read I/O fault | `01 00 08 00 0B 00 12 00 04 01 00 10 00 00 20 00 00 00 00` | `01 05 08 00 00 00 12 08` |
| *Error*: write payload 1 B short | `01 00 09 00 0F 00 13 00 04 01 00 10 00 00 20 00 00 00 00 00 EF CD AB` | `01 05 09 00 00 00 13 09` |
| Release Transport | `00 00 0A 00 00 00 23 00` | `00 01 0A 00 00 00 23 00` |

---

## 6. RISC-V Debug Tunnel (`0x01` v1.31)

JTAG and cJTAG use the standard DTM path; WCH SDI and RVSWD automatically enable WCH batching acceleration once target support is verified. Outer header `status` and `ERROR` report execution failure. For Exact SBA and `FENCE.I`, outer status takes the primary error (or cleanup status if primary succeeded). Register/CSR batch commands report the first failing item in the outer header while retaining every per-item result in the body.

### 6.1 Command Reference

| Opcode | Command | Request Body | Success Response Body / Notes |
|---:|---|---|---|
| `0x01` | `GET_INTERFACE_INFO` | Empty | 41 B: tunnel version, DTM info, 128-bit capability mask (Section 6.2) |
| `0x02` | `DMI_RESET` | Empty | `dtmcs:u32` (clears sticky DMI error) |
| `0x03` / `0x04` | `DMI_READ` / `DMI_WRITE` | `addr:u32[, data:u32]` (WCH range `0x00–0x7F`) | Read returns `data:u32`, write empty; wire error may include 1 B raw DMI response |
| `0x05` | `GET_DM_INFO` | Empty | 28 B: initializes and returns Debug Module capabilities (Section 6.3) |
| `0x06` | `SELECT_HART` | `hart_index:u32` | `hart_status` (9 B: `hart_index:u32, dmstatus:u32, flags:u8`) |
| `0x07` / `0x08` / `0x09` | `GET_HART_STATUS` / `HALT` / `RESUME` | Empty | `hart_status` (9 B) |
| `0x0A` / `0x0B` | `STEP` / `RESET_HART` | `flags:u8` (bit 0 only: `0x0A` mask interrupts during step, `0x0B` halt on reset) | `hart_status` (9 B) |
| `0x0C` | `WAIT_HART_STOP` | `width:u8(4\|8), poll_limit:u16(1–64), trigger_count:u16` | `22 + 2*width` B with `dpc`, trigger attribution, flags (Section 6.3) |
| `0x10` / `0x11` | `READ_REGISTER` / `WRITE_REGISTER` | `width:u8(4\|8), regno:u16[, data:bytes[width]]` | Read returns `bytes[width]`, write empty |
| `0x12` / `0x13` | `READ_MEMORY` / `WRITE_MEMORY` | `width:u8, count:u16, addr:u64[, zero:u8(0), data]` | Auto-path block memory (max `8,168 B`); `width` bit 7 (`0x80`) selects Exact mode (Section 6.4) |
| `0x15` / `0x16` / `0x17` | `READ_MEMORY_STREAM` / `CANCEL` / `WRITE_MEMORY_STREAM` | Bulk streaming read, cancel, and write | `0x15` emits `STREAM` chunks; `0x17` opens with REQ, continues with same-`tag` `STREAM` fragments (write data at frame offset `+40`), finishes with RESP `committed_bytes:u64` |
| `0x18`–`0x1B` | `ENUM` / `GET` / `CONFIGURE` / `CLEAR_TRIGGER` | Standard hardware trigger management | Trigger slot index and `tdata1–3` |
| `0x1C` / `0x1D` | `READ` / `WRITE_REGISTERS_BATCH` | `count:u16` + `count` × `[width:u8, regno:u16(, data)]` | Read: `count:u16` + `[status:u8, width:u8, data]` (zero on failure); Write: `count:u16` + `status[count]` |
| `0x1E` / `0x1F` | `READ` / `WRITE_MEMORY_PROGBUF` | Same as `0x12 / 0x13` (Exact rejected) | Explicit Program Buffer path |
| `0x21` | `DTM_HARD_RESET` | Empty | `dtmcs:u32` (hard-resets DTM and re-reads info) |
| `0x22` / `0x23` | `PERIODIC_MEMORY_DUMP` / `BLOCK_DUMP` | Legacy single-point/block periodic capture | Prefer `0x2D` multi-region capture in new hosts |
| `0x24` | `FILL_MEMORY` | `flags:u8, width:u8, zero:u8(0), count:u32, addr:u64, pattern[width]` | `completed:u32` (`flags` bit 0=SBA, Section 6.4) |
| `0x25` / `0x26` | `WRITE` / `READ_MEMORY_BATCH` | `flags:u8, count:u16` + `[width:u8, addr:u64(, data)]` | Scatter-gather memory batch (Section 6.4) |
| `0x27` / `0x28` | `READ` / `WRITE_MEMORY_SBA` | Same as `0x12 / 0x13` (Exact supported) | Explicit SBA path |
| `0x29` / `0x2A` | `MEMORY_RING_READ` / `WRITE_SBA` | Generic SBA ring buffer access (capability bit 31) | `confirmed:u16, peer_offset:u32, next_offset:u32[, data]` |
| `0x2B` | `VERIFY_TARGET_PRESENCE` | Empty | `scanned_idcode:u32` (always returned, even on failure, to distinguish dead wire from swapped target) |
| `0x2C` | `RESET_TRANSACTION` | Atomic reset transaction (NDM / TAP / Hart / SoC write / GPCR) | Non-blocking polled state machine with exclusive target access (unsupported on WCH) |
| `0x2D` | `PERIODIC_REGION_DUMP` | 15 B header + `1–16` × 16 B region entries | Streaming 20 B header + `count` × `[timestamp:u64 + data]` (Section 6.7) |
| `0x2E` / `0x2F` | `READ` / `WRITE_MEMORY_ABSTRACT` | Same as `0x12 / 0x13` (Exact rejected) | Explicit Abstract Access Memory path |
| `0x30` | `FENCE_I` | `xlen_bytes:u8` (`4` or `8`) | 4 B structured execution & cleanup status (Section 6.3) |
| `0x31` / `0x38` | `RTT_READ_UP_SBA` / `RTT_WRITE_DOWN_SBA` | 27 B common header (`0x38` appends data) | 10 B metadata (`0x31` appends data), Section 6.7 |
| `0x39` | `CSR_BATCH` | `count:u8(1–16)` + `count` × 11 B entries | Ordered mixed CSR batch (Section 6.5) |
| `0x3A` | `RV32_NATIVE` | `action:u8, id:u32, hart:u32` + action payload | RV32 native trigger, RAM SW breakpoint & step-past transactions (Section 6.6) |
| `0x3B` | `DM_READV` | `count:u8, gpr_mask:u32` + `count` × `(address:u32, words:u8)` | Selected GPRs in ascending order, then RAM in request order (Section 6.2). |
| `0x3C` | `STOP_SNAPSHOT` | `depth:u8, count:u8` + `count` × `(start:u32, end:u32)` + [guard + DM_WALK] | `cause:u8, pairs:u8, regs[8]:u32` + `pairs` × `(s0:u32, ra:u32)` + [DM_WALK] |
| `0x3D` | `DM_WALK` | `DM_READV` + `budget:u16, nr:u8, np:u8` + `nr × 8 B` + `np × 20 B` | Root values and bounded indirect read trace, Section 6.2 |
| `0x3E` | `WAIT_STOP_SNAPSHOT` | `limit:u8` + `STOP_SNAPSHOT` | `hart:u32, dmstatus:u32, flags:u8, polls:u8, capture_status:u8` + snapshot on successful capture |
| `0x3F` / `0x40` | `RVSWD_BATCH` / `SDI_BATCH` | `dmi_addr:u8 (0–127), op:u8 (0=read, 1=write), count:u16[, data:u32[count]]` | `completed:u16[, data:u32[completed]]` (WCH PIO builds such as Pico 2 only; repeats fixed-register DMI R/W on matching WCH transport, preserving `completed` on partial error; write invalidates cached DM state) |

### 6.2 Interface Discovery (`0x01`) & 128-bit Capability Mask

`0x01 GET_INTERFACE_INFO` returns **41 bytes**:

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 2 | `major:u8, minor:u8` | Tunnel version (`1.31`) |
| `2` | 1 | `transport_type` | Active transport `kind` (`1/2/5/6`) |
| `3` | 4 | `generation:u32` | Transport configuration generation |
| `7` | 4 | `caps_word0:u32` | Capability mask `bits 0–31` |
| `11` | 4 | `idcode:u32` | Scanned DTM `IDCODE` |
| `15` | 4 | `dtmcs:u32` | `DTMCS` register value |
| `19` | 6 | `version, abits, idle, dmistat, extra_idle, retry_limit` | 6 × `u8` DTM parameters and adaptive idle stats |
| `25` | 12 | `caps_word1..3:u32[3]` | Capability mask `bits 32–127` |
| `37` | 4 | `busy_response_count:u32` | Cumulative DMI `BUSY` counter |

#### Key Capability Bits (Global Bits `0–63`)

| Global Bit | Word / Bit | Meaning |
|---:|---|---|
| `0–12` | word 0 `0–12` | DTM discovery, DMI R/W/reset, DTM hard reset, DM info, hart control, abstract reg, SBA/Abstract/ProgBuf memory, triggers, SBA stream |
| `15–19` | word 0 `15–19` | Memory read stream (`0x15`), write stream (`0x17`), reg batch (`0x1C/0x1D`), wait stop (`0x0C`), explicit memory path |
| `27–31` | word 0 `27–31` | `0x22` periodic dump, `0x23` block dump, memory batch (`0x25/0x26`), explicit SBA (`0x27/0x28`), SBA ring (`0x29/0x2A`) |
| `32–38` | word 1 `0–6` | `0x2B` presence verify, `0x2C` reset transaction, hart reset, `0x2D` region dump, reset-halt flag, SoC reg reset, GPCR soft reset |
| `39–44` | word 1 `7–12` | One-shot `anyhavereset` edge, explicit Abstract memory, trigger Match/NAPOT, Exact memory (`0x80`), `0x30 FENCE.I` |
| `45` | word 1 `13` | Explicit ProgBuf reads and writes (`0x1E/0x1F`) support 4-byte accesses, including on WCH SDI and RVSWD. Both address and length must be multiples of four. Without this bit the host uses byte accesses for explicit ProgBuf requests. |
| `47 / 53` | word 1 `15 / 21` | `0x31` RTT up / `0x38` RTT down (SBA) |
| `49–51` | word 1 `17–19` | Reserved for optional USB SBA DMA data interface (`SBA_DMA` / `READ` / `WRITE`) |
| `52 / 54` | word 1 `20 / 22` | WCH SDI interface regs (`0x04`) / `0x39` ordered CSR batch |
| `55–57` | word 1 `23–25` | `0x3A` RV32 native transactions / action 5 candidate evidence / action 6 explicit `STEP_PAST` |
| `58` | word 1 `26` | 4-wire JTAG detected GD32VF103 dual-TAP chain (DTM `0x1000563d` + boundary-scan `0x790007a3` placed in BYPASS) |
| `59` | word 1 `27` | SBA write windows support up to 16 queued 4 KiB data fragments under one `0x17` receipt on the configured transport |
| `60` | word 1 `28` | `0x3B DM_READV` for halted RV32 over JTAG, cJTAG, WCH SDI and RVSWD |
| `61` | word 1 `29` | `0x3C STOP_SNAPSHOT` halted RV32 snapshot |
| `62` | word 1 `30` | `0x3D DM_WALK` bounded RV32 pointer walk |
| `63` | word 1 `31` | `0x3E WAIT_STOP_SNAPSHOT` bounded poll and stop snapshot |

**DM_READV** requires a selected halted RV32 hart, at least three ProgBuf words and DATA0. The request body is 5 + 5 × count bytes. Integers are little-endian. Mask bit n selects register xn. A zero mask is valid. Supply 1–32 spans of 1–64 32-bit words each, at most 1024 RAM bytes total. CPU addresses must be word aligned and cannot wrap. Use repeatable RAM only, excluding MMIO. The host checks pointer ranges and budgets at each dependency level.

A successful response body includes 4 × popcount(gpr_mask) bytes of original GPR values followed by the spans without padding. One batch saves and restores scratch state once. The last word never triggers a load beyond its span. Any error, including a restoration failure, returns only an error status.

**STOP_SNAPSHOT** uses the same RV32 prerequisites as DM_READV. Supply 0–64 sorted, nonoverlapping, halfword-aligned executable intervals [start,end) from a matching ELF. Only CFI rows with CFA=s0, saved s0 at CFA−8 and ra at CFA−4 qualify. Set depth to min(8, max_frames−1), including zero for registers only. The stack must be ordinary RAM.

Register order is DPC, sp, ra, s0, a0, a1, DCSR, mstatus. The cause is DCSR[8:6]. Match DPC first, then each return address minus two. Each read covers only [s0−8,s0) with word-aligned s0 at least eight bytes above the current sp and at most 1 MiB above the original sp. Stop prefetching at the first unrecognized layout, invalid address or depth limit. The success body is 34 + 8 × pairs bytes. A transport, abstract command, restore or final halt verification error publishes no partial data. RV32 breakpoint context requires both bits 60 and 61.

**DM_WALK** uses the same halted RV32 hart and repeatable CPU-addressed RAM. The request body starts with the DM_READV root description (zero spans allowed), then `budget:u16` (1–1024 bytes), `nr:u8` (0–4) and `np:u8` (1–64), packed little-endian.

- Each range is `start:u32, length:u32`, 1–65536 bytes without wrap.
- Each path is `source:u16, depth:u8, width:u8, literal:u32, offsets[3]:u32`. Source 0xFFFF uses the literal. Otherwise the byte offset must identify one GPR or a four-byte pointer within one root span. Add each offset to the current pointer for 1–3 hops. Intermediate loads are four-byte pointers. Final width is 1, 2, 4 or 8 bytes.
- Each level is stably sorted by range index and aligned address. The pointer and the complete aligned load must lie in the same allowed interval. Round eight-byte scalars to eight-byte boundaries, other scalars to four. Merge consecutive spans up to 256 bytes. Charge only actual aligned indirect bytes, reusing previously read bytes within the same interval. Null, range and budget violations stop only the affected path.
- The reply body contains the root values, `records:u8`, then `range_index:u8, address:u32, words:u8, data[4×words]` per span. The host reconstructs each hop and checks order, addresses, lengths and budget. Missing or extra records invalidate the batch. Transport, abstract command or cleanup failures publish no partial result. Never retry automatically.

**WAIT_STOP_SNAPSHOT** validates the full `STOP_SNAPSHOT` plan before observing the selected RV32 hart on JTAG, cJTAG, WCH SDI or RVSWD. It polls up to `limit` times (1–64) using the hart status flags. It never requests halt, resume or reset acknowledgement. Exhaustion while running, reset or an unavailable hart yields only the 11-byte observation with zero capture status and no ProgBuf access. A stable halt supplies the opening snapshot guard. Generation and halt checks still run at the end. Success appends the complete `0x3C` response body. Capture failures retain the observation with a nonzero capture status and no partial data. Do not replay. Request or observation errors use the outer status.

**Conditional walk**. After the CFI intervals, `0x3C` and `0x3E` optionally take `n:u8, regs[8]:u32, pairs[n]:(s0:u32,ra:u32)` followed by a complete `0x3D` request body without opcode. Require 1 ≤ n ≤ depth. Validate all fields and response capacity before polling. Only an exact match of current registers, pair count and every pair permits the root and indirect reads. Append the complete successful `0x3D` body without opcode or status on a match. Use the saved x8 and x9 values for those roots. Preserve range and budget checks, final state verification and no replay on failure. A mismatch returns only the new snapshot without touching RAM through the old plan.

### 6.3 DM (`0x05`), Hart Status, Triggers (`0x18–0x1B`), Reset (`0x2C`) & `FENCE.I` (`0x30`)

- **`0x05 GET_DM_INFO`** (28 B):
  `dm_version:u8`, `hartsel_bits:u8`, `selected_hart:u32`, `dmstatus:u32`, `abstractcs:u32`, `sbcs:u32`, `dm_caps:u32`, `datacount:u8`, `progbufsize:u8`, `sbasize:u8`, `sbaccess_mask:u8`, `last_cmderr:u8`, `last_sberror:u8`.
- **Common `hart_status` Reply (9 B, used by `0x06–0x0B`)**:
  `hart_index:u32` (0..3), `dmstatus:u32` (4..7), `flags:u8` (8).
  - `flags` bits: `bit 0`=HALTED, `bit 1`=RUNNING, `bit 2`=UNAVAILABLE, `bit 3`=NONEXISTENT, `bit 4`=RESUME_ACK, `bit 5`=HAVE_RESET (one-shot edge cleared on read when capability bit `39` is advertised), `bit 6`=AUTHENTICATED.
- **`0x0C WAIT_HART_STOP`** (`22 + 2 * width` B):
  - Layout: `state:u8` (`0`=running, `1`=halted, `2`=unavailable), `detail_flags:u8` (bit 0=regs valid, bit 1=trigger valid, bit 2=poll limit expired, bit 3=trigger scan incomplete, bit 4=inferred from DPC, bit 5=attribution unavailable), `polls_used:u16`, `hart_index:u32`, `dmstatus:u32`, `hart_flags:u8`, `dcsr_cause:u8`, `trig_type:u8`, `trig_kind:u8`, `trig_access_size:u8`, `reserved:u8(0)`, `trig_index:u16`, `reserved:u16(0)`, `dpc:u32|u64`, `trig_tdata2:u32|u64`.
  - Full-slot trigger scans save and verify restoration of `TSELECT`, returning outer `IO_FAULT` if restoration cannot be confirmed. Passing `trigger_count=0` takes the basic halt path.
- **Standard Hardware Triggers (`0x18–0x1B`)**:
  - `0x18 ENUM_TRIGGERS`: Request `width:u8 (4|8)` (1 B); response `count:u16, type_mask:u16` (4 B).
  - `0x19 GET_TRIGGER`: Request `width:u8 (4|8), index:u16` (3 B); response `7 + 3 * width` B: `index:u16, width:u8, type:u8, kind:u8, mode_mask:u8, access_size:u8, tdata1:u32|u64, tdata2:u32|u64, tdata3:u32|u64`.
  - `0x1A CONFIGURE_TRIGGER`: Request `width:u8 (4|8), index:u16, kind:u8, mode_mask:u8, access_size:u8, value:u32|u64`, with optional 4 B extended match `[match:u8, select_data:u8(0|1), timing:u8(0|1), chain:u8(0|1)]` (length `6 + width` or `10 + width` B); response same as `0x19`.
  - `0x1B CLEAR_TRIGGER`: Request `width:u8 (4|8), index:u16` (3 B); empty response.
- **`0x2C RESET_TRANSACTION` (Atomic Reset Transaction)**:
  - Common 5 B prefix: `command:u8` (`0`=START, `1`=POLL, `2`=CANCEL, `3`=RETRY_CLEANUP), `token:u32` (strictly increasing non-zero on `START`; `0` allowed on `POLL` to inspect active transaction).
  - `START (0)` 17 B base header: `command:u8(0), token:u32, mechanism:u8 (0=NDM, 1=TAP, 2=Hart, 3=SoC reg-write, 4=GPCR soft reset), flags:u8 (bit 0=halt after reset, mechanisms 0 and 2 only, preserved on Hart to NDM fallback), assert_ms:u16 (0 for TAP), minimum_ms:u16, settle_ms:u16, maximum_ms:u16, timeout_ms:u16`. The delay fields must satisfy `minimum_ms ≤ settle_ms ≤ maximum_ms ≤ 5000`. `timeout_ms` must exceed the assert time plus the effective settle time and is capped at 15,000 ms.
    - Mechanism `3` appends `1..N` × 12 B `[addr:u32 (4B-aligned), value:u32, mask:u32]` (`value & ~mask == 0`).
    - Mechanism `4` appends 12 B (29 B total): `ir_addr:u8, ir_data:u8, ir_bits:u8 (1–16), addr_bits:u8 (1–32), address:u16, reserved:u16(0), mask:u32 (non-zero)`.
  - Success response (fixed **18 B**): `token:u32, phase:u8 (0=IDLE, 1=ASSERT, 2=HOLD, 3=SETTLE, 4=DISCOVER, 5=CLEANUP, 6=DONE, 7=RECOVERY), status:u8, cleanup_status:u8, mechanism:u8, hart_flags:u8, hart_reset_method:u8 (mechanism 2 only), settle_ms:u16, assert_ms:u16, hart_index:u32`.
- **`0x30 FENCE_I`** (4 B):
  - Request: `xlen_bytes:u8` (`4` or `8`).
  - Response: `[primary_status:u8, cleanup_status:u8, flags:u8, first_cmderr:u8]`. Outer status takes `primary_status`, or `cleanup_status` when primary succeeds.

### 6.4 Memory Extensions: Exact, Streaming (`0x15–0x17`), Batch & Ring (`0x29–0x2A`)

- **Exact No-Replay Mode (Capability Bit `43`)**:
  - Supported on `0x12/0x13` and `0x27/0x28` by setting `width |= 0x80` (rejected by `0x1E/0x1F` and `0x2E/0x2F`).
  - Response always begins with a **6-byte structured header**: `primary_status:u8, flags:u8, completed_items:u16, stage:u8, cleanup_status:u8`, followed on reads by `completed_items * width` data bytes.
  - Outer `status` reports the first error (`primary_status`, else `cleanup_status`), while always retaining the 6-byte progress header.
- **Streaming Read (`0x15`), Cancel (`0x16`) & Streaming Write (`0x17`)** (2 s inactivity timeout):
  - `0x15 READ_MEMORY_STREAM`: Fixed **23 B** request: `access_size:u8 (1|2|4|8), reserved:u16(0), span_length:u32, repeat_count:u32, chunk_length:u32 (0=auto), address:u64` (total bytes `span_length × repeat_count`; use `repeat_count=1` for linear reads). Each `STREAM` reply carries `sequence:u16, logical_offset:u64` (10 B) + `data[chunk]`; on error, `ERROR` is set with the 10 B header only.
  - `0x17 WRITE_MEMORY_STREAM`: Every frame starts with a fixed **32 B** header (write data begins at frame offset `8 + 32 = 40`): `access_size:u8, options:u8 (bit 0=START on first frame, 0 on continuations), reserved0:u8(0), sequence:u16 (0-based), reserved1:u16(0), logical_offset:u64, total_length:u64, address:u64, reserved2:u8(0)` + `data[]`. First frame uses `flags=REQ (0x00)`; continuations reuse `tag` with `flags=STREAM (0x03)` and repeat immutable metadata. After the final fragment, firmware replies with one `RESP` carrying `committed_bytes:u64` (8 B, target-confirmed prefix).
  - `0x16 CANCEL_MEMORY_STREAM`: Empty request; idempotently cancels active read/write streams or periodic captures (`0x15/0x17/0x22/0x23/0x2D`) and returns `completed:u64` (8 B: byte offset for streams, completed sample sets for captures).
- **`0x24 FILL_MEMORY`**: Request `flags:u8(bit 0=SBA), width:u8, reserved:u8(0), count:u32, address:u64, pattern[width]`; response `completed:u32` (retained on partial failure).
- **`0x25 / 0x26` Memory Batch Write / Read**: Request `flags:u8(bit 0=SBA), count:u16` + `count` × `[width:u8, address:u64]` (writes append `width` B per item); write returns `completed:u16`, read returns `completed:u16` + concatenated data.
- **`0x29 / 0x2A` SBA Ring Buffer Read / Write (Capability Bit `31`)**: Fixed **31 B** request header: `reserved:u8(0), limit:u16, capacity:u32 (≥2), buffer_addr:u64, producer_addr:u64 (4B-aligned), consumer_addr:u64 (4B-aligned)` (`0x2A` appends `limit` B data); response is `confirmed:u16, peer_offset:u32, next_offset:u32` (10 B; `0x29` appends `confirmed` B data).

### 6.5 Ordered CSR Batch (`0x39`)

- **Capability**: `RISC-V 0x01` bit `54` (supported on JTAG, cJTAG, WCH SDI, and WCH RVSWD); requires a **halted** hart.
- **Request Body**: `count:u8` (`1–16`) + `count` × 11 B `[kind:u8 (0=read, 1=write), csr:u16, value:u64]`.
- **Response Body**: `xlen_bytes:u8 (4|8), count:u8` + `count` × 9 B `[item_status:u8, value:u64]` (`value=0` for writes and failed items).
- **Preflight Validation**: Validated atomically before any write: `csr ≤ 0x0FFF`, read `value == 0`, RV32 write high 32 bits `== 0`, and any write to `misa (0x0301)` must be the final item.

<a id="564-probex-ob-rv32-原生调试事务0x3a"></a>

### 6.6 RV32 Native Debug Transactions (`0x3A`)

Advertised by `RISC-V 0x01` bit `55` (action `5` requires bit `56`; action `6` requires bit `57`) and `Control 0x2A`. Operates on a single RV32 hart (`hart < 2^20`) over JTAG, cJTAG, WCH SDI or RVSWD.

WCH hosts check the interface bits for native transactions and stop capture (bits 60–63 for capture). Older probes retain the base commands. The tested X315 and V407 profiles use M+U mode mask 5. Fixed-zero dmode is accepted for type 2 only on an exact chip ID, marchid and mimpid match. X315 allows execution breakpoints only. Trigger reads can restore TSELECT. Explicitly select and verify the bank before writing TDATA directly.

#### Common Request Header (9 B) & Transaction Contract

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 1 | `action` | Action code `0–6` |
| `1` | 4 | `id` | Non-zero session operation ID; mutating actions (`1/2/4/6`) must strictly increase within the same `(nonce, generation)`, else outer `RESOURCE_CONFLICT` |
| `5` | 4 | `hart` | Debug Module target hart index (`0` to `2^20 - 1`) |

- **Outer Error vs. Inner Receipt**:
  - Invalid length/arguments (`LENGTH_MISMATCH` / `INVALID_ARGUMENT`), active stream/capture (`BUSY`), duplicate or non-monotonic mutating `id` (`RESOURCE_CONFLICT`), reply cap exceeded (`OVERFLOW`), or cache miss on action `3` (`UNAVAILABLE`) return an **outer error with an empty body**.
  - Outer `OK` means the transaction was accepted and executed; check `primary` and `cleanup` in the body — **treat the operation as succeeded only when `primary == OK && cleanup == OK`**. When temporarily halting a running hart for install/remove/patch, firmware auto-resumes only if it confirmed the halt itself and cleanup passed.
- **Idempotent Receipt Cache**: Firmware caches the complete body of the latest mutating action (`1/2/4/6`) per `(nonce, generation)`. If a USB reply is lost, query the original `(id, hart)` with action `3` instead of retrying with a new `id`.

#### Action Reference

| `action` | Body Len | Additional Fields (from offset `9`) | Behavior & Constraints |
|---:|---:|---|---|
| `0` Inventory | `9 B` | None | Enumerates trigger slot count and supported `type` bitmap (`types` bit `t` = type `t` present); saves/restores `tselect` |
| `1` Install Chain | `17 + 6*count` | `kind:u8 (1=R, 2=W, 3=RW, 4=Exec), mode_mask:u8 (1–31), access_size:u8 (0\|1\|2\|4\|8), count:u8 (1–4), reserved_slots:u32` + `count` × 6 B `[match:u8 (0–5), flags:u8, value:u32]` | Skips `reserved_slots` bits, installs a `1–4` slot contiguous comparator chain (`flags` bit 0=data match, bit 1=after-timing), verifies WARL readback per slot and full enabled state |
| `2` Remove Chain | `11 + 24*count` | `first_slot:u8, count:u8 (1–4)` + `count` × 24 B `[before:3*u32, after:3*u32]` | Matches current `tdata1–3` against `after` ignoring hit bits (type 2 bit 20 / type 6 bits 22,25), verifies preceding slot is not chained in, restores and checks `before`; external tamper returns `primary = RESOURCE_CONFLICT` |
| `3` Cached Receipt | `9 B` | None | Returns the cached receipt of the latest mutation matching `(nonce, generation, id, hart)` without touching the target |
| `4` RAM SW Breakpoint | `22 B` | `width:u8 (2\|4), address:u32 (2B-aligned), expected:u32, replacement:u32` | Swaps a valid 16/32-bit instruction with same-width `EBREAK` (`0x9002` / `0x00100073`); ensures `DCSR.ebreakm/s/u` covers the active privilege mode on install; writes & verifies via ProgBuf + guarded `FENCE.I`, rolling back on failure |
| `5` Candidate Evidence | `13 B` | `requested_mask:u32` (`1–4` set bits) | Requires bit `56`. Reads raw `tdata1–3` of specified slots on a halted, non-reset hart without altering run state or overwriting the mutation cache; saves and verifies `tselect` restoration |
| `6` Explicit `STEP_PAST` | `26 B` | `slot:u8, expected_dpc:u32, expected_tdata1:u32, expected_tdata2:u32, expected_tdata3:u32` | Requires bit `57`. Verifies halted, non-reset, `DCSR.cause=2 (trigger)`, exact execute address == `dpc`, no incoming chain (type 2 or restricted type 6); disables slot → steps with interrupts masked → re-arms slot and remains halted |

#### Response Body Layouts

1. **Actions `0 / 1 / 2 / 4`** (12 B header + optional fingerprints on action `1`):

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, count:u8` | Primary status, cleanup status, final `hart_flags` (`0`=unconfirmed), slot count |
| `4` | 4 | `first_slot:u16, types:u16` | Starting slot (action `1`) / trigger type bitmap (action `0`) |
| `8` | 4 | `dmstatus:u32` | `dmstatus` read at transaction completion |
| `12` | `24*count` | `points[count]` (action `1` success only) | Per-slot `[before_tdata1..3:u32[3], after_tdata1..3:u32[3]]` for action `2` |

2. **Action `5` Candidate Evidence** (20 B header + `count` × 16 B):

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, count:u8` | First error, `tselect` restore status, hart flags, returned item count |
| `4` | 16 | `reserved:u32(0), dmstatus:u32, requested_mask:u32, read_mask:u32` | `read_mask` bit is set only when all three CSRs were read cleanly |
| `20` | `16*count` | Ascending `[slot:u8, status:u8, reserved:u16(0), tdata1:u32, tdata2:u32, tdata3:u32]` | Failing slots keep their `status` with zeroed words while remaining slots continue |

3. **Action `6` Explicit `STEP_PAST`** (fixed 20 B):

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 4 | `primary:u8, cleanup:u8, hart_flags:u8, progress:u8` | `progress`: `0`=not stepped, `1`=step may have executed (verify target context), `2`=resume acked & new halt confirmed |
| `4` | 8 | `slot:u8, regs_valid:u8, reserved:u16(0), dmstatus:u32` | `regs_valid=1` indicates valid `dpc/dcsr` below |
| `12` | 8 | `dpc:u32, dcsr:u32` | Confirm clean step only when `primary=OK, cleanup=OK, regs_valid=1`, halted without reset, and `DCSR.cause=4` |

### 6.7 SEGGER RTT (`0x31` / `0x38`) & Multi-Region Periodic Sampling (`0x2D`)

#### SEGGER RTT (SBA Path)

`0x31` (up-read, capability bit `47`) and `0x38` (down-write, capability bit `53`) share a **27-byte request header**:

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 1 | `channel` | RTT channel index (`0–15`) |
| `1` | 2 | `limit` | Max bytes to transfer (`1–8,152`) |
| `3` | 4 | `cpu_buffer` | CPU-view buffer address (verified against descriptor `pBuffer`) |
| `7` | 8 | `control_sba` | RTT control block SBA address (4-byte aligned) |
| `15` | 8 | `buffer_sba` | Ring buffer SBA address |
| `23` | 4 | `capacity` | Ring capacity in bytes (`≥ 2`, must match descriptor) |
| `27` | `limit` | `data` (`0x38` only) | Down-channel payload (`27 + 8,152 = 8,179 ≤ 8,180 B`) |

- **Response (10 B metadata + optional data)**: `confirmed:u16, peer_offset:u32, next_host_offset:u32`, followed by `confirmed` bytes on `0x31`.
- **Concurrency Safety**: Firmware re-validates the control block and descriptor before committing the updated offset, returning `INVALID_STATE` if tampered with. Short writes return the actual `confirmed` count.

#### Multi-Region Periodic Sampling (`0x2D`)

| Structure | Wire Layout |
|---|---|
| **Request Header (15 B)** | `region_count:u8 (1–16), reserved:u16(0), period_us:u32 (0–10,000,000), sample_count:u32 (0=continuous), samples_per_frame:u16, flags:u16(0)` |
| **Region Entry (×16 B)** | `address:u64, length:u32, access_size:u8 (1\|2\|4\|8), reserved:u8[3](0)` |
| **Stream Header (20 B)** | `sequence:u16, next_sample:u32, timer_hz:u32, region_count:u16, count:u16, frame_flags:u16 (bit 0=LATE), sample_bytes:u32` |
| **Stream Records** | `count` × `[timestamp:u64 + concatenated region bytes]`; mid-stream failure sets `ERROR` and appends 1 B `failed_region` after the 20 B header |

- **Free-Running vs Paced**: `period_us = 0` requires uniform `access_size` across regions to enable the fast pipelined scanner. `period_us > 0` runs off hardware timer ticks; if USB buffers fill up, completed frames are drained first and the stream ends with `OVERFLOW`.
- **Frame Sizing & Cancellation**: `samples_per_frame` is an upper bound; firmware may flush smaller frames to cap latency. After sending `0x16 (CANCEL)`, hosts must keep draining in-flight stream frames until the terminal frame arrives.

---

## 7. Arm CoreSight Tunnel (`0x03` v1.1)

### 7.1 Command Reference

| Opcode | Command | Request Body | Success Response Body / Notes |
|---:|---|---|---|
| `0x01` | `PROBE_SWD` | `clock_hz:u32` (`0`=default) | `ack:u8, reserved:u8[3], dpidr:u32` (may return 1 B `ack` on failure) |
| `0x02` | `TRANSFER_SWD` | `clock_hz:u32, flags:u8, reserved:u8[3][, data:u32]` | `ack:u8, reserved:u8[3][, data:u32]`; `flags`: bit 0=APnDP, bit 1=RnW, bits 3:2=A[3:2], bit 4=ORUNDETECT, bit 5=line select |
| `0x03` / `0x04` | `MEM_READ` / `MEM_WRITE` | `clock_hz:u32, address:u32, words:u16, ap:u8, flags:u8(0)[, data]` | 32-bit MEM-AP block R/W, max `2,042` words (`8,168 B`), 4-byte aligned |
| `0x05` | `NRESET` | `operation:u8` (`0`=query, `1`=assert, `2`=release) | `asserted:u8` (gated by `ENUM_DEBUG_TRANSPORTS` feature `bit 3`) |
| `0x06` | `ATTACH_JTAG` | `clock_hz:u32, bypass_ir_bits:u8, flags:u8, reserved:u8[2]` | `idcode:u32`; `flags=0` full attach + power-up, `bit 0=1` attach from known Run-Test/Idle |
| `0x07` | `PERIODIC_DUMP` | 17 B+ with optional `[addr:u32, bytes:u16]` segments | Periodic memory read (Section 7.5, feature `bit 4`) |
| `0x08` | `RTT` | 12 B header (down-write appends data) | 12 B header (up-read appends data), Section 7.5 (feature `bit 5`) |
| `0x09` | `CORE_REGISTER_BATCH` | 6 B header + `1–16 (up to 32 read-only)` × 6 B items | Ordered Cortex-M core register batch (Section 7.2, feature `bit 7`) |
| `0x0A` | `GET_DFP_CAPS` | Empty | 12 B DFP batch capabilities & time budget (Section 7.3) |
| `0x0B` | `EXECUTE_DAP_BATCH` | 8 B header + `1–16` variable-length ops | Bounded DFP wire batch execution (Section 7.3) |
| `0x0C` | `ATTACH_JTAG_CHAIN` | `clock_hz:u32, active_tap:u8, flags:u8, tap_count:u8, reserved:u8, ir_lengths[tap_count]` | Explicit multi-TAP chain (TDO→TDI order, ≤ 16 TAPs, total IR ≤ 64 bits, selected Arm DAP IR=4), returns `idcode:u32` |
| `0x0D` | `SWJ_PINS` | Empty to query; 8 B to drive & sample | Direct SWJ / nRESET pin control (Section 7.3) |
| `0x0E` | `NATIVE_DEBUG` | `action=0` (1 B) or 16 B header + payload | Cortex-M native run-control, FPB breakpoints & DWT watchpoints (Section 7.4) |
| `0x0F` | `STRICT_DUMP` | 13 B header + `1–16` × `[addr:u32, bytes:u16]` | Strict-deadline paced streaming capture (Section 7.5) |
| `0x10` | `SAMPLE_STREAM` | ≥ 14 B: `clock_hz:u32, ap:u8, address:u32, count:u32, encoding:u8` + encoding args | Dual-core high-rate Arm sample stream (`PROBEX_ARM_WORKER` builds such as Pico 2); emits `STREAM` blocks + terminal counters (12 B body for encodings 0–2, 28 B for encodings ≥ 3) (see [ports/rp2350/README.md](../ports/rp2350/README.md)) |

### 7.2 Cortex-M Core Register Batch (`0x09`)

Requires a **halted** core. Supports `1–16` ordered mixed read/write items (`kind=0` read, `kind=1` write), advertised by `ENUM_DEBUG_TRANSPORTS` feature `bit 7`. Read-only requests may extend to 32 items with bit 14 of 0x0A.

| Direction | Body Layout |
|---|---|
| **Request** | `clock_hz:u32, ap:u8, count:u8` (6 B) + `count` × `[kind:u8, selector:u8, value:u32]` (6 B each; `value=0` for reads) |
| **Response** | `count:u8` (1 B) + `count` × `[item_status:u8, value:u32]` (5 B each; `value=0` for writes and failed items) |

- **Valid `selector` (`DCRSR.REGSEL`)**: `0x00–0x12` (`R0–R12, SP, LR, DebugReturnAddress, xPSR, MSP, PSP`), `0x14` (special mask registers), `0x18–0x1F` (Armv8-M banked stack pointers and limits), `0x21` (FPSCR), `0x22/0x23` (Secure/Non-secure special mask registers), `0x24` (VPR), `0x40–0x5F` (S0–S31, also 32-bit slices of Q0–Q7). Batches with FP or MVE items read MVFR0 and MVFR1 first. FPSCR and S registers require nonzero MVFR0[7:4] or MVFR1[11:8]. VPR requires nonzero MVFR1[11:8]. Unsupported items return `UNAVAILABLE` individually and the batch continues.
- **Banked registers** are accessed only on recognized Armv8-M cores. Selectors `0x1E–0x1F` require the Main Extension. Other banked selectors require the Security Extension, and `0x1A–0x1D` and `0x22` also require `DHCSR.S_SDE=1`. On M23, `ID_PFR1` reads as zero, so only `S_SDE=1` confirms Security support. Unconfirmed capabilities return per-item `UNAVAILABLE`. Hardware privilege restrictions still apply.
- **APv2**. Require native action bits 11 and 12. Set `ap=0`, set bit 7 of `count`, keep the item count in its low seven bits and append little-endian `base:u64` after the last item (Section 7.4). Replies contain the unflagged count. With bit 7 clear, all 256 APv1 indices retain their meaning.
- **Context Safety**: Saves `DCRDR` before writes and restores it at batch end. On bus/timeout error, remaining items are marked `CANCELLED`. If `DCRDR` restoration fails, header `aux` reports the cleanup status with `ERROR` set while retaining per-item results in the body.

<a id="563-arm-dfp-线上操作批处理arm-coresight-0x0a--0x0b"></a>

### 7.3 Arm DFP Wire Batching (`0x0A` / `0x0B`) & SWJ Pins (`0x0D`)

#### `0x0A GET_DFP_CAPS` (12 B Response)

Layout: `version:u8(1), max_ops:u8(16), reserved:u16(0), swd_flags:u16, jtag_flags:u16, max_batch_us:u32(20000)`. Both bitmaps share the same bit meanings:

| Bit | Capability | Bit | Capability |
|---:|---|---:|---|
| `0` | SWJ output (`kind 1`) | `8` | SWDv2 `TARGETSEL` (`kind 7`) |
| `1` | SWD input sample (`kind 2`) | `9` | DPv3 APv2 register (`kind 8`) |
| `2` | Raw JTAG shift (`kind 3`) | `10` | Explicit JTAG chain (`0x0C`) |
| `3` | Raw SWD DAP (`kind 4`) | `11` | Extended MEM-AP (`kind 9`) |
| `4` | ADIv5 MEM-AP (`kind 5`) | `12` | Direct SWJ pin control (`0x0D`) |
| `5` | JTAG attach from Run-Test/Idle | `13` | Cortex-M native debug (`0x0E`) |
| `6` | Full DP/AP access (`kind 6`) | `14` | 32-item read-only `CORE_REGISTER_BATCH` (`0x09`) |
| `7` | Recoverable per-item target fault (`0x80` flag) | `15` | JTAG core read WAIT handling |

> Bit 15 (`0x8000`) in `jtag_flags` indicates that banked core reads handle WAIT after a register selector write. Without it, use single reads for JTAG above 1 MHz. Bit 14 alone only describes packet capacity.

> Bit 14 (`0x4000`) permits up to 32 read-only items per `0x09` request on that transport. Without this bit, or for any request containing writes, the limit remains 16. The `0x0B` `max_ops` field is unchanged. akaLink Lite, HSLink Pro, HPM5301EVK Lite and HPM5300EVK all enable this capability and report `swd_flags = 0x7BDB`, `jtag_flags = 0xFEF5` with native debug enabled (`0x5BDB` / `0xDEF5` without native debug).
> Boards with full DFP and native debug but without bit 14 report `swd_flags = 0x3BDB`, `jtag_flags = 0x3EF5` (`0x1BDB` / `0x1EF5` without native debug).

#### `0x0B EXECUTE_DAP_BATCH`

- **Request Header (8 B)**: `clock_hz:u32, transport:u8 (3=SWD, 4=JTAG), reserved:u8(0), op_count:u16 (1–16)`, followed by `op_count` variable-length records `[kind:u8, length:u8, data[length]]`.
- **Operation Kinds (`kind`)**:

| `kind` | `data` Layout | Behavior & Result (`value:u64`) |
|---:|---|---|
| `1` | `bits:u8, pattern:u64` | Shift out 1–64 bits LSB-first on SWJ (TMS on JTAG, TDI=0) |
| `2` | `bits:u8` | Switch SWD to input and sample 1–64 bits into LSB of `value` |
| `3` | `bits:u8, tms:u8, tdi:u64` | Shift 1–64 bits on JTAG with fixed TMS=0/1; captures TDO into `value` |
| `4` | `flags:u8, reserved:u8[3], value:u32` | Raw SWD DAP (`0x02` flags bits 4:0); preserves posted-read semantics |
| `5` | `ap:u8, width:u8 (8\|16\|32), read:u8, reserved:u8, addr:u32, value:u32` | Single ADIv5 MEM-AP access, width-aligned |
| `6` | `flags:u8 (bit 0=AP, bit 1=read), ap:u8, offset:u8, reserved:u8, value:u32` | Full DP/AP register access (firmware handles bank select & RDBUFF) |
| `7` | `targetsel:u32, flags:u8 (bit 0=Dormant→SWD), reserved:u8[3]` | SWDv2 target select; returns low32=`DPIDR`, high32=verified `TARGETSEL` |
| `8` | `read:u8, reserved:u8[3], ap_addr:u64, value:u32` | DPv3 APv2 register access (checks `DPIDR1.ASIZE`, writes `SELECT/SELECT1`) |
| `9` | `arch:u8 (5\|6), width:u8 (8\|16\|32\|64), read:u8, reserved:u8, ap:u64, addr:u64, value:u64` | Extended MEM-AP access (ADIv5 index or ADIv6 4 KiB base); 64-bit accesses handle dual DRW and restore `CSW`/high `TAR` |

- **Response (8 B header + `completed` × 12 B)**:
  - Header: `completed:u16, failed_index:u16 (0xFFFF=all ok), failed_ack:u8, reserved:u8[3]`.
  - Per-item result: `ack:u8, status:u8, reserved:u8[2], value:u64` (`ack=0` for wire shifts & MEM-AP success; `ack=1` for `kind 6/7/8` success). Empty body on preflight or pin-acquire failure.
- **Execution Semantics**:
  - All records, clock, estimated wire budget (≤ `20,000 µs`), reply size, pin ownership, and VTref are validated before acquiring the wire. On JTAG, `kind 5/6/8/9` require an attached session in Run-Test/Idle (`NOT_CONFIGURED` / `INVALID_STATE` otherwise).
  - **Recoverable Faults (`__errorcontrol`)**: Setting bit `0x80` on `kind 5` or `6` lets the batch clear a confirmed target `FAULT`, record `ack=4, status=IO_FAULT, value=0`, and continue. `WAIT` (`BUSY`), wire errors, VTref interlock, cancellation, and budget exhaustion always stop the batch.

#### `0x0D SWJ_PINS`

- **Query (empty body)**: Returns `swd_drive:u8, swd_read:u8, jtag_drive:u8, jtag_read:u8, max_wait_us:u32` (8 B). Bits: `0`=CLK, `1`=TMS/SWDIO, `2`=TDI, `3`=TDO (read-only), `7`=nRESET.
- **Drive & Sample (8 B body)**: `transport:u8, output:u8, select:u8, reserved:u8, wait_us:u32 (≤ 20,000)`; returns `sample:u8` (1 B). Static wire ownership persists until the next non-SWJ command. On attached JTAG, unconfirmed clock toggles or `nRESET` changes invalidate the attach state.

### 7.4 Cortex-M Native Debug Transactions (`0x0E`)

Runs over powered Arm SWD or attached Arm JTAG (in Run-Test/Idle) via an APv1 or APv2 MEM-AP accessing standard core PPB and `CPUID` registers (multiple cores may use distinct APs). Advertised by `Arm 0x0A` bit 13 and `Control 0x2A`.

#### Capability Query (`action = 0`, 1 B Request Body)

Returns fixed **8 B**: `version:u8(1), tracked_cores:u8(8), tracked_points:u8(16), max_wait_ms:u8(20), actions:u32` (`actions` sets bits by action number, currently `bits 1–11`). Bit 12 advertises the APv2 extensions in Section 7.4.

#### Transaction Request Header (16 B, Actions `1–9`) & Preflight Rules

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 1 | `action` | Action code `1–9` |
| `1` | 1 | `ap` | Target core's APv1 MEM-AP index |
| `2` | 2 | `option` | Wait budget in ms (max `20`); `0` selects max for actions `2/3/4`, must be `1–20` for action `5`, and `0` for all others |
| `4` | 4 | `clock_hz` | SWD clock rate, or exact attached Arm JTAG clock rate |
| `8` | 4 | `token` | Mutating actions (`2/3/4/7/8`) must strictly increase non-zero within the session; read-only (`1/5/6`) must be `0`; action `9` passes the original `token` |
| `12` | 4 | `argument` | Action-specific argument (see below) |

- **Outer Error (empty body)**: Bad length/argument, duplicate/non-monotonic `token` (`RESOURCE_CONFLICT`), active RISC-V stream (`BUSY`), unattached JTAG (`NOT_CONFIGURED`) or non-Idle TAP (`INVALID_STATE`), or cache miss on action `9` (`UNAVAILABLE`).
- **Outer `OK` (fixed 32 B receipt)**: Transaction accepted; inspect `primary` and `cleanup` inside the body for execution and cleanup status.

#### Action Reference (`action 1–9`)

| `action` | Body Len | `token` | `option` / `argument` & Extra Fields | Behavior & Constraints |
|---:|---:|---|---|---|
| `1` Snapshot | `16 B` | `0` | `option=0, argument=0` | Reads `CPUID`/`DHCSR`/`DFSR`; if halted, also reads `PC` and returns current `stop_id` |
| `2` Halt | `16 B` | Inc non-zero | `option=0..20 ms, argument=0` | Requests halt and waits for `S_HALT` within budget; assigns/returns `stop_id` |
| `3` Resume | `16 B` | Inc non-zero | `option=0..20 ms, argument=precond stop_id or 0` | Rejects if `argument != 0` and does not match current `stop_id` (guards against stale resume) |
| `4` Step | `16 B` | Inc non-zero | Same as Resume; keeps current `C_MASKINTS` | Single-steps with optional `stop_id` guard and waits for re-halt; assigns a new `stop_id` |
| `5` Wait Halt | `16 B` | `0` | `option=1..20 ms, argument=last stop_id or 0` | Polls within budget until a new valid `stop_id` (`!= argument`) is observed, else `primary = TIMEOUT` |
| `6` Inventory | `16 B` | `0` | `option=0, argument=0` | Reads `FP_CTRL`/`DEMCR`/`DWT_CTRL`; reports FPB/DWT slot counts & rev in `detail` |
| `7` Install Point | `20 B` | Inc non-zero | `option=0, argument=address`, offset `16` appends `kind:u8, reserved:u8(0), span:u16` | `kind=1` FPB execute (`span=2`, 2B-aligned); `2/3/4` DWT R/W/RW (`span` non-zero power of 2, `span`-aligned). Armv8-M/v8.1-M uses one free data-address comparator for 1, 2 or 4 bytes. Larger aligned powers of two use adjacent lower and inclusive limit slots. The receipt identifies the lower slot. If no compatible pair is free, installation returns `RESOURCE_CONFLICT`. May temporarily halt core and auto-resumes only if halted by this call and cleanup passed |
| `8` Remove Point | `16 B` | Inc non-zero | `option=0, argument=install token` | Verifies and restores pre-install comparator registers and borrowed enable bits |
| `9` Cached Receipt | `16 B` | Orig `token` | `option=0, argument=0` (`ap` must match) | Read-only lookup of the latest 32 B mutating receipt; does not access target |

#### Register snapshots and APv2 core operations

Native Arm debug builds advertise `0x00001FFE`. Bit 12 is an extension flag. Operation 12 remains nested under action 11 and requires only bit 11.

Native command 0x0E advertises APv2 core operations with action bit 11. Its 24-byte body is [11, operation, wait_ms:u16, hz:u32, token:u32, argument:u32, base:u64], little endian. Supply the active DP’s 4 KiB aligned component base below 2^52. Operations use the original token and argument rules for status (1), halt (2), resume (3), step (4), wait (5), result (9) and step with registers (10). Operation 12 reads R0–R15 and xPSR from a halted core with wait, token and argument zero. Replies identify the inner operation. Both register operations use the snapshot layout below. RESULT requires the original base and token.

With both bits 11 and 12 set, action 11 also accepts inventory (6), install (7) and remove (8). Append the existing four-byte point descriptor after the 24-byte header for install (28 bytes total). Remove and result require the original base. Bit 12 also enables APv2 batches in Section 7.2. JTAG bit 15 of `0x0A` still indicates WAIT recovery only.

Each request selects and validates the MEM-AP, preserves CSW security attributes and restores a changed CSW on exit. Reserve (27 + 4 × N) × 512 clocks. Use N = 192 for install and remove, 68 for register snapshots, 7 + 3 × count for register batches and 16 otherwise. If the reservation exceeds 500 ms, the response would not fit or required capability bits are absent, choose explicit APv2 transfers before execution.

Native command 0x0E action 10 (capability bit 10) steps once and returns a stopped register snapshot. Its request uses the STEP header and a new nonzero mutation token. On success the 32-byte receipt is followed by 17 little-endian 32-bit words (R0–R15, xPSR). A failure or cleanup error returns only the receipt. RESULT retrieves only the receipt, never the register block. Do not retry the step after an ambiguous response. Fall back to STEP and a register read only before issuing action 10.

#### Transaction Receipt Layout (Fixed 32 B)

| Body Offset | Size | Field | Description |
|---:|---:|---|---|
| `0` | 4 | `action:u8, primary:u8, cleanup:u8, flags:u8` | `flags`: `bit 0`=control attempted, `bit 1`=wire write acked, `bit 2`=core state valid, `bit 3`=PC valid |
| `4` | 4 | `token:u32` | Echoes request `token` |
| `8` | 8 | `cpuid:u32, stop_id:u32` | `stop_id=0` means no confirmed halt; stays constant during one halt, increments on next halt after resume |
| `16` | 12 | `dhcsr:u32, dfsr:u32, pc:u32` | Raw `DHCSR`/`DFSR` for halt-cause decoding; `pc` valid iff `flags bit 3=1` |
| `28` | 4 | `detail:u32` | Action `6`: `[7:0]`=FPB count, `[15:8]`=FPB rev, `[23:16]`=DWT count, `bit 24`=DWT gated off; Action `7/8`: `[7:0]`=`kind`, `[15:8]`=`slot`, `[30:16]`=observed DWT matches |

On Armv8-M, reading FUNCTION clears MATCHED. Allocation checks for backward links from the following slot and skips unnecessary reads. For actions 7/8, `detail` bit `16+n` records MATCHED observed on active non-limit slot n during inspection or verification, including on allocation conflicts. A clear bit does not rule out a match. Debuggers sharing DWT must coordinate reads.

- **Handle & `stop_id` Invalidation**: SWD `TARGETSEL` change, link re-attach, or session reset invalidates all tracked cores/points. An observed core reset (`S_RESET_ST`) or legacy register write (e.g., `0x09`) clears that core's `stop_id`. Hosts should remove their installed points before disconnecting.

### 7.5 Periodic Memory Read (`0x07`), SEGGER RTT (`0x08`) & Strict Paced Capture (`0x0F`)

| Opcode | Request Body | Response Body | Key Constraints |
|---|---|---|---|
| `0x07` Periodic Read | `clock_hz:u32, ap:u8, addr0:u32, bytes0:u16, samples:u16, period_us:u32` + optional `[addr_i:u32, bytes_i:u16]` | `timer_hz:u32, sample_bytes:u16, completed:u16` + `completed` × `[timestamp:u64 + data]` | 4-byte aligned segments; `period_us × (samples - 1) ≤ 250 ms`; single 4 B address uses fast pipelined reader |
| `0x08` SEGGER RTT | `control_addr:u32, clock_hz:u32, limit:u16, ap:u8, flags:u8` (bit 7=down, bits 3:0=channel), down appends `limit` B | `confirmed:u16, reserved:u16(0), peer_offset:u32, next_host_offset:u32`, up appends `confirmed` B | `1–8,168 B` per frame; caches the validated control-block layout and revalidates descriptor invariants/owner offsets before committing the offset; `confirmed=0` means empty/full |
| `0x0F` Strict Paced Capture | `clock_hz:u32, ap:u8, samples:u16 (0–65535), period_us:u32 (1–250000), samples_per_frame:u16 (0=auto)` + `1–16` × `[addr:u32, bytes:u16]` | Stream frame: `timer_hz:u32, sample_bytes:u16, first_index:u16, count:u16, reserved:u16(0), deadline_origin:u64` + `count` × `[timestamp:u64 + data]` | ≤ 5% phase tolerance; mid-capture `TIMEOUT` may include `issued:u16, reason:u16 (1=missed tick, 2=backlog, 3=tolerance, 4=slot overrun), lateness_cycles:u32`; TX exhaustion ends with `OVERFLOW` |

On HSLink Pro FGPIO, Arm `0x0F` and the RISC-V paced sampler use GPTMR0 channel 0 in mutually exclusive sessions. A fixed 4 B address uses the timer path with a 6 µs tick at 20 MHz SWD or a 5 µs tick at 30 MHz SWD. A single contiguous range of 8, 12 or 16 B within one 16-byte aligned MEM-AP window uses two, three or four consecutive ticks per group, respectively. Each timer tick issues one bounded 4 B posted read, and the next tick retrieves its value. A completed group contains the values in address order and carries the timestamp of the first read. Foreground drains the last posted value and submits USB frames. Ordinary capture handles SWD in the foreground.

ProbeX Lite FGPIO (HSLink Pro and akaLink Lite) also accepts `0x0F` on an attached Arm JTAG session at the attached clock. The DAP must be closest to TDO with at most one other TAP in BYPASS. Use one 4, 8, 12 or 16 B range within an aligned 16 B window. Multiple words use MEM-AP BD0–BD3. Divide the group period by the word count to obtain a whole number of microseconds per word, at least 5 µs at 30 MHz or 6 µs at 20 MHz. The timestamp marks the first of the sequential reads. Both finite captures and `samples=0` streams use the framing below. Continuous streams follow the same stop and wrap rules as SWD. Concurrent RTT is unavailable over JTAG. Older probes may return `UNAVAILABLE`.

On ProbeX Lite FGPIO (HSLink Pro and akaLink Lite), a fixed 4 B capture at 30 MHz SWD uses the timer path at periods of 10–100 µs. At 33–100 µs the host can interleave RTT up-channel requests on the same AP and clock. An RTT reply can carry up to 64 B during capture. After each sample, the probe admits at most one RTT memory word if the full sequence fits before the next timer interrupt. This includes draining the sample's posted read and restoring its TAR. Other RTT requests receive `BUSY` during capture. Hosts must match replies to request tags and keep reading sample frames while issuing RTT requests.

For the 33–100 µs single-word capture above, `samples=0` starts a continuous stream with one probe timer and one deadline origin. `first_index` is the low 16 bits of the absolute index, and the 64-bit timestamps remain continuous across wrap. An empty-body Arm `0x0F` request stops a continuous stream. Drain the stop acknowledgement and the original stream's `CANCELLED` terminal by tag before issuing other commands. The probe may discard an unpublished sample tail when stopped.

For a sustained timer stream, use `samples_per_frame = 0` (automatic). The automatic frame sizes for 4, 8, 12 and 16 B are 341, 170, 113 and 85 groups when the negotiated response limit permits them. A smaller frame is accepted if the full capture fits into the fourteen sample slots. Reason 4 reports elapsed cycles in the individual timer slot in `lateness_cycles`. Ordinary capture rejects a requested period that cannot fit the minimum wire clocks for one set.

---

## 8. Raw Scan & Peripheral Tunnels (`0x02` / `0x04` / `0x05` / `0x11`–`0x16`)

### 8.1 Raw JTAG (`0x02`) & Raw cJTAG (`0x05`)

Both tunnels are version `1.4` and require configuring the corresponding physical transport (`kind=01` or `kind=02`) via `Control 0x21` first.

| Opcode | Tunnels | Request Body | Success Response Body / Notes |
|---:|---|---|---|
| `0x01` | `0x02` / `0x05` | Empty | 40 B: `major:u8, minor:u8, max_cycles:u16, caps:u32, jtag_bitmap:u32[4], cjtag_bitmap:u32[4]` |
| `0x02` | `0x02` / `0x05` | `flags:u8(0), bit_count:u16, packed_cycles` | Packed scan: 2 bits/cycle (`bit 0=TDI, bit 1=TMS`), 4 cycles/byte LSB-first, max `32,708` cycles; returns `bit_count:u16, packed_tdo` (LSB-first) |
| `0x04` | `0x05` only | `edges:u8` (`1–255`) | cJTAG Escape: toggles TMSC `edges` times while TCKC is high; restore OScan1 with `0x05`; empty reply |
| `0x05` | `0x05` only | `format:u8(9), flags:u8(0)` | cJTAG Set Format: enables OScan1 and synchronizes TAP to Run-Test/Idle; empty reply |
| `0x06` | `0x05` only | `count:u16` (`1–65,535`) | cJTAG Zero-Bit Scan: cycles Idle → Capture/Update-DR → Idle without shifting; empty reply |
| `0x07` | `0x02` / `0x05` | `record_count:u8` + `[info:u8, tdi_bits]` | CMSIS-DAP-style sequence scan: `info` bits 5:0=bits (`0` means 64), bit 6=fixed TMS, bit 7=capture TDO; returns concatenated byte-padded TDO |

### 8.2 WCH Direct Tunnel (`0x04` v1.0)

Available only while `WCH SDI` is active (other transports return `UNSUPPORTED_OPCODE`).

| Opcode | Operation | Request Body | Success Response Body | Supported Registers |
|---:|---|---|---|---|
| `0x01` | Read Interface Reg | `reg:u8` | `value:u32` | `CPBR (0x7C)` RO, `CFGR (0x7D)`, `SHDWCFGR (0x7E)` |
| `0x02` | Write Interface Reg | `reg:u8, value:u16` | Empty | `CFGR (0x7D)`, `SHDWCFGR (0x7E)` |

<a id="spi-通道tunnel-0x11"></a>

### 8.3 SPI Tunnel (`0x11` v1.3)

Header offset 7 (`aux / instance`) selects the logical SPI instance. Each instance maintains independent clock, mode, and CS# state and may be interleaved; `HELLO` and `RESET_SESSION` close all instances. Fixed integers are little-endian; address bytes are wire-ordered.

| Opcode | Command | Request Body | Success Response Body |
|---:|---|---|---|
| `0x01` | `GET_CAPS` | Empty | `instance_mask:u8, mode_mask:u8, flags:u8, reserved:u8, min_hz:u32, max_hz:u32, max_tx:u16, max_rx:u16` (`flags` bits 0–5: DMA, hold CS#, full-duplex, config GPIO, phased read, phased write) |
| `0x02` | `OPEN_CONFIG` | `max_hz:u32, mode:u8 (0–3)` | `actual_hz:u32` (≤ requested) |
| `0x03` | `CLOSE` | Empty | Empty; releases shared pins |
| `0x04` | `GET_STATUS` | Empty | `actual_hz:u32 (0=closed), mode:u8, selected:u8` |
| `0x05` | `GET_PHASE_CAPS` | Empty | `addr_lane_mask:u8, data_lane_mask:u8, max_addr_bytes:u8, max_dummy_units:u8` (lane mask bits 0/1/2 = 1/2/4 lanes) |
| `0x10` | `TRANSFER` | `flags:u8, reserved:u8(0), rx_len:u16, tx_data[]` | `rx_data[rx_len]` (max TX `8,176 B`) |
| `0x11` | `CONFIG_IO` | Empty=sample, `0`=assert reset, `1`=release reset | `CDONE:u8` (instances with config GPIO only) |
| `0x12` | `READ_PHASED` | `cmd:u8, addr_lanes:u8, data_lanes:u8, addr_len:u8, dummy_clocks:u8, rx_len:u16, addr_bytes[addr_len]` | `rx_data[rx_len]` |
| `0x13` | `WRITE_PHASED` | `cmd:u8, addr_lanes:u8, data_lanes:u8, addr_len:u8, dummy_clocks:u8, tx_len:u16, addr_bytes[addr_len], tx_data[tx_len]` | Empty (requires `flags` bit 5) |

- **`TRANSFER` Flags**: `0x01 BEGIN`, `0x02 END`, `0x04 UNSELECTED` (clock with CS# deasserted), `0x08 DUPLEX` (TX and RX lengths must match). Keep CS# asserted across frames with `BEGIN` → `0` → `END`; half-duplex sends TX before reading RX.
- **Phased Transfer Rules**: Must be called while open with CS# released. Command is 1-lane; address is 1-lane or matches `data_lanes`; mode bytes count toward `addr_len` (`1–4 B` for reads; `0 B` with `addr_lanes=1` allowed for writes). `dummy_clocks` must be a multiple of `8 / data_lanes` (max 4 units). Max phased TX is `min(max_tx, wire_payload_limit - 7 - addr_len)`.
- **CS# Timing & Pin Arbitration**: GPIO CS# provides at least 2 actual SCLK cycles of setup and hold time. Instance `0` shares debug pins and is mutually exclusive with debug tunnels. Ordered GPIO+SPI scripting is defined in [ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md#gpio-与-spi-有序执行扩展).

**HSLink Pro v1.0 / v1.2.1 / v1.3.1** exposes SPI2 as logical instance 0 in the default build. TCK/PB11 is SCLK, TDI/PB13 is MOSI, TDO/PB12 is MISO and TMS/PA29 is GPIO CS#. Opening requires matched VTref. The first four `GET_CAPS` bytes are `01 0f 37 00`. Both phase lane masks are `01` because the data translators have fixed directions. `CONFIG_IO` is unavailable. akaLink Lite builds omit this tunnel. Both boards identify as ProbeX Lite. Discover SPI support with `ENUM_TUNNELS` rather than the USB product string.

### 8.4 GPIO, Analog/PWM & CAN Tunnel Index

- **GPIO/PIN (`0x12` v1.1)**: One physical pin per logical instance (`aux` carries `instance`); see [ProbeX-GPIO-Protocol.md](ProbeX-GPIO-Protocol.md).
- **ADC / DAC / PWM (`0x13–0x15` draft)**: See [ProbeX-Analog-PWM-Protocol.md](ProbeX-Analog-PWM-Protocol.md).
- **CAN (`0x16` draft)**: Classic CAN, CAN FD, and SocketCAN bridging; see [ProbeX-CAN-Protocol.md](ProbeX-CAN-Protocol.md).

---

## Appendix A: Clock Frequency Steps & Divider Notes

The following **12 sub-MHz steps** map in order to `freq_bitmap` `bits 101–112`. Each board advertises the steps available for its transport:

`100`, `125`, `200`, `250`, `300`, `400`, `500`, `600`, `700`, `750`, `800`, `900` kHz.

| Transport | Supported Integer MHz Steps | Total Steps (incl. Sub-MHz) |
|---|---|---:|
| JTAG, Arm JTAG, cJTAG, Arm SWD (reference EVK boards; cJTAG on HSLink Pro / akaLink Lite) | 1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 15, 18, 20, 25, 30 | 27 each |
| Arm SWD (HSLink Pro / akaLink Lite) | 1, 2, 3, 4, 8, 10, 12, 15, 18, 20, 30 | 13 (100 and 500 kHz below 1 MHz) |
| WCH SDI (reference EVK boards) | 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 | 22 |
| WCH SDI (HSLink Pro / akaLink Lite) | 1, 2, 5, 6, 9 | 7 (100 and 500 kHz below 1 MHz) |
| WCH RVSWD (FGPIO reference EVK boards) | 1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 15, 18, 20, 24 | 26 |
| WCH RVSWD (HSLink Pro / akaLink Lite) | 1, 2, 5, 10, 15, 20 | 8 (100 and 500 kHz below 1 MHz) |

HSLink Pro and akaLink Lite with FGPIO use 100 kHz, 500 kHz, 1 MHz, 2 MHz, 5 MHz, 10 MHz, 15 MHz, 20 MHz and 30 MHz for four-wire JTAG and Arm JTAG. akaLink Lite also supports 3, 4, 8, 12 and 18 MHz on both interfaces (14 steps total).

ProbeX OB with FGPIO supports up to 30 MHz for four-wire JTAG and up to 25 MHz for cJTAG.

The 30 MHz JTAG value is a formal ProbeX OB release ceiling, not a best-effort experimental step. The release gate uses the `hpm5100evk` target with one 4 B region at a 5 us period (200 kHz), 480 samples per frame, two independent 2,000,000-sample runs, zero late frames, and all intervals inside the requested +/-5% envelope. The packager rejects a ProbeX OB image unless the paced hot paths are in ILM/RAM. The cJTAG OScan1 ceiling for ProbeX OB remains 25 MHz.

- **25 MHz Actual Rate**: Nominal `25,000,000 Hz` uses a `/14` divider at 360 MHz CPU clock, yielding **~25.714 MHz** on the wire; 30 MHz uses `/12`.
- **FGPIO RVSWD High-Speed Steps**: 24 MHz data phase runs at `/15`; 18/20/24 MHz use narrowed low pulses with post-falling-edge sampling.
- **cJTAG Clock**: Configured value is `TCKC`; OScan1 consumes 3 `TCKC` cycles per logical bit (`TCKC / 3` effective bit rate).
- **WCH SDI clock**. The setting is the probe's pulse timing reference. In the diagram below, `T` is its reciprocal. The diagram uses nominal `12T` slots. The target debug interface has an independent time base that governs valid pulse widths and STOP. Extending the gap between 8 MHz packets reduces average throughput and does not qualify a lower native rate.

---

## Appendix B: Physical Wire Timing

Waveforms read left-to-right; dashed breaks omit repeated cycles or data bits.

### B.1 4-Wire JTAG & Arm JTAG

![4-wire JTAG timing](figures/jtag-en.svg)

- Probe updates `TMS`/`TDI` during `TCK` low; target latches on rising edge. High-speed steps may sample previous `TDO` on the next low phase to compensate round-trip delay. Asserting `TMS` on the final shifted bit transitions `Shift` → `Exit1`.
- RISC-V DMI scan length depends on `abits` (`41` bits for 7-bit address: 2 op + 32 data + 7 addr); Arm JTAG-DP `DPACC`/`APACC` is `35` bits (3 req/ACK + 32 data).

### B.2 2-Wire cJTAG (OScan1)

![cJTAG OScan1 timing](figures/cjtag-en.svg)

Each logical TAP bit expands to 3 `TCKC` cycles: cycle 1 drives inverted `TDI` (`nTDI`); cycle 2 drives `TMS`; cycle 3 tri-states `TMSC` and samples `TDO`.

### B.3 Arm SWD

![Arm SWD timing](figures/swd-en.svg)

- 8-bit header (`START(1), APnDP, RnW, A2, A3, Parity, STOP(0), PARK(1)`) → 1 turnaround cycle → 3-bit `ACK` (`001`=OK, `010`=WAIT, `100`=FAULT) → 32-bit LSB-first data + even parity (writes insert 1 turnaround after ACK).
- On `WAIT`/`FAULT`, whether the data phase is driven depends on the request's `ORUNDETECT` flag.

### B.4 WCH SDI (Single-Wire Open-Drain Pulse Width)

![WCH SDI timing](figures/sdi-en.svg)

- T/BDT 004—2024 §6.3.2.2 defines normal 2X mode after reset. In units of the target debug interface period `Ts`, a one stays low for `(1,4)Ts` and a zero for `(6,64)Ts`. The high interval between bits must be in `(1,16)Ts`. A continuous high of `18Ts` generates STOP.
- ProbeX sends MSB first and uses low pulses of about `1.125T` for one and `7T` for zero. Read slots issue a short pulse, release `SWIO` and normally sample at `5T`. Line reset holds the line low for about `512T`.
- HSLink Pro checks SWIO about `3T` after releasing line reset. If still low, the host drives high for about 100 ns after each transmit pulse, then releases the line. Read slots release immediately after the low pulse and sample at about `8.5T` in this mode. The standard header sends the start bit, seven address bits and the read/write bit in order.
- Standard frame is `9` header slots + `32` data slots; Bypass Packet mode compresses the header to `1` slot.

### B.5 WCH RVSWD (2-Wire Short Frame)

![WCH RVSWD timing](figures/rvswd-en.svg)

`SWDIO` transitions while `SWCLK` is high mark `START` and `STOP`. Short frames are fixed at **52 bits** (MSB-first) with 1 trailing clock; 2-bit status `01`=OK, `11`=BUSY.

| Bits | Short Read Frame (52 bits) | Short Write Frame (52 bits) |
|---|---|---|
| `0–6` | Probe sends 7-bit DMI address | Probe sends 7-bit DMI address |
| `7–8` | Read bit `0` + header even parity | Write bit `1` + header even parity |
| `9–13` | `9–11` target turnaround, `12–13` probe re-drive | Same |
| `14–46` | Target returns 32-bit data + even parity | Probe sends 32-bit data + even parity |
| `47–49` | Target reserved + 2-bit status | Target reserved + 2-bit status |
| `50–51` | Probe sends stop bits `11` | Probe sends stop bits `11` |

---

## Appendix C: Reference Board Capability Matrix

Hosts should always discover capabilities dynamically via `GET_FIRMWARE_INFO`, `ENUM_TUNNELS`, `ENUM_DEBUG_TRANSPORTS`, `ELECTRICAL`, and `GET_NATIVE_DEBUG_CAPS`. The table below summarizes current reference boards:

| Board | `profile` ID | Boot Image | Debug Transports | CDC UART | Electrical / VTref (`0x27`) | Status LED (`0x28/0x29`) | Peripheral Tunnels |
|---|---:|---|---|---|---|---|---|
| **HPM5301EVK Lite** | `1` | `flash_xip` / `flash_uf2` | All 6 (30 / 24 / 10 MHz) | UART3 (`PB15/PB14`) | Fixed 3.3 V, `flags=0`, `preset_mask=0x0001` (`3000–3600 mV`) | Unsupported (`UNAVAILABLE`) | SPI `0x11` (inst 0; inst 1 with ext QSPI), GPIO `0x12` |
| **HPM5300EVK** (HPM5361 sim) | `2` | `flash_xip` / `flash_uf2` | All 6 | UART3 | Fixed 3.3 V, `flags=0` | Unsupported (`UNAVAILABLE`) | SPI `0x11` (inst 0), GPIO `0x12` |
| **ProbeX Lite (HSLink Pro v1.0 / v1.2.1 / v1.3.1)** | `3` | **`flash_uf2` required** | All 6 + `nRESET`; HW rev from OTP word 70 high 24 bits (`1.0.0` if 0) | UART2 | VTref sense/loss/presets/auto-follow, `preset_mask=0x0037`, default `5` (Auto) | Supported (off/amber/green/red, 0–100%, PA02 default 5%, PA07 default 3%) | SPI `0x11` (inst 0, default build) |
| **ProbeX OB** | `4` | `flash_uf2` | RISC-V JTAG / cJTAG (no Arm or WCH) | UART2 | Per board config | Per board config | — |
| **ProbeX Plus** | `5` | `flash_xip` / `flash_uf2` | High-speed PLB JTAG (up to 50 MHz) & standard debug transports | Per board | Per board config | Per board config | Per board |
| **ProbeX Lite (akaLink Lite)** | `6` | `flash_uf2` (TinyUF2) / `flash_xip` | All 6 + `nRESET` | UART2 shared with TDI/TDO | SN74LVC1T45 level shifting to VTref (1.7–5.0 V), sensing and loss detection | Blue and yellow LEDs | — |
| **HPM5E00EVK (Ethernet + USB)** | `7` | `flash_xip` | 4-wire JTAG (PLB up to 50 MHz; dual USB `PXETH-` + TCP `:7799`) | None (onboard FT2232 separate) | Fixed 3.3 V (no VTref sense/level shift) | Unsupported | SPI `0x11` (inst 0) |
| **ESP32-C6 Wi-Fi (`probex-firmware-esp`)** | `16` | ESP-IDF | All 6 (JTAG/SWD ≤ 20 MHz, cJTAG/WCH ≤ 10 MHz; TCP `:7799`, max payload `4,092 B`) | Native USB Serial/JTAG console | Fixed 3.3 V | Unsupported | SPI `0x11` (`x1`/`x2`), private GPIO/Reset `0x80` |
| **ProbeX Pico 2 (RP2350)** | `7` | RP2350 BOOTSEL UF2 (`PXP2-`) | All 6 + `nRESET` (PIO up to 30 MHz; USB FS; `Arm 0x10`, `RISC-V 0x3F/0x40`) | UART0 (`GP0/GP1`) | Fixed 3.3 V (no VTref sense) | Unsupported | — |

HPM5E00EVK and Pico 2 both report profile ID `7` in their respective firmware builds. Use the USB product identity and reported capabilities to distinguish them.
