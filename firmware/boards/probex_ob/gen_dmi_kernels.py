#!/usr/bin/env python3
# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
"""Generate jtag_dmi_kernels.S: one register-only 41-bit DMI frame per JTAG rate.

Every DMI frame is a straight-line schedule at 360 MHz with no RAM access.
At 25 and 30 MHz the data bits use an earlier slot than status and address.

  a0/a1 = TDI transition vector, clocks 0..45 (bit n = TDI toggle of clock n)
  a2    = TMS toggle mask for clock 0,  a3 = idle clock count after the frame
  return a0/a1 = TDO samples of clocks 3..43 in bits 0..40

Regenerate with:  python3 gen_dmi_kernels.py > jtag_dmi_kernels.S
"""
import sys

# MHz, low slots, high slots, DMI capture slot (independent of raw JTAG).
RATES = [
    (8, 23, 22, 44),
    (10, 18, 18, 35),
    (12, 15, 15, 29),
    (15, 12, 12, 23),
    (18, 10, 10, 23),
    (20, 9, 9, 21),
    (25, 7, 7, 20),
    (30, 6, 6, 17),
]
CLOCKS = 46          # Select-DR, Capture, Shift, 41 data, Exit1, Update, Idle
FIRST_SAMPLE = 3     # clock whose TDO sample is response bit 0
LAST_SAMPLE = FIRST_SAMPLE + 40  # op, data, and all seven address bits
TMS_TOGGLES = (1, 43, 45)

# At 25 MHz the later slot can latch the next TDO bit on back-to-back
# DMI data reads. Use the qualified data slot in both kernels and retain
# the existing timing for the response status and address.
DMI_25_DATA_CAPTURE = 18
# Slot 17 intermittently lost data bit 19 during 30 MHz streaming on OB.
# Move only the data loads, keeping all 12 TCK slots and the ACK timing.
DMI_30_DATA_CAPTURE = 16


def schedule(low, high, capture, data_capture=None):
    period = low + high
    total = CLOCKS * period
    occ = {}

    def put(cycle, text):
        assert 0 <= cycle < total, (cycle, total)
        assert cycle not in occ, "cycle %d busy: %s / %s" % (cycle, occ[cycle], text)
        occ[cycle] = text

    def free(start):
        while start in occ:
            start += 1
        assert start < total
        return start

    for s in range(CLOCKS):
        b = s * period
        put(b, "sw a4, PROBEX_OB_GPIOB_CLEAR(a3)")
        if s == 0:
            put(b + 1, "sw a2, PROBEX_OB_GPIOA_TOGGLE(a3)")
        elif s in TMS_TOGGLES:
            put(b + 1, "sw a5, PROBEX_OB_GPIOA_TOGGLE(a3)")
        put(b + 2, "sw t1, PROBEX_OB_GPIOB_TOGGLE(a3)")
        put(b + low, "sw a4, PROBEX_OB_GPIOB_SET(a3)")
    loads = {}
    for j in range(FIRST_SAMPLE, LAST_SAMPLE + 1):
        data_bit = FIRST_SAMPLE + 2 <= j < FIRST_SAMPLE + 34
        sample = data_capture if data_bit and data_capture is not None else capture
        loads[j] = j * period + sample
        put(loads[j], "lw t3, PROBEX_OB_GPIOB_DI(a3)")
    put(total - 1, "beqz t5, .Ldmi_done")

    # Next-clock TDI toggle mask, ready before the following clock's cycle 2.
    for s in range(CLOCKS - 1):
        n = s + 1
        src = "a0" if n < 32 else "a1"
        bit = n if n < 32 else n - 32
        c1 = free(s * period + 3)
        put(c1, "bexti t1, %s, %d" % (src, bit))
        c2 = free(c1 + 1)
        put(c2, "slli t1, t1, PROBEX_OB_TDI_PIN")
        assert c2 <= n * period + 1, "t1 not ready for clock %d" % n

    # Sample accumulation: LSB-first into a7 (clocks 3..34), then into a6.
    previous_or = -1
    for j in range(FIRST_SAMPLE, LAST_SAMPLE + 1):
        acc = "a7" if j <= 34 else "a6"
        a = loads[j]
        c_b = free(a + 3)
        put(c_b, "bexti t3, t3, PROBEX_OB_TDO_PIN")
        c_s = free(c_b + 1)
        put(c_s, "slli t3, t3, 31")
        # The accumulator shift is independent of the GPIO load. Issue it
        # early enough to pack the final samples during the TAP exit clocks.
        c_r = free(max(previous_or + 1, a - 2))
        put(c_r, "srli %s, %s, 1" % (acc, acc))
        c_o = free(max(c_s, c_r) + 1)
        put(c_o, "or %s, %s, t3" % (acc, acc))
        previous_or = c_o
        if j < LAST_SAMPLE:
            assert c_o < loads[j + 1], "sample %d chain overruns next load" % j
        else:
            assert c_o < total - 1
    return period, total, occ


def emit(out, mhz, low, high, capture):
    data_capture = {25: DMI_25_DATA_CAPTURE, 30: DMI_30_DATA_CAPTURE}.get(mhz)
    period, total, occ = schedule(low, high, capture, data_capture=data_capture)
    w = out.write
    w("\n    .balign 32\n")
    w("    .global probex_ob_dmi_%d\n" % mhz)
    w("    .type probex_ob_dmi_%d, @function\n" % mhz)
    w("probex_ob_dmi_%d:\n" % mhz)
    w("    mv t5, a3\n")
    w("    li a3, PROBEX_OB_FGPIO_BASE\n")
    w("    li a4, 1 << PROBEX_OB_TCK_PIN\n")
    w("    li a5, 1 << PROBEX_OB_TMS_PIN\n")
    w("    bexti t1, a0, 0\n")
    w("    slli t1, t1, PROBEX_OB_TDI_PIN\n")
    w("    nop\n    nop\n")  # frame starts 32-byte aligned after 8 instructions
    for c in range(total):
        w("    %s\n" % occ.get(c, "nop"))
    # Idle clocks: exactly one period each, TMS/TDI low.
    w(".Ldmi_idle_%d:\n" % mhz)
    idle = {0: "sw a4, PROBEX_OB_GPIOB_CLEAR(a3)",
            low: "sw a4, PROBEX_OB_GPIOB_SET(a3)",
            low + 1: "addi t5, t5, -1",
            period - 1: "bnez t5, .Ldmi_idle_%d" % mhz}
    for c in range(period):
        w("    %s\n" % idle.get(c, "nop"))
    w(".Ldmi_done:\n")
    w("    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)\n")
    high_bits = LAST_SAMPLE - FIRST_SAMPLE + 1 - 32
    w("    srli a1, a6, %d\n" % (32 - high_bits))
    w("    mv a0, a7\n")
    w("    ret\n")
    w("    .size probex_ob_dmi_%d, . - probex_ob_dmi_%d\n" % (mhz, mhz))


def emit_burst_25(out, low, high, capture):
    """Clock a block at 25 MHz, using the 11 idle clocks to prepare each next frame."""
    period, total, occ = schedule(low, high, capture, data_capture=DMI_25_DATA_CAPTURE)
    assert period == 14
    name = "probex_ob_dmi_burst_25"
    w = out.write
    w(f"\n    .balign 32\n    .global {name}\n    .type {name}, @function\n{name}:\n")
    # t0 = current word, t2 = remaining, t4 = wire address, t5 = original count.
    # t6 masks off write data for a read request. The input buffer is mutable staging.
    for insn in ("mv t0, a0", "mv t2, a1", "mv t5, a1", "mv t4, a2", "neg t6, a3",
                 "li a3, PROBEX_OB_FGPIO_BASE", "li a4, 1 << PROBEX_OB_TCK_PIN",
                 "li a5, 1 << PROBEX_OB_TMS_PIN", "lw a6, 0(t0)"):
        w(f"    {insn}\n")
    pack = {
        1: "and a6, a6, t6", 2: "andi a2, t6, 24", 3: "xori a2, a2, 8",
        4: "slli a0, a6, 5", 5: "or a0, a0, a2", 6: "srli a1, a6, 27",
        8: "or a1, a1, t4", 9: "slli a6, a0, 1", 10: "srli a7, a0, 31",
        11: "xor a0, a0, a6", 12: "slli a6, a1, 1", 13: "or a6, a6, a7",
        15: "xor a1, a1, a6", 16: "mv a2, a5", 17: "li t1, 0",
    }
    for insn in pack.values():
        w(f"    {insn}\n")
    w("    j .Lburst_25_frame\n    .balign 32\n.Lburst_25_frame:\n")
    occ[total - 1] = "nop"
    for cycle in range(total):
        w(f"    {occ.get(cycle, 'nop')}\n")

    # Keep issuing idle clocks on failures. Stage the response and return only
    # the successfully completed prefix to the caller.
    idle = {
        1: "andi t3, a7, 3", 2: "srli a6, a6, 23", 3: "slli a6, a6, 30",
        4: "srli a7, a7, 2", 5: "or a7, a7, a6", 6: "sw a7, 0(t0)",
        8: "addi t2, t2, -1", 9: "snez a0, t2", 10: "slli a0, a0, 2",
        11: "add t0, t0, a0", 12: "lw a6, 0(t0)",
    }
    idle.update({period + cycle: insn for cycle, insn in pack.items()})
    # Pick finish or the next frame without branching during the idle clocks.
    # The two lla pseudos each consume two slots.
    idle.update({
        50: "snez a6, t3", 51: "seqz a7, t2", 52: "or a6, a6, a7",
        53: "neg a6, a6", 54: "lla a7, .Lburst_25_done", 55: None,
        57: "lla t1, .Lburst_25_frame", 58: None, 59: "xor a7, a7, t1",
        60: "and a7, a7, a6", 61: "xor a7, a7, t1", 62: "li t1, 0",
        11 * period - 1: "jr a7",
    })
    for cycle in range(11 * period):
        phase = cycle % period
        if phase == 0 or phase == low:
            assert cycle not in idle
            op = "CLEAR" if phase == 0 else "SET"
            w(f"    sw a4, PROBEX_OB_GPIOB_{op}(a3)\n")
        elif idle.get(cycle, "nop") is not None:
            w(f"    {idle.get(cycle, 'nop')}\n")
    w(" .Lburst_25_done:\n    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)\n")
    w("    snez a0, t3\n    sub a0, t5, a0\n    sub a0, a0, t2\n    mv a1, t3\n    ret\n")
    w(f"    .size {name}, . - {name}\n")


def main():
    out = sys.stdout
    out.write("/*\n * Copyright (c) 2026, ProbeX Contributors\n * SPDX-License-Identifier: BSD-3-Clause\n */\n")
    out.write("/* Generated by gen_dmi_kernels.py - do not edit. */\n")
    out.write("#include \"jtag_clocks.h\"\n\n")
    out.write("    .section .fast.probex_ob_scan,\"ax\",@progbits\n")
    out.write("    .option push\n    .option norvc\n    .option norelax\n")
    for mhz, low, high, capture in RATES:
        # Local labels must be unique per kernel: rename the shared done label.
        import io
        buf = io.StringIO()
        emit(buf, mhz, low, high, capture)
        out.write(buf.getvalue().replace(".Ldmi_done", ".Ldmi_done_%d" % mhz))
        if mhz == 25:
            emit_burst_25(out, low, high, capture)
    out.write("\n    .option pop\n")


if __name__ == "__main__":
    main()
