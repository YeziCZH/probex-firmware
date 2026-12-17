<!--
Copyright (c) 2026, ProbeX Contributors
SPDX-License-Identifier: BSD-3-Clause
-->

# ProbeX firmware API

- @ref probex_platform covers MCU timing, interrupt masking, USB setup and reset diagnostics.
- @ref probex_board covers board lifecycle, target voltage and reset, debug pin ownership, and timed capture.
- @ref probex_transport covers wire ownership, TAP operations and generation-bound DMI acceleration.
- @ref probex_target covers target-side register and memory access and sampling.
- @ref probex_usb_api covers endpoint buffers, protocol reset and deferred reboot.
- @ref probex_uf2 covers the bootloader board port and the ProbeX OB reset handoff.

The wire protocol and host-visible status values are specified in `firmware/docs/ProbeX-Protocol.md`.
