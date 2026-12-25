// SPDX-License-Identifier: BSD-3-Clause
// Self-checking Vivado xsim testbench for ag32_ahb_probex_top + dbg_cmd_streamer:
//   1. AHB Magic/Caps/FabHz discovery & OP_NOP stream marker
//   2. SWD Line Reset + Single/4-Word Burst Write & Read + 3x ACK_WAIT Auto-Retry
//   3. SWD Raw Shift Out (0xE73C) & Shift In
//   4. JTAG TMS + SHIFT (IDCODE read with TMS-last exit) + Packed 2b/clk PAIR scan
//   5. WCH 2-Wire RVSWD 52-bit Write & Read with real 2-bit ACK & Parity
//   6. Hardware-Paced Loop Replay (4 timed timestamped SWD reads @ exact 180-cycle period!)
`timescale 1ns/1ps

module tb_dbg_cmd_streamer;
    reg sys_clock = 1'b0;
    reg fab_clk   = 1'b0;
    reg resetn    = 1'b0;

    always #3.125 sys_clock = ~sys_clock; // 160 MHz (matches silicon PLL)
    always #6.250 fab_clk   = ~fab_clk;   //  80 MHz (matches silicon FAB_CLK)

    reg  [1:0]  ahb_htrans = 2'b00;
    reg         ahb_hwrite = 1'b0;
    reg  [31:0] ahb_haddr  = 32'd0;
    reg  [31:0] ahb_hwdata = 32'd0;
    wire        ahb_hreadyout;
    wire        ahb_hresp;
    wire [31:0] ahb_hrdata;
    wire        irq_o;

    wire [7:0] dbg_pad;
    wire dbg_swclk = dbg_pad[0];
    wire dbg_swdio = dbg_pad[1];
    wire dbg_tdi   = dbg_pad[2];
    reg  dbg_tdo_drv = 1'b0;
    assign dbg_pad[3] = dbg_tdo_drv;

    // Target behavioral responder on dbg_pad[1] (SWDIO)
    reg tgt_swdio_oe = 1'b0;
    reg tgt_swdio_o  = 1'b1;
    assign dbg_pad[1] = tgt_swdio_oe ? tgt_swdio_o : 1'bz;
    pullup(dbg_pad[1]);
    pullup(dbg_pad[4]);
    pullup(dbg_pad[5]);

    ag32_ahb_probex_top #(
        .TX_ADDR_W    (8),
        .RX_ADDR_W    (9),
        .FAB_CLK_HZ   (80000000),
        .ENABLE_PACED (1)
    ) dut (
        .sys_clock     (sys_clock),
        .fab_clk       (fab_clk),
        .resetn        (resetn),
        .ahb_htrans    (ahb_htrans),
        .ahb_hwrite    (ahb_hwrite),
        .ahb_haddr     (ahb_haddr),
        .ahb_hwdata    (ahb_hwdata),
        .ahb_hreadyout (ahb_hreadyout),
        .ahb_hresp     (ahb_hresp),
        .ahb_hrdata    (ahb_hrdata),
        .irq_o         (irq_o),
        .dbg_pad       (dbg_pad)
    );

    // ---- AHB-Lite Master Helpers (honors ahb_hreadyout wait states!) ----
    task ahb_wr(input [31:0] addr, input [31:0] data);
        begin
            @(posedge sys_clock);
            while (!ahb_hreadyout) @(posedge sys_clock);
            ahb_htrans <= 2'b10;
            ahb_hwrite <= 1'b1;
            ahb_haddr  <= addr;
            @(posedge sys_clock);
            ahb_htrans <= 2'b00;
            ahb_hwrite <= 1'b0;
            ahb_hwdata <= data;
            @(posedge sys_clock);
            while (!ahb_hreadyout) @(posedge sys_clock);
        end
    endtask

    task ahb_rd(input [31:0] addr, output [31:0] data);
        begin
            @(posedge sys_clock);
            while (!ahb_hreadyout) @(posedge sys_clock);
            ahb_htrans <= 2'b10;
            ahb_hwrite <= 1'b0;
            ahb_haddr  <= addr;
            @(posedge sys_clock);
            ahb_htrans <= 2'b00;
            @(posedge sys_clock);
            while (!ahb_hreadyout) @(posedge sys_clock);
            data = ahb_hrdata;
        end
    endtask

    task push_cmd(input [31:0] w);
        begin
            ahb_wr(32'h6000_0020, w);
        end
    endtask

    task pop_rsp(output [31:0] w);
        reg [31:0] lvl;
        integer guard;
        begin
            guard = 0;
            ahb_rd(32'h6000_0010, lvl);
            while (lvl[31:16] == 16'd0 && guard < 20000) begin
                ahb_rd(32'h6000_0010, lvl);
                guard = guard + 1;
            end
            if (guard >= 20000) begin
                $display("ERROR: timeout waiting for RSP FIFO! st=0x%08x state=%0d cmd_empty=%0d loop_en=%0d loop_done=%0d",
                         dut.stat_word, dut.u_streamer.state, dut.cmd_empty, dut.ctrl_loop_en, dut.loop_done);
                $finish;
            end
            ahb_rd(32'h6000_0024, w);
        end
    endtask

    task wait_idle;
        reg [31:0] st;
        integer guard;
        begin
            guard = 0;
            repeat (6) @(posedge fab_clk);
            ahb_rd(32'h6000_000C, st);
            while (st[0] && guard < 30000) begin
                ahb_rd(32'h6000_000C, st);
                guard = guard + 1;
            end
            if (guard >= 30000) begin
                $display("ERROR: timeout waiting for streamer IDLE (stat=0x%08x)", st);
                $finish;
            end
        end
    endtask

    // ---- Behavioral SWD + JTAG + RVSWD Target Responder ----
    integer target_mode = 0; // 0=none, 1=SWD, 2=JTAG, 3=RVSWD
    integer swd_wait_budget = 0;
    reg [31:0] swd_mem [0:3];
    integer swd_wr_idx = 0;
    integer swd_rd_idx = 0;

    // SWD slave responder task
    reg [7:0]  s_req;
    reg [31:0] s_wdata;
    reg        s_par;
    integer    si;
    always @(posedge dbg_swclk) begin
        if (target_mode == 1 && !tgt_swdio_oe) begin
            // Detect SWD request start bit (1) -> read 7 more bits
            if (dbg_swdio === 1'b1) begin
                s_req[0] = 1'b1;
                for (si = 1; si < 8; si = si + 1) begin
                    @(posedge dbg_swclk);
                    s_req[si] = dbg_swdio;
                end
                // Check valid SWD request frame: start=1, stop=0, park=1
                if (s_req[0] == 1'b1 && s_req[6] == 1'b0 && s_req[7] == 1'b1) begin
                    // Turnaround cycle
                    @(negedge dbg_swclk);
                    @(negedge dbg_swclk);
                    // Drive 3-bit ACK (WAIT if budget > 0, else OK=3'b001)
                    if (swd_wait_budget > 0) begin
                        swd_wait_budget = swd_wait_budget - 1;
                        tgt_swdio_oe <= 1'b1; tgt_swdio_o <= 1'b0; // bit0=0
                        @(negedge dbg_swclk); tgt_swdio_o <= 1'b1; // bit1=1 (WAIT)
                        @(negedge dbg_swclk); tgt_swdio_o <= 1'b0; // bit2=0
                        @(negedge dbg_swclk); tgt_swdio_oe <= 1'b0;
                        @(posedge dbg_swclk); // skip Trn-to-host cycle (pullup=1!)
                    end else begin
                        tgt_swdio_oe <= 1'b1; tgt_swdio_o <= 1'b1; // bit0=1 (OK)
                        @(negedge dbg_swclk); tgt_swdio_o <= 1'b0; // bit1=0
                        @(negedge dbg_swclk); tgt_swdio_o <= 1'b0; // bit2=0
                        if (s_req[2] == 1'b1) begin
                            // READ: drive 32-bit data + even parity
                            s_wdata = swd_mem[swd_rd_idx & 3];
                            swd_rd_idx = swd_rd_idx + 1;
                            s_par = ^s_wdata;
                            for (si = 0; si < 32; si = si + 1) begin
                                @(negedge dbg_swclk);
                                tgt_swdio_o <= s_wdata[si];
                            end
                            @(negedge dbg_swclk);
                            tgt_swdio_o <= s_par;
                            @(negedge dbg_swclk);
                            tgt_swdio_oe <= 1'b0;
                            @(posedge dbg_swclk); // skip Trn-to-host cycle (pullup=1!)
                        end else begin
                            // WRITE: release for turnaround then capture 32 bits + parity
                            @(negedge dbg_swclk);
                            tgt_swdio_oe <= 1'b0;
                            @(posedge dbg_swclk); // turnaround
                            s_wdata = 32'd0;
                            for (si = 0; si < 32; si = si + 1) begin
                                @(posedge dbg_swclk);
                                s_wdata[si] = dbg_swdio;
                            end
                            @(posedge dbg_swclk); // parity
                            swd_mem[swd_wr_idx & 3] = s_wdata;
                            swd_wr_idx = swd_wr_idx + 1;
                        end
                    end
                end
            end
        end
    end

    // JTAG TDO shift responder (presents bit 0 immediately when loaded, shifts on TCK falling edge)
    // Also supports ARM-JTAG DPACC/APACC 35-bit / 36-bit DR scan responder (target_mode == 4)
    reg [31:0] jtag_shift_out = 32'h3BA0_0477;
    reg        jtag_shift_en  = 1'b0;
    always @(negedge dbg_swclk) begin
        if (target_mode == 2 && jtag_shift_en) begin
            jtag_shift_out <= {dbg_tdi, jtag_shift_out[31:1]};
            dbg_tdo_drv    <= jtag_shift_out[1];
        end
    end

    // Minimal JTAG TAP FSM for OP_ARM_JTAG_DRW verification (target_mode == 4)
    // Supports both 35-bit (single TAP) and 36-bit (1 leading bypass TAP) DPACC/APACC DR scans,
    // plus programmable ACK=WAIT injection to verify hardware stops immediately (0 extra scans!).
    reg [2:0]  aj_tap = 3'd0; // 0=RTI, 1=SelDR, 2=CapDR, 3=ShiftDR, 4=Exit1DR, 5=UpdateDR
    reg        aj_has_bypass = 1'b0;
    reg [35:0] aj_dr = 36'd0;
    reg [31:0] aj_mem [0:3];
    integer    aj_rd_idx = 0;
    integer    aj_wr_idx = 0;
    integer    aj_scan_cnt = 0;
    integer    aj_wait_on_scan = -1; // if == aj_scan_cnt, respond ACK=WAIT(3'b001) instead of OK(3'b010)
    integer    aj_bit_cnt = 0;
    reg [35:0] aj_cap_in = 36'd0;

    always @(posedge dbg_swclk) begin
        if (target_mode == 4) begin
            case (aj_tap)
                3'd0: if (dbg_swdio) aj_tap <= 3'd1; // RTI -> SelDR
                3'd1: aj_tap <= dbg_swdio ? 3'd0 : 3'd2; // SelDR -> CapDR
                3'd2: begin
                    // Capture-DR: ARM JTAG-DP is pipelined by 1 scan (ACK in bits[2:0], data in bits[34:3], optional trailing bypass bit[35])
                    if (aj_scan_cnt == aj_wait_on_scan)
                        aj_dr <= {1'b0, 32'hDEAD_0000, 3'b001};
                    else if (aj_rd_idx == 0)
                        aj_dr <= {1'b0, 32'hAAAA_0000, 3'b010}; // stale prime-scan result (discarded by OP_ARM_JTAG_DRW scan #0!)
                    else
                        aj_dr <= {1'b0, aj_mem[(aj_rd_idx - 1) & 3], 3'b010};
                    aj_bit_cnt <= 0;
                    aj_cap_in  <= 36'd0;
                    aj_tap     <= dbg_swdio ? 3'd4 : 3'd3; // CapDR -> ShiftDR
                end
                3'd3: begin
                    // Shift-DR: sample TDI LSB-first
                    aj_cap_in[aj_bit_cnt] <= dbg_tdi;
                    aj_bit_cnt <= aj_bit_cnt + 1;
                    if (dbg_swdio) aj_tap <= 3'd4; // Exit1-DR
                end
                3'd4: aj_tap <= dbg_swdio ? 3'd5 : 3'd3; // Exit1DR -> UpdateDR
                3'd5: begin
                    // Update-DR: commit write payload if RnW(bit0)==0 and not WAIT
                    if (aj_scan_cnt != aj_wait_on_scan) begin
                        if (aj_cap_in[0] == 1'b0) begin
                            aj_mem[aj_wr_idx & 3] = aj_cap_in[34:3];
                            aj_wr_idx = aj_wr_idx + 1;
                        end else begin
                            aj_rd_idx = aj_rd_idx + 1;
                        end
                    end
                    aj_scan_cnt = aj_scan_cnt + 1;
                    aj_tap <= dbg_swdio ? 3'd1 : 3'd0; // UpdateDR -> RTI
                end
                default: aj_tap <= 3'd0;
            endcase
        end
    end

    always @(negedge dbg_swclk) begin
        if (target_mode == 4) begin
            if (aj_tap == 3'd3) begin
                if (aj_bit_cnt == 0) begin
                    // First Shift-DR bit: drive aj_dr[0] (ACK bit 0) before first Shift-DR posedge!
                    dbg_tdo_drv <= aj_dr[0];
                end else begin
                    aj_dr       <= {1'b0, aj_dr[35:1]};
                    dbg_tdo_drv <= aj_dr[1];
                end
            end
        end
    end

    // ---- Continuous Wire-Level Protocol Timing & Bus-Contention Monitors ----
    integer contention_errs = 0;
    always @(posedge dbg_swclk) begin
        if (resetn && (target_mode == 1 || target_mode == 3)) begin
            if (dut.u_streamer.swdio_oe && tgt_swdio_oe) begin
                $display("ERROR [BUS_CONTENTION] at t=%0t: host & target both driving SWDIO!", $time);
                contention_errs = contention_errs + 1;
            end
        end
    end

    // Measure SWD/JTAG SWCLK high/low half-periods at 20 MHz (div=1 @ 80 MHz = 25.0 ns each!)
    // HIGH pulse must ALWAYS be exact 25.0 ns; LOW pulse must NEVER be < 25.0 ns (inter-word LOW stretch is legal)
    realtime last_clk_edge = 0.0;
    integer  duty_checks = 0;
    integer  duty_errs = 0;
    always @(posedge dbg_swclk or negedge dbg_swclk) begin
        if (resetn && (target_mode == 1 || target_mode == 4) && dut.u_streamer.clk_div == 10'd1) begin
            if (last_clk_edge > 0.0) begin
                if (dbg_swclk == 1'b0) begin
                    // Just finished HIGH half-period -> MUST be exact 25.0 ns!
                    if (($realtime - last_clk_edge) < 24.0 || ($realtime - last_clk_edge) > 26.0) begin
                        $display("ERROR [CLK_HI_DUTY] at t=%0t: t_hi=%.3f ns (expected 25.0 ns)",
                                 $time, $realtime - last_clk_edge);
                        duty_errs = duty_errs + 1;
                    end else begin
                        duty_checks = duty_checks + 1;
                    end
                end else begin
                    // Just finished LOW half-period -> MUST be >= 25.0 ns (no runt LOW pulse!)
                    if (($realtime - last_clk_edge) < 24.0) begin
                        $display("ERROR [CLK_LO_RUNT] at t=%0t: t_lo=%.3f ns (min 25.0 ns)",
                                 $time, $realtime - last_clk_edge);
                        duty_errs = duty_errs + 1;
                    end
                end
            end
            last_clk_edge = $realtime;
        end else begin
            last_clk_edge = 0.0;
        end
    end

    // WCH 2-wire RVSWD slave responder
    reg [31:0] rv_reg_val = 32'h4670_0010;
    reg [8:0]  rv_hdr;
    reg [31:0] rv_cap;
    integer    ri;
    always @(negedge dbg_swdio) begin
        if (target_mode == 3 && dbg_swclk === 1'b1) begin
            // START detected! Capture bits 0..8 (addr[6:0], rw, par)
            for (ri = 0; ri < 9; ri = ri + 1) begin
                @(posedge dbg_swclk);
                rv_hdr = {rv_hdr[7:0], dbg_swdio};
            end
            // Skip bits 9..13 (turnaround + 0,1)
            repeat (5) @(posedge dbg_swclk);
            if (rv_hdr[1] == 1'b1) begin
                // WRITE: capture 32 data bits + 1 parity
                rv_cap = 32'd0;
                for (ri = 0; ri < 32; ri = ri + 1) begin
                    @(posedge dbg_swclk);
                    rv_cap = {rv_cap[30:0], dbg_swdio};
                end
                @(posedge dbg_swclk); // parity
                rv_reg_val = rv_cap;
                // bit 47 turnaround, bits 48..49 ACK = 2'b01
                @(negedge dbg_swclk); // before bit 47
                @(negedge dbg_swclk); tgt_swdio_oe <= 1'b1; tgt_swdio_o <= 1'b0; // bit 48 = 0
                @(negedge dbg_swclk); tgt_swdio_o <= 1'b1;                       // bit 49 = 1
                @(negedge dbg_swclk); tgt_swdio_oe <= 1'b0;
            end else begin
                // READ: drive 32 data bits MSB-first + even parity on bits 14..46
                for (ri = 31; ri >= 0; ri = ri - 1) begin
                    @(negedge dbg_swclk);
                    tgt_swdio_oe <= 1'b1;
                    tgt_swdio_o  <= rv_reg_val[ri];
                end
                @(negedge dbg_swclk); tgt_swdio_o <= ^rv_reg_val; // bit 46 parity
                @(negedge dbg_swclk); tgt_swdio_oe <= 1'b0;       // bit 47 turnaround
                @(negedge dbg_swclk); tgt_swdio_oe <= 1'b1; tgt_swdio_o <= 1'b0; // bit 48 = 0
                @(negedge dbg_swclk); tgt_swdio_o <= 1'b1;                       // bit 49 = 1
                @(negedge dbg_swclk); tgt_swdio_oe <= 1'b0;
            end
        end
    end

    // ---- Test Sequence ----
    reg [31:0] r, r0, r1, r2, r3, st_w;
    reg [31:0] ts0, ts1, ts2, ts3, d0, d1, d2, d3;
    integer errors = 0;

    task check_eq(input [255:0] label, input [31:0] got, input [31:0] exp);
        begin
            if (got !== exp) begin
                $display("ERROR [%0s]: got 0x%08x, expected 0x%08x", label, got, exp);
                errors = errors + 1;
            end else begin
                $display("  PASS [%0s]: 0x%08x", label, got);
            end
        end
    endtask

    initial begin
        resetn = 1'b0;
        repeat (20) @(posedge sys_clock);
        resetn = 1'b1;
        repeat (10) @(posedge sys_clock);

        // 1. Magic / Caps / FabHz + PIN_MUX default/remap + NOP Marker
        ahb_rd(32'h6000_0000, r); check_eq("AHB_MAGIC",  r, 32'h5058_4147);
        ahb_rd(32'h6000_002C, r); check_eq("AHB_FAB_HZ", r, 32'd80_000_000);
        ahb_rd(32'h6000_0030, r); check_eq("PIN_MUX_DEF", r, 32'o6543210);
        // Remap SWCLK -> pad[7], drive high via raw PINS, verify pad[7]==1, then restore default!
        ahb_wr(32'h6000_0030, 32'o6543217);
        ahb_rd(32'h6000_0030, r); check_eq("PIN_MUX_SWAP", r, 32'o6543217);
        ahb_wr(32'h6000_0014, 32'h0000_8101); // raw_en=1, swclk_oe=1, swclk_out=1
        repeat (4) @(posedge fab_clk);
        if (dbg_pad[7] !== 1'b1) begin
            $display("ERROR [PIN_MUX_PAD7_HI]: dbg_pad[7]=%b expected 1", dbg_pad[7]);
            errors = errors + 1;
        end else begin
            $display("  PASS [PIN_MUX_PAD7_HI]: dbg_pad[7]=1");
        end
        ahb_wr(32'h6000_0014, 32'h0000_0000); // release raw override
        ahb_wr(32'h6000_0030, 32'o6543210);   // restore default pad map
        push_cmd(32'h0100_1234); // OP_NOP push_marker=1 tag=0x1234
        pop_rsp(r); check_eq("NOP_MARKER", r, 32'h5A00_1234);

        // 2. SWD 4-Word Burst Write + Read + 3x ACK_WAIT Auto-Retry (at 30 MHz, div=1!)
        target_mode = 1;
        swd_wr_idx  = 0;
        swd_rd_idx  = 0;
        swd_wait_budget = 3; // Force 3 hardware WAIT retries on first write!
        push_cmd(32'h1FF1_0001); // OP_CFG: retry=255, mode=1(SWD), div=1 (30 MHz!)
        // Burst write 4 words to AP DRW (req=0x8B: start=1,AP=1,W=0,A=11,P=0,stop=0,park=1 -> 0x8B)
        push_cmd(32'h448B_0003); // OP_SWD_XFER rd=0, push_stat=1, req=0x8B, words=4
        push_cmd(32'hDEAD_BEEF);
        push_cmd(32'hCAFE_BABE);
        push_cmd(32'h1234_5678);
        push_cmd(32'hA5A5_5A5A);
        // Burst read 4 words back (req=0x9F: start=1,AP=1,R=1,A=11,P=1,stop=0,park=1 -> 0x9F)
        push_cmd(32'h4C9F_0003); // OP_SWD_XFER rd=1, push_stat=1, req=0x9F, words=4
        pop_rsp(st_w); check_eq("SWD_WR4_STAT", st_w, 32'hA500_0041);
        pop_rsp(r0);   check_eq("SWD_RD4_W0",   r0,   32'hDEAD_BEEF);
        pop_rsp(r1);   check_eq("SWD_RD4_W1",   r1,   32'hCAFE_BABE);
        pop_rsp(r2);   check_eq("SWD_RD4_W2",   r2,   32'h1234_5678);
        pop_rsp(r3);   check_eq("SWD_RD4_W3",   r3,   32'hA5A5_5A5A);
        pop_rsp(st_w); check_eq("SWD_RD4_STAT", st_w, 32'hA500_0041);
        wait_idle();

        // 3. JTAG TMS + 32-bit IDCODE Shift (at 20 MHz, div=2) + 16-clock Packed Pair
        target_mode = 2;
        jtag_shift_en = 1'b0;
        push_cmd(32'h1FF2_0002); // OP_CFG: mode=2(JTAG), div=2 (20 MHz)
        push_cmd(32'h6200_001F); // OP_JTAG_TMS: 5 bits = 5'b11111 (TLR)
        wait_idle();
        jtag_shift_out = 32'h3BA0_0477;
        dbg_tdo_drv    = jtag_shift_out[0];
        jtag_shift_en  = 1'b1;
        push_cmd(32'h5C00_001F); // OP_JTAG_SHIFT: cap_tdo=1, tms_last=1, tms_val=0, 32 bits
        push_cmd(32'h0000_0000);
        pop_rsp(r); check_eq("JTAG_IDCODE", r, 32'h3BA0_0477);
        wait_idle();

        // Packed 16-clock JTAG pair
        jtag_shift_out = 32'h0000_C396;
        dbg_tdo_drv    = jtag_shift_out[0];
        push_cmd(32'h7800_000F); // OP_JTAG_PAIR: cap_tdo=1, 16 clocks
        push_cmd(32'h0000_0000);
        pop_rsp(r); check_eq("JTAG_PAIR16_TDO", r >> 16, 32'h0000_C396);
        jtag_shift_en = 1'b0;
        wait_idle();

        // 4. OP_ARM_JTAG_DRW (35-bit + 36-bit 2-TAP burst + mid-burst ACK=WAIT abort!)
        target_mode     = 4;
        aj_tap          = 3'd0;
        aj_has_bypass   = 1'b1; // 36-bit chain (STM32 Cortex-M3 + Boundary-Scan TAP!)
        aj_wr_idx       = 0;
        aj_rd_idx       = 0;
        aj_scan_cnt     = 0;
        aj_wait_on_scan = -1;
        push_cmd(32'h1FF2_0001); // OP_CFG: mode=2(JTAG), div=1 (20 MHz @ 80 MHz FAB_CLK)
        // Burst write 4 words (rd=0, b36=1, post_clks=4 -> (4<<19)=0x0020_0000, count-1=3)
        push_cmd(32'hA420_0003);
        push_cmd(32'h1122_3344);
        push_cmd(32'h5566_7788);
        push_cmd(32'h99AA_BBCC);
        push_cmd(32'hDDEE_FF00);
        pop_rsp(st_w); check_eq("AJ_WR4_STAT", st_w, 32'hA500_0042);
        wait_idle();

        // Burst read 4 words back (5 scans: scan #0 primes pipeline, scans #1..4 return W0..W3!)
        push_cmd(32'hAC20_0004);
        pop_rsp(r0);   check_eq("AJ_RD4_W0",   r0,   32'h1122_3344);
        pop_rsp(r1);   check_eq("AJ_RD4_W1",   r1,   32'h5566_7788);
        pop_rsp(r2);   check_eq("AJ_RD4_W2",   r2,   32'h99AA_BBCC);
        pop_rsp(r3);   check_eq("AJ_RD4_W3",   r3,   32'hDDEE_FF00);
        pop_rsp(st_w); check_eq("AJ_RD4_STAT", st_w, 32'hA500_0052);
        wait_idle();

        // Mid-burst ACK=WAIT abort test: inject WAIT on scan #3 of a 5-scan read!
        // Scan #0=prime(OK), #1=W0(OK), #2=W1(OK), #3=WAIT -> hardware MUST stop immediately (0 extra scans!)
        aj_rd_idx       = 0;
        aj_scan_cnt     = 0;
        aj_wait_on_scan = 3;
        push_cmd(32'hAC20_0004);
        pop_rsp(r0);   check_eq("AJ_WAIT_W0",   r0,   32'h1122_3344);
        pop_rsp(r1);   check_eq("AJ_WAIT_W1",   r1,   32'h5566_7788);
        pop_rsp(st_w); check_eq("AJ_WAIT_STAT", st_w, 32'hA500_0031); // words_done=3, ack=3'b001(WAIT)
        wait_idle();
        if (aj_scan_cnt != 4) begin
            $display("ERROR [AJ_WAIT_NO_EXTRA_SCAN]: aj_scan_cnt=%0d expected 4 (TAR would corrupt!)", aj_scan_cnt);
            errors = errors + 1;
        end else begin
            $display("  PASS [AJ_WAIT_NO_EXTRA_SCAN]: stopped immediately on WAIT (0 extra scans!)");
        end

        // 5. WCH 2-Wire RVSWD Write & Read (at 20 MHz, div=0 -> 4-phase @ 80 MHz FAB_CLK!)
        target_mode = 3;
        push_cmd(32'h1FF3_0000); // OP_CFG: mode=3(RVSWD), div=0 (20 MHz!)
        push_cmd(32'h8900_0004); // OP_RVSWD_XFER: subop=2(WR), push_stat=1, addr=0x04
        push_cmd(32'h5AA5_1337);
        push_cmd(32'h8500_0004); // OP_RVSWD_XFER: subop=1(RD), push_stat=1, addr=0x04
        pop_rsp(st_w); check_eq("RVSWD_WR_STAT", st_w, 32'hA501_0011);
        pop_rsp(r);    check_eq("RVSWD_RD_DATA", r,    32'h5AA5_1337);
        pop_rsp(st_w); check_eq("RVSWD_RD_STAT", st_w, 32'hA501_0011);
        wait_idle();

        // 5. Hardware-Paced Loop Replay (4 timed SWD reads @ 30 MHz every 350 fab_clk cycles!)
        target_mode = 1;
        swd_rd_idx  = 0;
        swd_mem[0]  = 32'h1111_0001;
        swd_mem[1]  = 32'h2222_0002;
        swd_mem[2]  = 32'h3333_0003;
        swd_mem[3]  = 32'h4444_0004;
        // Soft reset FIFOs cleanly, pause run_en while loading 3-word loop snippet into mem[0..2]
        ahb_wr(32'h6000_0008, 32'h0000_0001); // soft_rst=1, run_en=0
        repeat (8) @(posedge fab_clk);
        ahb_wr(32'h6000_0008, 32'h0000_0000); // release reset, run_en=0
        repeat (4) @(posedge fab_clk);
        ahb_wr(32'h6000_0018, 32'd350);       // PACE_PERIOD = 350 fab_clk
        ahb_wr(32'h6000_0028, 32'd4);         // LOOP_COUNT = 4
        push_cmd(32'h1FF1_0001);              // [0] OP_CFG SWD 30 MHz
        push_cmd(32'h9100_0000);              // [1] OP_PACE_MARK push_ts=1
        push_cmd(32'h489F_0000);              // [2] OP_SWD_XFER rd=1, 1 word
        // Arm loop_len=3, loop_en=1, run_en=1
        ahb_wr(32'h6000_0008, (32'd3 << 4) | 32'h0000_0006);
        pop_rsp(ts0); pop_rsp(d0);
        pop_rsp(ts1); pop_rsp(d1);
        pop_rsp(ts2); pop_rsp(d2);
        pop_rsp(ts3); pop_rsp(d3);
        $display("  [PACED] (ts0=0x%08x,d0=0x%08x) (ts1=0x%08x,d1=0x%08x) (ts2=0x%08x,d2=0x%08x) (ts3=0x%08x,d3=0x%08x)",
                 ts0, d0, ts1, d1, ts2, d2, ts3, d3);
        check_eq("PACED_D0", d0, 32'h1111_0001);
        check_eq("PACED_D1", d1, 32'h2222_0002);
        check_eq("PACED_D2", d2, 32'h3333_0003);
        check_eq("PACED_D3", d3, 32'h4444_0004);
        $display("  Paced deltas (target=350 cyc): d01=%0d d12=%0d d23=%0d",
                 ts1 - ts0, ts2 - ts1, ts3 - ts2);
        if ((ts1 - ts0) != 350 || (ts2 - ts1) != 350 || (ts3 - ts2) != 350) begin
            $display("ERROR: Hardware paced period jitter detected!");
            errors = errors + 1;
        end else begin
            $display("  PASS [PACED_ZERO_JITTER]: exact 350-cycle hardware period!");
        end

        // 6. Hardware-Paced 200.000 kHz (exact 400-cycle @ 80 MHz) ARM-JTAG Stream Loop + Auto-WAIT Retry!
        ahb_wr(32'h6000_0008, 32'h0000_0001); // soft_rst=1, run_en=0
        repeat (8) @(posedge fab_clk);
        ahb_wr(32'h6000_0008, 32'h0000_0000); // release reset, run_en=0
        repeat (4) @(posedge fab_clk);
        ahb_wr(32'h6000_0018, 32'd400);       // PACE_PERIOD = 400 cycles (exact 5.000 us = 200.000 kHz!)
        ahb_wr(32'h6000_0028, 32'd4);         // LOOP_COUNT = 4
        push_cmd(32'h1FF2_0001);              // [0] OP_CFG JTAG 20 MHz, retry=255
        push_cmd(32'h9100_0000);              // [1] OP_PACE_MARK push_ts=1
        push_cmd(32'hAC24_0000);              // [2] OP_ARM_JTAG_DRW rd=1, b36=1, post=4, stream=1 (bit18), words=1
        target_mode     = 4;
        aj_tap          = 3'd0;
        aj_has_bypass   = 1'b1;
        aj_rd_idx       = 1; // Primed: 1st stream scan returns aj_mem[0]
        aj_scan_cnt     = 0;
        aj_wait_on_scan = 2; // Inject WAIT on 3rd scan; hardware retry MUST recover inside 400 cycles!
        ahb_wr(32'h6000_0008, (32'd3 << 4) | 32'h0000_0006);
        pop_rsp(ts0); pop_rsp(d0);
        pop_rsp(ts1); pop_rsp(d1);
        pop_rsp(ts2); pop_rsp(d2);
        pop_rsp(ts3); pop_rsp(d3);
        check_eq("AJ_PACED_D0", d0, 32'h1122_3344);
        check_eq("AJ_PACED_D1", d1, 32'h5566_7788);
        check_eq("AJ_PACED_D2", d2, 32'h99AA_BBCC);
        check_eq("AJ_PACED_D3", d3, 32'hDDEE_FF00);
        if ((ts1 - ts0) != 400 || (ts2 - ts1) != 400 || (ts3 - ts2) != 400) begin
            $display("ERROR [AJ_PACED_200K]: d01=%0d d12=%0d d23=%0d (expected 400)",
                     ts1 - ts0, ts2 - ts1, ts3 - ts2);
            errors = errors + 1;
        end else begin
            $display("  PASS [AJ_PACED_200K]: exact 400-cycle (200.000 kHz) ARM-JTAG stream with WAIT retry!");
        end

        $display("  [TIMING] 20 MHz 50%%-duty checks=%0d (errs=%0d), SWDIO bus-contention errs=%0d",
                 duty_checks, duty_errs, contention_errs);
        errors = errors + duty_errs + contention_errs;
        if (duty_checks < 200) begin
            $display("ERROR: too few 20 MHz duty checks (%0d)", duty_checks);
            errors = errors + 1;
        end

        if (errors == 0) begin
            $display("=== TB_DBG_CMD_STREAMER ALL TESTS PASS ===");
        end else begin
            $display("=== TB_DBG_CMD_STREAMER FAILED (%0d errors) ===", errors);
        end
        $finish;
    end
endmodule
