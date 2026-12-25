#!/usr/bin/env python3
"""Standalone Open-Source AGM Supra Bitstream Builder for AG32 ProbeX.

Supports all three mainstream AG32 packages (same 2K-LUT / 4-M9K AGRV2K die):
  - l100 : AGRV2KL100 (LQFP100 - AG32VF407VET6 / AG32VH407 dev boards)
  - l48  : AGRV2KL48  (LQFP48  - AG32VF303CCT6 / AG32VF407CCT6 BluePill footprint)
  - q32  : AGRV2KQ32  (QFN32   - AG32VF303K8U6 / AG32VF407K USB-stick debugger)

Supports two bitstream modes:
  - fpga         : 160 MHz AHB -> 80 MHz ProbeX Hardware Command Streamer
                   (20 MHz 50%-duty / 26.67 MHz fast SWD/JTAG + RVSWD +
                    200+ kS/s zero-jitter paced loop + 8-pin C PIN_MUX)
  - gpio-allpins : 200 MHz AHB / 100 MHz BUSCLK 0-LUT all-free-pins-to-GPIO0..9
                   + USB0 device fallback bitstream (pure-C pin selection without Supra)

Usage:
    python build_ag32_fpga.py --package l100 --mode fpga
    python build_ag32_fpga.py --package all --mode both --out-dir prebuilt
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
RTL_DIR = HERE / "rtl"
OUT_DIR_DEFAULT = HERE / "prebuilt"

PACKAGE_SPECS = {
    "l100": {
        "device": "AGRV2KL100",
        "usb_pins": {"PIN_70", "PIN_71"},
        "jtag_pins": {"PIN_72", "PIN_76", "PIN_77", "PIN_89", "PIN_90"},
        "fpga_ve": """SYSCLK 160
BUSCLK 80
HSECLK 8
PLLPFD 8.0
PLLVCO 480.0

USB0 device

# CDC-UART bridge (UART0)
UART0_UARTRXD PIN_46
UART0_UARTTXD PIN_45

# Hardware I2C0 (zero-LUT hard peripheral on spare pins)
I2C0_SCL     PIN_35
I2C0_SDA     PIN_36

# Optional GPIO8 pins for 0-LUT ITIM GPIO bit-bang fallback / onboard header / LED
GPIO8_0      PIN_44
GPIO8_1      PIN_41
GPIO8_2      PIN_38
GPIO8_3      PIN_98

# 8-pin software-routable debug pad pool (remap SWCLK/SWDIO/TDI/TDO/nRST/nTRST/DIR in pure C via PIN_MUX @ 0x30!)
dbg_pad[0]   PIN_4
dbg_pad[1]   PIN_3
dbg_pad[2]   PIN_2
dbg_pad[3]   PIN_7
dbg_pad[4]   PIN_15
dbg_pad[5]   PIN_1
dbg_pad[6]   PIN_5
dbg_pad[7]   PIN_16
""",
        # Ordered user pins for 0-LUT all-pins-to-GPIO+AF bitstream (excludes USB0 & self-JTAG)
        # First pins align with high-value AG32 hard-IP AFs (SPI0, I2C0, UART0, GPIO8)!
        "allpins_ve": """SYSCLK 200
BUSCLK 100
HSECLK 8
PLLPFD 8.0
PLLVCO 600.0

USB0 device

# SPI0 (GPIO0_0..3, GPIO4_5..6)
GPIO0_0      PIN_2
GPIO0_1      PIN_4
GPIO0_2      PIN_3
GPIO0_3      PIN_97
GPIO4_5      PIN_98
GPIO4_6      PIN_5

# I2C0 (GPIO3_4..5) & I2C1 (GPIO3_6..7)
GPIO3_4      PIN_35
GPIO3_5      PIN_36
GPIO3_6      PIN_33
GPIO3_7      PIN_34

# UART0 (GPIO6_1=RXD, GPIO7_6=TXD) & UART1 (GPIO6_3=RXD, GPIO8_0=TXD)
GPIO6_1      PIN_46
GPIO7_6      PIN_45
GPIO6_3      PIN_66
GPIO8_0      PIN_44

# Debug / General GPIO bank (GPIO8_1..7, GPIO1..2, GPIO4..5)
GPIO8_1      PIN_41
GPIO8_2      PIN_38
GPIO8_3      PIN_39
GPIO8_4      PIN_40
GPIO8_5      PIN_42
GPIO8_6      PIN_43
GPIO8_7      PIN_47
GPIO1_0      PIN_1
GPIO1_1      PIN_7
GPIO1_2      PIN_15
GPIO1_3      PIN_16
GPIO1_4      PIN_17
GPIO1_5      PIN_18
GPIO1_6      PIN_23
GPIO1_7      PIN_24
GPIO2_0      PIN_25
GPIO2_1      PIN_26
GPIO2_2      PIN_29
GPIO2_3      PIN_30
GPIO2_4      PIN_31
GPIO2_5      PIN_32
GPIO2_6      PIN_37
GPIO2_7      PIN_48
GPIO4_0      PIN_51
GPIO4_1      PIN_52
GPIO4_2      PIN_53
GPIO4_3      PIN_54
GPIO4_4      PIN_55
GPIO5_0      PIN_56
GPIO5_1      PIN_57
GPIO5_2      PIN_58
GPIO5_3      PIN_59
GPIO5_4      PIN_60
GPIO5_5      PIN_61
GPIO5_6      PIN_62
GPIO5_7      PIN_63
GPIO6_0      PIN_64
GPIO6_2      PIN_65
GPIO6_4      PIN_67
GPIO6_5      PIN_68
GPIO6_6      PIN_69
GPIO6_7      PIN_78
GPIO7_0      PIN_79
GPIO7_1      PIN_80
GPIO7_2      PIN_81
GPIO7_3      PIN_82
GPIO7_4      PIN_83
GPIO7_5      PIN_84
GPIO7_7      PIN_85
GPIO9_0      PIN_86
GPIO9_1      PIN_87
GPIO9_2      PIN_88
GPIO9_3      PIN_91
GPIO9_4      PIN_92
GPIO9_5      PIN_93
GPIO9_6      PIN_95
GPIO9_7      PIN_96
""",
    },
    "l48": {
        "device": "AGRV2KL48",
        "usb_pins": {"PIN_32", "PIN_33"},
        "jtag_pins": {"PIN_34", "PIN_37", "PIN_38", "PIN_39", "PIN_40"},
        "fpga_ve": """SYSCLK 160
BUSCLK 80
HSECLK 8
PLLPFD 8.0
PLLVCO 480.0

USB0 device

# CDC-UART bridge (UART0 on STM32 PA9/PA10 footprint)
UART0_UARTTXD PIN_30
UART0_UARTRXD PIN_31

# Hardware I2C0 on PB6/PB7 footprint
I2C0_SCL      PIN_42
I2C0_SDA      PIN_43

# GPIO8 pins for 0-LUT fallback / status LED (PB12..PB15 + PC13)
GPIO8_0       PIN_25
GPIO8_1       PIN_26
GPIO8_2       PIN_27
GPIO8_3       PIN_28
GPIO4_0       PIN_2

# 8-pin software-routable debug pad pool (PA2..PA7, PB0..PB1; remap in pure C via PIN_MUX @ 0x30!)
dbg_pad[0]    PIN_15
dbg_pad[1]    PIN_17
dbg_pad[2]    PIN_16
dbg_pad[3]    PIN_14
dbg_pad[4]    PIN_18
dbg_pad[5]    PIN_19
dbg_pad[6]    PIN_13
dbg_pad[7]    PIN_12
""",
        "allpins_ve": """SYSCLK 200
BUSCLK 100
HSECLK 8
PLLPFD 8.0
PLLVCO 600.0

USB0 device

# UART0 (GPIO6_1=RXD=PA10, GPIO7_6=TXD=PA9)
GPIO7_6       PIN_30
GPIO6_1       PIN_31

# I2C0 (GPIO3_4=SCL=PB6, GPIO3_5=SDA=PB7)
GPIO3_4       PIN_42
GPIO3_5       PIN_43

# SPI0 (GPIO0_0=SI=PA7, GPIO0_1=SO=PA6, GPIO4_5=SCK=PA5, GPIO4_6=CSN=PA4)
GPIO0_0       PIN_17
GPIO0_1       PIN_16
GPIO4_5       PIN_15
GPIO4_6       PIN_14

# GPIO8 bank (PB12..PB15, PA0..PA3) + remaining free LQFP48 pins
GPIO8_0       PIN_25
GPIO8_1       PIN_26
GPIO8_2       PIN_27
GPIO8_3       PIN_28
GPIO8_4       PIN_10
GPIO8_5       PIN_11
GPIO8_6       PIN_12
GPIO8_7       PIN_13
GPIO4_0       PIN_2
GPIO1_0       PIN_18
GPIO1_1       PIN_19
GPIO1_2       PIN_20
GPIO1_3       PIN_21
GPIO1_4       PIN_22
GPIO1_5       PIN_29
GPIO1_6       PIN_35
GPIO1_7       PIN_41
GPIO2_0       PIN_45
GPIO2_1       PIN_46
""",
    },
    "q32": {
        "device": "AGRV2KQ32",
        "usb_pins": {"PIN_21", "PIN_22"},
        "jtag_pins": {"PIN_23", "PIN_24", "PIN_25", "PIN_26", "PIN_27"},
        "fpga_ve": """SYSCLK 160
BUSCLK 80
HSECLK 8
PLLPFD 8.0
PLLVCO 480.0

USB0 device

# CDC-UART bridge (UART0 on adjacent QFN32 pins 28/29)
UART0_UARTTXD PIN_28
UART0_UARTRXD PIN_29

# GPIO8 pins for 0-LUT fallback / status LED
GPIO8_0       PIN_7
GPIO8_1       PIN_18
GPIO8_2       PIN_19
GPIO8_3       PIN_20
GPIO4_0       PIN_1

# 8-pin software-routable debug pad pool (PA1..PA7 + PIN_15; remap in pure C via PIN_MUX @ 0x30!)
dbg_pad[0]    PIN_12
dbg_pad[1]    PIN_14
dbg_pad[2]    PIN_13
dbg_pad[3]    PIN_11
dbg_pad[4]    PIN_15
dbg_pad[5]    PIN_10
dbg_pad[6]    PIN_9
dbg_pad[7]    PIN_8
""",
        "allpins_ve": """SYSCLK 200
BUSCLK 100
HSECLK 8
PLLPFD 8.0
PLLVCO 600.0

USB0 device

# UART0 (GPIO7_6=TXD, GPIO6_1=RXD)
GPIO7_6       PIN_28
GPIO6_1       PIN_29

# SPI0 (GPIO0_0=SI, GPIO0_1=SO, GPIO4_5=SCK, GPIO4_6=CSN)
GPIO0_0       PIN_14
GPIO0_1       PIN_13
GPIO4_5       PIN_12
GPIO4_6       PIN_11

# I2C0 (GPIO3_4=SCL, GPIO3_5=SDA)
GPIO3_4       PIN_18
GPIO3_5       PIN_19

# GPIO8 bank + all remaining free QFN32 user pins (excludes USB PIN_21/22 & JTAG PIN_23..27)
GPIO8_0       PIN_7
GPIO8_1       PIN_8
GPIO8_2       PIN_9
GPIO8_3       PIN_10
GPIO8_4       PIN_15
GPIO8_5       PIN_20
GPIO8_6       PIN_31
GPIO8_7       PIN_1
GPIO1_0       PIN_2
GPIO1_1       PIN_3
GPIO1_2       PIN_5
""",
    },
}


def find_agrv_sdk() -> Path:
    candidates = []
    for var in ("AGRV_SDK_DIR", "Z1_AGRV_SDK"):
        v = os.environ.get(var, "").strip()
        if v:
            candidates.append(Path(v))
    home = Path.home()
    if os.name == "nt":
        candidates.extend([home / ".platformio", Path(r"C:\AgRV_pio"), Path(r"D:\AgRV_pio"), Path(r"F:\AgRV_pio")])
    else:
        candidates.extend([home / ".platformio", home / "AgRV_pio", Path("/opt/AgRV_pio")])
    yosys_rel = Path("packages/tool-agrv_logic/map/bin") / ("yosys.exe" if os.name == "nt" else "yosys")
    for c in candidates:
        if (c / yosys_rel).is_file():
            return c
    raise FileNotFoundError(f"AgRV SDK (Supra + Yosys) not found; set AGRV_SDK_DIR. Tried: {candidates}")


def agrv_tools(sdk: Path):
    gen_vlog = sdk / "platforms/AgRV/etc/gen_vlog"
    bin_dir = sdk / "packages/tool-agrv_logic/bin"
    if os.name == "nt":
        af_cmd = bin_dir / "af_cmd.bat"
        af_run = bin_dir / "af_run.bat"
        yosys = sdk / "packages/tool-agrv_logic/map/bin/yosys.exe"
    else:
        af_cmd = next((bin_dir / n for n in ("af_cmd", "af_cmd.sh", "af") if (bin_dir / n).is_file()), bin_dir / "af")
        af_run = next((bin_dir / n for n in ("af_run", "af_run.sh", "af") if (bin_dir / n).is_file()), bin_dir / "af")
        yosys = sdk / "packages/tool-agrv_logic/map/bin/yosys"
    return gen_vlog, af_cmd, af_run, yosys


def wrap_cmd(exe: Path, *args) -> list[str]:
    s = str(exe)
    sa = [str(a) for a in args]
    if os.name == "nt" and s.lower().endswith((".bat", ".cmd")):
        return ["cmd.exe", "/c", s, *sa]
    if os.name != "nt" and exe.name == "af" and "--flow" in sa and "--batch" not in sa:
        return [s, "--batch", *sa]
    return [s, *sa]


ASF_TXT = """# Required by AG32 USB0 PHY: enable D+ pull-up / D- pull-down pad controls
set_config -loc 0 1 3 CFG_PULLUP_ENB 1'b0
set_config -loc 0 1 3 CFG_PULLDN_ENB 1'b0
"""

SDC_FPGA_TXT = """create_clock -name PIN_HSI -period 100.000 [get_ports PIN_HSI]
create_clock -name PIN_HSE -period 125.000 [get_ports PIN_HSE]
create_clock -name PIN_OSC -period 125.000 [get_ports PIN_OSC]
set_clock_groups -asynchronous -group PIN_HSI
set_clock_groups -asynchronous -group PIN_HSE
set_clock_groups -asynchronous -group PIN_OSC
derive_pll_clocks -create_base_clocks
set_false_path -from rv32|resetn_out
set_false_path -from rv32|sys_ctrl_stop
set_false_path -from [get_ports {dbg_pad[*]}]
set_false_path -to   [get_ports {dbg_pad[*]}]
set SYS_CLK [get_clocks pll_inst|*clk*0*]
set FAB_CLK [get_clocks pll_inst|*clk*3*]
set_clock_groups -asynchronous -group $SYS_CLK -group $FAB_CLK
set_false_path -from $SYS_CLK -to [get_pins *|AsyncReset]
set_false_path -from $FAB_CLK -to [get_pins *|AsyncReset]
"""

SDC_GPIO_TXT = """create_clock -name PIN_HSI -period 100.000 [get_ports PIN_HSI]
create_clock -name PIN_HSE -period 125.000 [get_ports PIN_HSE]
create_clock -name PIN_OSC -period 125.000 [get_ports PIN_OSC]
set_clock_groups -asynchronous -group PIN_HSI
set_clock_groups -asynchronous -group PIN_HSE
set_clock_groups -asynchronous -group PIN_OSC
derive_pll_clocks -create_base_clocks
set_false_path -from rv32|resetn_out
set_false_path -from rv32|sys_ctrl_stop
"""

TOP_IP_V = r"""`timescale 1ns/1ps
module ag32_fpga_probex_ip (
  inout       [7:0]  dbg_pad,
  input              sys_clock,
  input              bus_clock,
  input              resetn,
  input              stop,
  output tri0 [2:0]  pll_phasecounterselect,
  output tri0        pll_phasestep,
  output tri0        pll_phaseupdown,
  input              pll_phasedone,
  input       [1:0]  mem_ahb_htrans,
  input              mem_ahb_hready,
  input              mem_ahb_hwrite,
  input       [31:0] mem_ahb_haddr,
  input       [2:0]  mem_ahb_hsize,
  input       [2:0]  mem_ahb_hburst,
  input       [31:0] mem_ahb_hwdata,
  output tri1        mem_ahb_hreadyout,
  output tri0        mem_ahb_hresp,
  output tri0 [31:0] mem_ahb_hrdata,
  output tri0        slave_ahb_hsel,
  output tri1        slave_ahb_hready,
  input              slave_ahb_hreadyout,
  output tri0 [1:0]  slave_ahb_htrans,
  output tri0 [2:0]  slave_ahb_hsize,
  output tri0 [2:0]  slave_ahb_hburst,
  output tri0        slave_ahb_hwrite,
  output tri0 [31:0] slave_ahb_haddr,
  output tri0 [31:0] slave_ahb_hwdata,
  input              slave_ahb_hresp,
  input       [31:0] slave_ahb_hrdata,
  output tri0 [3:0]  ext_dma_DMACBREQ,
  output tri0 [3:0]  ext_dma_DMACLBREQ,
  output tri0 [3:0]  ext_dma_DMACSREQ,
  output tri0 [3:0]  ext_dma_DMACLSREQ,
  input       [3:0]  ext_dma_DMACCLR,
  input       [3:0]  ext_dma_DMACTC,
  output tri0 [3:0]  local_int
);
  assign pll_phasecounterselect = 3'd0;
  assign pll_phasestep          = 1'b0;
  assign pll_phaseupdown        = 1'b0;

  wire irq_w;

  ag32_ahb_probex_top #(
    .TX_ADDR_W    (8),
    .RX_ADDR_W    (9),
    .FAB_CLK_HZ   (80000000),
    .ENABLE_PACED (1)
  ) u_agpx (
    .sys_clock     (sys_clock),
    .fab_clk       (bus_clock),
    .resetn        (resetn),
    .ahb_htrans    (mem_ahb_htrans),
    .ahb_hwrite    (mem_ahb_hwrite),
    .ahb_haddr     (mem_ahb_haddr),
    .ahb_hwdata    (mem_ahb_hwdata),
    .ahb_hreadyout (mem_ahb_hreadyout),
    .ahb_hresp     (mem_ahb_hresp),
    .ahb_hrdata    (mem_ahb_hrdata),
    .irq_o         (irq_w),
    .dbg_pad       (dbg_pad)
  );

  assign slave_ahb_hsel    = 1'b0;
  assign slave_ahb_hready  = 1'b1;
  assign slave_ahb_htrans  = 2'b00;
  assign slave_ahb_hsize   = 3'b000;
  assign slave_ahb_hburst  = 3'b000;
  assign slave_ahb_hwrite  = 1'b0;
  assign slave_ahb_haddr   = 32'd0;
  assign slave_ahb_hwdata  = 32'd0;
  assign ext_dma_DMACBREQ  = 4'd0;
  assign ext_dma_DMACLBREQ = 4'd0;
  assign ext_dma_DMACSREQ  = 4'd0;
  assign ext_dma_DMACLSREQ = 4'd0;
  assign local_int         = {3'd0, irq_w};
endmodule
"""

PNR_TCL = """
set MODE NATIVE
file mkdir alta_logs
file mkdir alta_db
alta::begin_log_cmd alta_logs/run.log alta_logs/run.err
set_seed_rand {seed}
load_architect -type {device}
read_design -top {design} -ve {design}.vex -qsf "" alta_db/flatten.vx -hierachy 1
source ./{design}.asf
read_sdc {design}.sdc
set_mode -skew basic -effort {effort} -fitting timing_more -fitter full
place_pseudo -user_io -place_io -place_pll -place_gclk -warn_io
place_and_route_design -quiet -retry {retry}
report_timing -verbose 1 -setup -file alta_db/setup_summary.rpt
report_timing -verbose 1 -hold -file alta_db/hold_summary.rpt
report_timing -fmax -file alta_db/fmax.rpt
write_routed_design {design}_routed.v
bitgen normal -prg {design}.prg -bin {design}.bin
alta::bin_to_asc {design}.bin {design}.inc
exit
"""


def run(cmd, cwd: Path):
    print(">>>", " ".join(str(x) for x in cmd), flush=True)
    subprocess.run([str(x) for x in cmd], cwd=str(cwd), check=True)


def build_one(pkg: str, mode: str, args, sdk: Path) -> None:
    t0 = time.perf_counter()
    spec = PACKAGE_SPECS[pkg]
    device = spec["device"]
    design = f"ag32_fpga_probex_{pkg}" if mode == "fpga" else f"ag32_gpio_allpins_{pkg}"
    gen_vlog, af_cmd, af_run, yosys = agrv_tools(sdk)

    work = args.work_dir / f"{design}"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    print(f"\n==================== [{design}] device={device} mode={mode} ====================", flush=True)
    ve_txt = spec["fpga_ve"] if mode == "fpga" else spec["allpins_ve"]
    sdc_txt = SDC_FPGA_TXT if mode == "fpga" else SDC_GPIO_TXT
    (work / f"{design}.ve").write_text(ve_txt, encoding="utf-8")
    (work / f"{design}.asf").write_text(ASF_TXT, encoding="utf-8")
    (work / f"{design}.sdc").write_text(sdc_txt, encoding="utf-8")
    (work / f"{design}.pre_map.asf").write_text("", encoding="utf-8")

    if mode == "fpga":
        ip_path = work / "ag32_fpga_probex_ip.v"
        ip_path.write_text(TOP_IP_V, encoding="utf-8")
        rtl_files = [
            RTL_DIR / "sync_fifo_sdp.v",
            RTL_DIR / "dbg_cmd_streamer.v",
            RTL_DIR / "ag32_ahb_probex_top.v",
        ]
        # 1. Generate MCU+PLL shell + custom IP wrapper via gen_vlog
        run([sys.executable, gen_vlog, "-F", "-c", work / f"{design}.hx", "-s", "-d", device,
             "-x", work / f"{design}.vex", work / f"{design}.ve", work / f"{design}.v", "-m", ip_path], work)
        # 2. Setup Supra project & run Yosys synthesis
        run(wrap_cmd(af_cmd, "--setup", "--design", design, "--device", device,
                     "--verilog", f"{design}.v", ip_path, *rtl_files), work)
    else:
        # 0-LUT pure GPIO + hard-AF bitstream (no custom FPGA IP!)
        run([sys.executable, gen_vlog, "-F", "-c", work / f"{design}.hx", "-s", "-d", device,
             "-x", work / f"{design}.vex", work / f"{design}.ve", work / f"{design}.v"], work)
        run(wrap_cmd(af_cmd, "--setup", "--design", design, "--device", device,
                     "--verilog", f"{design}.v"), work)

    (work / f"{design}.pre_map.asf").write_text("", encoding="utf-8")
    run([yosys, "-TQd", "-v", "1", "-L", "map.log", "-c", "af_map.tcl"], work)

    vqm_txt = (work / f"{design}.vqm").read_text(encoding="utf-8", errors="replace")
    lut_cnt = len(re.findall(r"\bcycloneive_lcell_comb\b", vqm_txt))
    m9k_cnt = len(re.findall(r"\bcycloneive_ram_block\b|\balta_bram9k\b", vqm_txt))
    print(f"[SYNTH] {design}: LUT={lut_cnt} BRAM/M9K={m9k_cnt}", flush=True)

    # 3. Flatten netlist into alta_db/flatten.vx
    fl = subprocess.run(
        wrap_cmd(af_run, "--mode", "NATIVE", "--flow", "FLATTEN"),
        cwd=str(work), capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    m_cl = re.search(r"Total Packed Logic Clusters#\s*:\s*(\d+)/(\d+)", fl.stdout)
    clusters = m_cl.group(0) if m_cl else "0/128 (0-LUT)"
    print(f"[FLATTEN] rc={fl.returncode} | {clusters}", flush=True)
    if fl.returncode != 0:
        print(fl.stdout[-2000:], flush=True)
        raise subprocess.CalledProcessError(fl.returncode, fl.args)

    # 4. Supra P&R + timing + bitgen
    (work / "pnr.tcl").write_text(
        PNR_TCL.format(seed=args.seed, device=device, design=design, effort=args.effort, retry=args.retry),
        encoding="utf-8",
    )
    run(wrap_cmd(af_cmd, "-F", "pnr.tcl"), work)

    run_log = (work / "alta_logs/run.log").read_text(encoding="utf-8", errors="ignore")
    setup_rpt = (work / "alta_db/setup_summary.rpt").read_text(encoding="utf-8", errors="ignore")
    hold_rpt = (work / "alta_db/hold_summary.rpt").read_text(encoding="utf-8", errors="ignore")

    for pat in (r"Total.*LUT.*", r"Total.*BRAM.*", r"Total.*M9K.*", r"Tile.*"):
        for m in re.finditer(pat, run_log, re.IGNORECASE):
            print("[UTIL]", m.group(0).strip())

    print("=== SETUP SUMMARY ===")
    for line in setup_rpt.splitlines()[:18]:
        if line.strip():
            print(" ", line)
    print("=== HOLD SUMMARY ===")
    for line in hold_rpt.splitlines()[:18]:
        if line.strip():
            print(" ", line)

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for ext in (".bin", ".inc"):
        src = work / f"{design}{ext}"
        if src.is_file():
            shutil.copy2(src, args.out_dir / src.name)
            print(f"[OUT] {args.out_dir / src.name} ({src.stat().st_size} B)")

    print(f"[DONE] {design} built in {time.perf_counter() - t0:.1f} s", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--package", choices=["l100", "l48", "q32", "all"], default="l100")
    ap.add_argument("--mode", choices=["fpga", "gpio-allpins", "both"], default="fpga")
    ap.add_argument("--seed", type=int, default=2143)
    ap.add_argument("--effort", choices=["basic", "normal", "high", "highest"], default="high")
    ap.add_argument("--retry", type=int, default=1)
    ap.add_argument("--work-dir", type=Path, default=Path(tempfile.gettempdir()) / "ag32_probex_pnr")
    ap.add_argument("--out-dir", type=Path, default=OUT_DIR_DEFAULT)
    args = ap.parse_args()

    sdk = find_agrv_sdk()
    print(f"[AG32_FPGA] SDK={sdk}", flush=True)

    pkgs = ["l100", "l48", "q32"] if args.package == "all" else [args.package]
    modes = ["fpga", "gpio-allpins"] if args.mode == "both" else [args.mode]
    for p in pkgs:
        for m in modes:
            build_one(p, m, args, sdk)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
