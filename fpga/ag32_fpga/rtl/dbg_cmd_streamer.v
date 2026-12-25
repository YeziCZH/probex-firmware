// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, ProbeX Contributors
//
// dbg_cmd_streamer.v - Bus-Agnostic Asynchronous Multi-Protocol Debug Streamer
//
// Executes Glasgow-style 32-bit micro-instruction streams from CMD FIFO into
// RSP FIFO at 120 MHz fab_clk with zero CPU polling bubbles:
//   - ARM CoreSight SWD (58 kHz .. 30 MHz, 1..4096 word burst, hardware WAIT retry)
//   - Raw / ARM / RISC-V JTAG (up to 30 MHz: SHIFT, TMS_SEQ, packed 2b/clk PAIR)
//   - WCH 2-Wire RVSWD (52-bit short frame, glitch-free 4-phase timing, real ACK)
//   - Hardware-Paced Timestamped Sampling (OP_PACE_MARK + FIFO hardware replay)
//
// Designed for extreme LUT efficiency (~550-700 LUTs) on AGRV2KL100 (2K LUTs):
//   - ONE shared 10-bit half-cycle clock generator (with 30 MHz eye-centered RX)
//   - ONE shared 32-bit shifter & bit counter
//   - Single-clock synchronous domain (bus wrapper handles AHB/host-bus FIFOs)
`timescale 1ns/1ps

module dbg_cmd_streamer #(
    parameter integer ENABLE_PACED = 0
) (
    input  wire        clk,          // 60/120 MHz fab_clk
    input  wire        resetn,

    // Control / status (clk domain)
    input  wire        run_en,
    input  wire        clr_err,
    input  wire [15:0] pace_period,
    output wire [23:0] cycle_cnt,

    output wire        busy,
    output reg         err_latched,
    output reg  [2:0]  last_ack,
    output reg         par_err,
    output reg  [7:0]  err_op,

    // CMD stream input (FWFT FIFO read interface)
    input  wire        cmd_empty,
    input  wire [31:0] cmd_data,
    output reg         cmd_pop,

    // RSP stream output (FIFO write interface - direct mux, zero extra 32b regs!)
    input  wire        rsp_full,
    output wire        rsp_push,
    output reg  [31:0] rsp_data,

    // Physical debug pin interface (active mode controlled by OP_CFG)
    output reg  [1:0]  pin_mode,     // 0=HiZ, 1=SWD, 2=JTAG, 3=RVSWD
    output reg         nrst_lo,
    output reg         swclk_o,      // SWCLK / TCK
    output reg         swdio_o,      // SWDIO / TMS
    output reg         swdio_oe,
    input  wire        swdio_i,
    output reg         tdi_o,
    input  wire        tdo_i
);
    // Opcodes (cmd_data[31:28])
    localparam [3:0]
        OP_NOP        = 4'h0,
        OP_CFG        = 4'h1,
        OP_SWD_RESET  = 4'h2,
        OP_SWD_RAW    = 4'h3,
        OP_SWD_XFER   = 4'h4,
        OP_JTAG_SHIFT = 4'h5,
        OP_JTAG_TMS   = 4'h6,
        OP_JTAG_PAIR  = 4'h7,
        OP_RVSWD_XFER   = 4'h8,
        OP_PACE_MARK    = 4'h9,
        OP_ARM_JTAG_DRW = 4'hA;

    localparam [2:0]
        SWD_ACK_OK   = 3'b001,
        SWD_ACK_WAIT = 3'b010;

    // Flat FSM state encoding:
    //   state[5] == 0 : non-clocking / control / FIFO states
    //   state[5] == 1 : active wire-clocking states (drives shared clkgen!)
    localparam [5:0]
        ST_IDLE          = 6'd0,
        ST_FETCH_WAIT    = 6'd1,
        ST_DECODE        = 6'd2,
        ST_PUSH_RSP      = 6'd3,
        ST_LOAD_PAY      = 6'd4,
        ST_PACE_WAIT     = 6'd5,
        ST_SWD_NEXT_WORD = 6'd6,
        ST_SWD_FIN_STAT  = 6'd7,
        ST_JTAG_PAIR_LD  = 6'd8,
        ST_JTAG_PAIR_PSH = 6'd9,
        ST_RV_FIN_STAT   = 6'd10,
        ST_DRAIN_WR      = 6'd11,
        ST_AJ_NEXT       = 6'd12,

        // Clocking states (bit 5 = 1)
        ST_SWD_LR_HI1    = 6'd32,
        ST_SWD_LR_SEQ    = 6'd33,
        ST_SWD_LR_HI2    = 6'd34,
        ST_SWD_IDLE_RUN  = 6'd35,
        ST_SWD_REQ       = 6'd36,
        ST_SWD_TRN_RD    = 6'd37,
        ST_SWD_ACK       = 6'd38,
        ST_SWD_RD_DATA   = 6'd39,
        ST_SWD_RD_PAR    = 6'd40,
        ST_SWD_TRN_WR    = 6'd41,
        ST_SWD_WR_DATA   = 6'd42,
        ST_SWD_WR_PAR    = 6'd43,
        ST_SWD_WAIT_IDLE = 6'd44,
        ST_SWD_RAW_OUT   = 6'd45,
        ST_SWD_RAW_IN    = 6'd46,
        ST_JTAG_SHIFT_S  = 6'd47,
        ST_JTAG_TMS_S    = 6'd48,
        ST_JTAG_PAIR_S   = 6'd49,
        ST_RV_START      = 6'd50,
        ST_RV_SHIFT      = 6'd51,
        ST_RV_RESET      = 6'd52,
        ST_RV_STOP       = 6'd53,
        ST_AJ_PRE        = 6'd54,
        ST_AJ_ACK        = 6'd55,
        ST_AJ_DATA       = 6'd56,
        ST_AJ_POST       = 6'd57;

    reg [5:0]  state;
    reg [5:0]  next_after_rsp;
    reg [5:0]  next_after_pay;
    reg [2:0]  rsp_sel;

    // Configuration registers (set by OP_CFG)
    reg [9:0]  clk_div;
    reg        orun_en;
    reg [7:0]  cfg_retry;

    // Command & active transaction registers
    reg [3:0]  cur_op;
    reg [7:0]  req_orig;
    reg [7:0]  req_sh;
    reg [31:0] shift_r;
    reg [31:0] rx_shift_r;
    reg [11:0] words_rem;
    reg [11:0] words_done;
    reg [7:0]  retry_rem;
    reg [2:0]  ack_sh;
    reg        par_acc;
    reg        flag_rd;
    reg        flag_push_stat;
    reg        flag_ign_err;
    reg        flag_tms_last;
    reg        flag_tms_val;
    reg        flag_cap_tdo;
    reg        orun_err;
    reg        retry_pending;
    reg        swd_abort;
    reg [6:0]  bit_cnt;
    reg [4:0]  pair_in_word;
    reg [4:0]  tdo_bit_idx;
    reg [1:0]  rv_subop;
    reg [6:0]  rv_addr;
    reg [1:0]  rv_phase;
    reg [1:0]  rv_step;
    reg [1:0]  rv_ack;
    reg        rv_par_err;

    wire is_clk_state = state[5];
    wire is_rv_state  = (state >= ST_RV_START) && (state <= ST_RV_STOP);
    assign busy     = (state != ST_IDLE) || (!cmd_empty && run_en);
    assign rsp_push = (state == ST_PUSH_RSP) && !rsp_full;

    // Optional hardware timestamp & zero-jitter pace down-counter (pruned when ENABLE_PACED=0!)
    wire [15:0] pace_cnt_w;
    reg         pace_armed;
    reg         pace_push_ts;
    generate
        if (ENABLE_PACED != 0) begin : g_paced
            reg [23:0] cycle_cnt_r;
            reg [15:0] pace_cnt_r;
            wire [15:0] eff_pace_period = (pace_period <= 16'd2) ? 16'd0 : (pace_period - 16'd2);

            always @(posedge clk or negedge resetn) begin
                if (!resetn) begin
                    cycle_cnt_r <= 24'd0;
                    pace_cnt_r  <= 16'd0;
                end else begin
                    cycle_cnt_r <= cycle_cnt_r + 24'd1;
                    if (state == ST_DECODE && !cmd_pop && !cmd_empty && cmd_data[31:28] == OP_PACE_MARK) begin
                        if (!pace_armed && pace_period != 16'd0)
                            pace_cnt_r <= eff_pace_period;
                    end else if (state == ST_PACE_WAIT && pace_cnt_r == 16'd0) begin
                        pace_cnt_r <= eff_pace_period;
                    end else if (pace_cnt_r != 16'd0) begin
                        pace_cnt_r <= pace_cnt_r - 16'd1;
                    end
                end
            end
            assign cycle_cnt  = cycle_cnt_r;
            assign pace_cnt_w = pace_cnt_r;
        end else begin : g_no_paced
            assign cycle_cnt  = 24'd0;
            assign pace_cnt_w = 16'd0;
        end
    endgenerate

    // Direct combinational RSP FIFO data mux (eliminates 64 FFs + 2x 32-bit mux trees!)
    always @(*) begin
        case (rsp_sel)
            3'd0:    rsp_data = shift_r;
            3'd1:    rsp_data = rx_shift_r;
            3'd2:    rsp_data = {16'hA500, words_done, par_err, last_ack};
            3'd3:    rsp_data = {16'hA501, 12'd1, rv_par_err, 1'b0, rv_ack};
            default: rsp_data = (ENABLE_PACED != 0) ? {8'd0, cycle_cnt} : shift_r;
        endcase
    end

    // Registered RVSWD outputs (declared early for clkgen mux)
    reg rv_swclk_r, rv_swdio_oe_r, rv_swdio_out_r;

    //--------------------------------------------------------------------------
    // Shared Half-Cycle / Quarter-Cycle Wire Clock Generator
    //   - SWD & JTAG:
    //       clk_div == 0 : 3-cycle fast mode (2 LOW + 1 HIGH = 20 MHz @ 60 MHz
    //                      fab_clk; 16.7 ns setup, 16.7 ns HIGH RX flight time!)
    //       clk_div >= 1 : 50% duty 2*(clk_div+1) cycles (15 MHz @ clk_div=1).
    //   - RVSWD 2-wire: 4 quarter-phases; clk_div == 0 gives 15 MHz @ 60 MHz!
    //--------------------------------------------------------------------------
    wire       fast_zero = (clk_div == 10'd0);
    wire       fast_20m  = fast_zero && !is_rv_state;
    wire [9:0] eff_div   = fast_zero ? 10'd1 : clk_div;
    wire       fast_30m  = (!fast_zero) && (clk_div == 10'd1) && !is_rv_state;

    reg [9:0] div_cnt;
    reg       div_zero_r;
    reg       clk_hi;
    reg       sample_swdio_r;
    reg       sample_tdo_r;
    reg       wire_tick_r;   // SWD/JTAG: end of HIGH half; RVSWD: every quarter tick

    // Live RX sample wire: at fast_20m (16.7 ns HIGH pulse), sample directly at end of HIGH.
    wire rx_swdio = fast_20m ? swdio_i : sample_swdio_r;
    wire rx_tdo   = fast_20m ? tdo_i   : sample_tdo_r;

    always @(posedge clk or negedge resetn) begin
        if (!resetn) begin
            div_cnt        <= 10'd0;
            div_zero_r     <= 1'b0;
            clk_hi         <= 1'b0;
            swclk_o        <= 1'b0;
            sample_swdio_r <= 1'b0;
            sample_tdo_r   <= 1'b0;
            wire_tick_r    <= 1'b0;
        end else if (!is_clk_state) begin
            div_cnt        <= eff_div;
            div_zero_r     <= 1'b0;
            clk_hi         <= (pin_mode == 2'd3) ? 1'b1 : 1'b0;
            swclk_o        <= (pin_mode == 2'd3) ? 1'b1 : 1'b0;
            wire_tick_r    <= 1'b0;
        end else if (is_rv_state) begin
            // RVSWD drives swclk_o directly inside FSM quarter phases; generator emits quarter ticks
            if (fast_zero) begin
                div_cnt     <= 10'd0;
                div_zero_r  <= 1'b0;
                wire_tick_r <= 1'b1;
            end else if (!div_zero_r) begin
                div_cnt     <= div_cnt - 10'd1;
                div_zero_r  <= (div_cnt == 10'd1);
                wire_tick_r <= (div_cnt == 10'd1);
            end else begin
                div_cnt     <= eff_div;
                div_zero_r  <= 1'b0;
                wire_tick_r <= 1'b0;
            end
            // Track FSM rv_swclk_r directly on swclk_o
            swclk_o        <= rv_swclk_r;
            sample_swdio_r <= swdio_i;
        end else if (fast_20m) begin
            // 3-cycle fast mode (20 MHz @ 60 MHz fab_clk): 2 cycles LOW + 1 cycle HIGH
            if (!clk_hi) begin
                if (!div_zero_r) begin
                    // Cycle 0 (LOW): swdio_o/tdi_o latch next bit on this posedge
                    div_zero_r  <= 1'b1;
                    swclk_o     <= 1'b0;
                    wire_tick_r <= 1'b0;
                end else begin
                    // Cycle 1 (LOW, 16.7 ns setup done): raise SWCLK/TCK + arm wire_tick_r
                    div_zero_r  <= 1'b0;
                    clk_hi      <= 1'b1;
                    swclk_o     <= 1'b1;
                    wire_tick_r <= 1'b1;
                end
            end else begin
                // Cycle 2 (HIGH, 16.7 ns flight time done): FSM consumes rx_swdio/rx_tdo, drop SWCLK
                div_zero_r  <= 1'b0;
                clk_hi      <= 1'b0;
                swclk_o     <= 1'b0;
                wire_tick_r <= 1'b0;
            end
        end else begin
            // SWD & JTAG 50% duty half-cycle clock
            if (!div_zero_r) begin
                div_cnt     <= div_cnt - 10'd1;
                div_zero_r  <= (div_cnt == 10'd1);
                wire_tick_r <= clk_hi && (div_cnt == 10'd1);
                if (fast_30m && clk_hi && (div_cnt == 10'd1)) begin
                    sample_swdio_r <= swdio_i;
                    sample_tdo_r   <= tdo_i;
                end
            end else begin
                div_cnt     <= eff_div;
                div_zero_r  <= 1'b0;
                wire_tick_r <= 1'b0;
                clk_hi      <= ~clk_hi;
                swclk_o     <= ~clk_hi;
                if (!clk_hi && !fast_30m) begin
                    sample_swdio_r <= swdio_i;
                    sample_tdo_r   <= tdo_i;
                end
            end
        end
    end

    //--------------------------------------------------------------------------
    // Registered Glitch-Free Pin Drivers (SWDIO/TMS and TDI)
    //--------------------------------------------------------------------------
    reg next_oe, next_do, next_tdi;

    always @(*) begin
        next_oe  = 1'b0;
        next_do  = 1'b0;
        next_tdi = 1'b0;
        case (state)
            ST_SWD_LR_HI1, ST_SWD_LR_HI2: begin
                next_oe = 1'b1; next_do = 1'b1;
            end
            ST_SWD_LR_SEQ, ST_SWD_RAW_OUT: begin
                next_oe = 1'b1; next_do = shift_r[0];
            end
            ST_SWD_IDLE_RUN, ST_SWD_WAIT_IDLE: begin
                next_oe = 1'b1; next_do = 1'b0;
            end
            ST_SWD_REQ: begin
                next_oe = 1'b1; next_do = req_sh[0];
            end
            ST_SWD_WR_DATA: begin
                next_oe = 1'b1; next_do = orun_err ? 1'b0 : shift_r[0];
            end
            ST_SWD_WR_PAR: begin
                next_oe = 1'b1; next_do = orun_err ? 1'b0 : par_acc;
            end
            ST_JTAG_SHIFT_S: begin
                next_oe  = 1'b1;
                next_do  = (flag_tms_last && (bit_cnt == 7'd1)) ? 1'b1 : flag_tms_val;
                next_tdi = shift_r[0];
            end
            ST_JTAG_TMS_S: begin
                next_oe  = 1'b1;
                next_do  = shift_r[0];
                next_tdi = 1'b0;
            end
            ST_JTAG_PAIR_S: begin
                next_oe  = 1'b1;
                next_do  = shift_r[0]; // bit0 = TMS
                next_tdi = shift_r[1]; // bit1 = TDI
            end
            ST_AJ_PRE: begin
                next_oe  = 1'b1;
                next_do  = (bit_cnt == 7'd3); // TMS = 1, 0, 0 (Select-DR -> Capture-DR -> Shift-DR)
                next_tdi = 1'b0;
            end
            ST_AJ_POST: begin
                next_oe  = 1'b1;
                next_do  = (bit_cnt == req_orig[6:0]); // TMS = 1, 0, 0... (Update-DR -> RTI)
                next_tdi = 1'b0;
            end
            ST_AJ_ACK: begin
                next_oe  = 1'b1;
                next_do  = 1'b0;
                next_tdi = (bit_cnt == 7'd3) ? flag_rd : 1'b1; // 3'b111 (DRW_R) or 3'b110 (DRW_W)
            end
            ST_AJ_DATA: begin
                next_oe  = 1'b1;
                next_do  = (bit_cnt == 7'd1) ? 1'b1 : 1'b0;
                next_tdi = flag_rd ? 1'b0 : shift_r[0];
            end
            default: begin
                next_oe  = 1'b0;
                next_do  = 1'b0;
                next_tdi = 1'b0;
            end
        endcase
    end

    always @(posedge clk or negedge resetn) begin
        if (!resetn) begin
            swdio_oe <= 1'b0;
            swdio_o  <= 1'b0;
            tdi_o    <= 1'b0;
        end else if (is_rv_state) begin
            swdio_oe <= rv_swdio_oe_r;
            swdio_o  <= rv_swdio_out_r;
            tdi_o    <= 1'b0;
        end else if (!is_clk_state) begin
            swdio_oe <= (pin_mode == 2'd2) ? 1'b1 : 1'b0;
            swdio_o  <= 1'b0;
            tdi_o    <= 1'b0;
        end else if (!clk_hi) begin
            swdio_oe <= next_oe;
            swdio_o  <= next_do;
            tdi_o    <= next_tdi;
        end
    end

    // RVSWD parity helpers
    wire rv_hdr_par  = ^{rv_addr, (rv_subop == 2'd2)};
    wire rv_data_par = ^rx_shift_r; // original wdata parity stored in rx_shift_r during RV write

    //--------------------------------------------------------------------------
    // Main Unified Streamer FSM
    //--------------------------------------------------------------------------
    always @(posedge clk or negedge resetn) begin
        if (!resetn) begin
            state          <= ST_IDLE;
            next_after_rsp <= ST_IDLE;
            next_after_pay <= ST_IDLE;
            rsp_sel        <= 3'd0;
            cmd_pop        <= 1'b0;
            clk_div        <= 10'd14; // 4 MHz default @ 120 MHz
            pin_mode       <= 2'd0;   // Hi-Z default
            orun_en        <= 1'b0;
            nrst_lo        <= 1'b0;
            cfg_retry      <= 8'd255;
            err_latched    <= 1'b0;
            last_ack       <= 3'd0;
            par_err        <= 1'b0;
            err_op         <= 8'd0;
            cur_op         <= 4'd0;
            req_orig       <= 8'd0;
            req_sh         <= 8'd0;
            shift_r        <= 32'd0;
            rx_shift_r     <= 32'd0;
            words_rem      <= 12'd0;
            words_done     <= 12'd0;
            retry_rem      <= 8'd0;
            ack_sh         <= 3'd0;
            par_acc        <= 1'b0;
            flag_rd        <= 1'b0;
            flag_push_stat <= 1'b0;
            flag_ign_err   <= 1'b0;
            flag_tms_last  <= 1'b0;
            flag_tms_val   <= 1'b0;
            flag_cap_tdo   <= 1'b0;
            orun_err       <= 1'b0;
            retry_pending  <= 1'b0;
            swd_abort      <= 1'b0;
            bit_cnt        <= 7'd0;
            pair_in_word   <= 5'd0;
            tdo_bit_idx    <= 5'd0;
            rv_subop       <= 2'd0;
            rv_addr        <= 7'd0;
            rv_phase       <= 2'd0;
            rv_step        <= 2'd0;
            rv_ack         <= 2'd0;
            rv_par_err     <= 1'b0;
            rv_swclk_r     <= 1'b1;
            rv_swdio_oe_r  <= 1'b0;
            rv_swdio_out_r <= 1'b1;
            pace_armed     <= 1'b0;
            pace_push_ts   <= 1'b0;
        end else begin
            cmd_pop <= 1'b0;
            if (clr_err) begin
                err_latched <= 1'b0;
                par_err     <= 1'b0;
                err_op      <= 8'd0;
            end

            case (state)
                // ---- Idle / Command Fetch ----
                ST_IDLE: begin
                    if (run_en && !cmd_empty) begin
                        state <= ST_DECODE;
                    end
                end

                ST_FETCH_WAIT: begin
                    // 1-cycle settle while cmd_pop is executing on FWFT FIFO
                    if (!cmd_pop)
                        state <= ST_IDLE;
                end

                ST_DECODE: begin
                    if (cmd_pop) begin
                        // Wait 1 cycle for previous pop's FWFT data to latch
                    end else if (cmd_empty) begin
                        state <= ST_IDLE;
                    end else begin
                        cmd_pop <= 1'b1;
                        cur_op  <= cmd_data[31:28];

                        case (cmd_data[31:28])
                            OP_NOP: begin
                                if (cmd_data[24]) begin
                                    shift_r        <= {16'h5A00, cmd_data[15:0]};
                                    rsp_sel        <= 3'd0;
                                    next_after_rsp <= ST_IDLE;
                                    state          <= ST_PUSH_RSP;
                                end else begin
                                    state <= ST_FETCH_WAIT;
                                end
                            end

                            OP_CFG: begin
                                clk_div   <= cmd_data[9:0];
                                pin_mode  <= cmd_data[17:16];
                                orun_en   <= cmd_data[18];
                                nrst_lo   <= cmd_data[19];
                                cfg_retry <= cmd_data[27:20];
                                state     <= ST_FETCH_WAIT;
                            end

                            OP_SWD_RESET: begin
                                bit_cnt <= 7'd56;
                                shift_r <= 32'h0000_E79E;
                                state   <= ST_SWD_LR_HI1;
                            end

                            OP_SWD_RAW: begin
                                flag_rd <= cmd_data[24];
                                bit_cnt <= (cmd_data[5:0] == 6'd0) ? 7'd1 :
                                           (cmd_data[5:0] > 6'd32) ? 7'd32 : {1'b0, cmd_data[5:0]};
                                if (cmd_data[24]) begin
                                    shift_r <= 32'd0;
                                    state   <= ST_SWD_RAW_IN;
                                end else begin
                                    next_after_pay <= ST_SWD_RAW_OUT;
                                    state          <= ST_LOAD_PAY;
                                end
                            end

                            OP_SWD_XFER: begin
                                flag_rd        <= cmd_data[27];
                                flag_push_stat <= cmd_data[26];
                                flag_ign_err   <= cmd_data[25];
                                req_orig       <= cmd_data[23:16];
                                req_sh         <= cmd_data[23:16];
                                words_rem      <= cmd_data[11:0] + 12'd1;
                                words_done     <= 12'd0;
                                retry_rem      <= cfg_retry;
                                ack_sh         <= 3'd0;
                                last_ack       <= 3'd0;
                                par_acc        <= 1'b0;
                                par_err        <= 1'b0;
                                orun_err       <= 1'b0;
                                retry_pending  <= 1'b0;
                                swd_abort      <= 1'b0;
                                if (cmd_data[27]) begin
                                    bit_cnt <= 7'd8;
                                    state   <= ST_SWD_REQ;
                                end else begin
                                    next_after_pay <= ST_SWD_REQ;
                                    state          <= ST_LOAD_PAY;
                                end
                            end

                            OP_JTAG_SHIFT: begin
                                flag_cap_tdo   <= cmd_data[27];
                                flag_tms_last  <= cmd_data[26];
                                flag_tms_val   <= cmd_data[25];
                                bit_cnt        <= {2'b00, cmd_data[4:0]} + 7'd1;
                                rx_shift_r     <= 32'd0;
                                next_after_pay <= ST_JTAG_SHIFT_S;
                                state          <= ST_LOAD_PAY;
                            end

                            OP_JTAG_TMS: begin
                                bit_cnt <= {2'b00, cmd_data[27:23]} + 7'd1;
                                shift_r <= {9'd0, cmd_data[22:0]};
                                state   <= ST_JTAG_TMS_S;
                            end

                            OP_JTAG_PAIR: begin
                                flag_cap_tdo <= cmd_data[27];
                                words_rem    <= cmd_data[11:0] + 12'd1; // total clocks remaining
                                rx_shift_r   <= 32'd0;
                                tdo_bit_idx  <= 5'd0;
                                state        <= ST_JTAG_PAIR_LD;
                            end

                            OP_RVSWD_XFER: begin
                                rv_subop       <= cmd_data[27:26];
                                flag_push_stat <= cmd_data[24];
                                rv_addr        <= cmd_data[6:0];
                                rv_phase       <= 2'd0;
                                rv_step        <= 2'd0;
                                rv_ack         <= 2'd0;
                                rv_par_err     <= 1'b0;
                                par_acc        <= 1'b0;
                                bit_cnt        <= 7'd0;
                                if (cmd_data[27:26] == 2'd2) begin
                                    // Write: load 32-bit WDATA from CMD FIFO first
                                    next_after_pay <= ST_RV_START;
                                    state          <= ST_LOAD_PAY;
                                end else if (cmd_data[27:26] == 2'd1) begin
                                    rv_swclk_r     <= 1'b1;
                                    rv_swdio_oe_r  <= 1'b1;
                                    rv_swdio_out_r <= 1'b1;
                                    state          <= ST_RV_START;
                                end else if (cmd_data[27:26] == 2'd3) begin
                                    rv_swclk_r     <= 1'b0;
                                    rv_swdio_oe_r  <= 1'b1;
                                    rv_swdio_out_r <= 1'b1;
                                    state          <= ST_RV_RESET;
                                end else begin
                                    state <= ST_FETCH_WAIT;
                                end
                            end

                            OP_PACE_MARK: begin
                                if (ENABLE_PACED != 0) begin
                                    pace_push_ts <= cmd_data[24];
                                    if (pace_period != 16'd0) begin
                                        pace_armed <= 1'b1;
                                        state      <= ST_PACE_WAIT;
                                    end else if (cmd_data[24]) begin
                                        rsp_sel        <= 3'd4;
                                        next_after_rsp <= ST_IDLE;
                                        state          <= ST_PUSH_RSP;
                                    end else begin
                                        state <= ST_FETCH_WAIT;
                                    end
                                end else begin
                                    state <= ST_FETCH_WAIT;
                                end
                            end

                            OP_ARM_JTAG_DRW: begin
                                flag_rd        <= cmd_data[27];
                                flag_tms_last  <= cmd_data[26]; // 1 = 36-bit DR (1 bypass TAP), 0 = 35-bit
                                flag_ign_err   <= cmd_data[18]; // 1 = stream mode (emit all, no stat, auto-WAIT retry)
                                flag_push_stat <= ~cmd_data[18];
                                req_orig       <= {1'b0, cmd_data[25:19]}; // pre-computed post_clks (2..127)
                                words_rem      <= cmd_data[11:0] + 12'd1;
                                words_done     <= 12'd0;
                                retry_rem      <= cfg_retry;
                                last_ack       <= 3'd0;
                                par_err        <= 1'b0;
                                if (cmd_data[27]) begin
                                    bit_cnt    <= 7'd3;
                                    state      <= ST_AJ_PRE;
                                end else begin
                                    next_after_pay <= ST_AJ_PRE;
                                    state          <= ST_LOAD_PAY;
                                end
                            end

                            default: begin
                                err_latched <= 1'b1;
                                err_op      <= {4'hE, cmd_data[31:28]};
                                state       <= ST_FETCH_WAIT;
                            end
                        endcase
                    end
                end

                // ---- Common Helper States ----
                ST_LOAD_PAY: begin
                    // Wait for previous pop to settle and payload word to appear in FWFT cmd_data
                    if (!cmd_pop && !cmd_empty) begin
                        cmd_pop    <= 1'b1;
                        shift_r    <= cmd_data;
                        rx_shift_r <= cmd_data;
                        if (next_after_pay == ST_SWD_REQ) begin
                            req_sh    <= req_orig;
                            bit_cnt   <= 7'd8;
                            retry_rem <= cfg_retry;
                            orun_err  <= 1'b0;
                        end else if (next_after_pay == ST_RV_START) begin
                            rv_swclk_r     <= 1'b1;
                            rv_swdio_oe_r  <= 1'b1;
                            rv_swdio_out_r <= 1'b1;
                        end else if (next_after_pay == ST_AJ_PRE) begin
                            bit_cnt        <= 7'd3;
                        end
                        state <= next_after_pay;
                    end
                end

                ST_PUSH_RSP: begin
                    if (!rsp_full) begin
                        state <= next_after_rsp;
                    end
                end

                ST_PACE_WAIT: begin
                    if (ENABLE_PACED == 0) begin
                        state <= ST_IDLE;
                    end else if (pace_cnt_w == 16'd0) begin
                        if (pace_push_ts) begin
                            rsp_sel        <= 3'd4;
                            next_after_rsp <= ST_IDLE;
                            state          <= ST_PUSH_RSP;
                        end else begin
                            state <= ST_IDLE;
                        end
                    end
                end

                // Drain remaining payload words if an SWD multi-word write aborts early
                ST_DRAIN_WR: begin
                    if (words_rem <= 12'd1) begin
                        state <= ST_SWD_FIN_STAT;
                    end else if (!cmd_pop && !cmd_empty) begin
                        cmd_pop   <= 1'b1;
                        words_rem <= words_rem - 12'd1;
                    end
                end

                // ---- SWD Line Reset & Raw Shift ----
                ST_SWD_LR_HI1: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        shift_r <= 32'h0000_E79E;
                        bit_cnt <= 7'd16;
                        state   <= ST_SWD_LR_SEQ;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_LR_SEQ: if (wire_tick_r) begin
                    shift_r <= {1'b0, shift_r[31:1]};
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= 7'd56;
                        state   <= ST_SWD_LR_HI2;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_LR_HI2: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= 7'd8;
                        state   <= ST_SWD_IDLE_RUN;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_IDLE_RUN: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        if (cur_op == OP_SWD_XFER)
                            state <= swd_abort && !flag_rd ? ST_DRAIN_WR : ST_SWD_FIN_STAT;
                        else
                            state <= ST_IDLE;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_RAW_OUT: if (wire_tick_r) begin
                    shift_r <= {1'b0, shift_r[31:1]};
                    if (bit_cnt == 7'd1)
                        state <= ST_IDLE;
                    else
                        bit_cnt <= bit_cnt - 7'd1;
                end

                ST_SWD_RAW_IN: if (wire_tick_r) begin
                    shift_r <= {rx_swdio, shift_r[31:1]};
                    if (bit_cnt == 7'd1) begin
                        rsp_sel        <= 3'd0;
                        next_after_rsp <= ST_IDLE;
                        state          <= ST_PUSH_RSP;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                // ---- SWD Single / Burst Transaction ----
                ST_SWD_REQ: if (wire_tick_r) begin
                    req_sh <= {1'b0, req_sh[7:1]};
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= 7'd1;
                        state   <= ST_SWD_TRN_RD;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_TRN_RD: if (wire_tick_r) begin
                    ack_sh  <= 3'd0;
                    bit_cnt <= 7'd3;
                    state   <= ST_SWD_ACK;
                end

                ST_SWD_ACK: if (wire_tick_r) begin
                    ack_sh <= {rx_swdio, ack_sh[2:1]};
                    if (bit_cnt == 7'd1) begin
                        last_ack <= {rx_swdio, ack_sh[2:1]};
                        if ({rx_swdio, ack_sh[2:1]} == SWD_ACK_OK) begin
                            orun_err      <= 1'b0;
                            retry_pending <= 1'b0;
                            par_acc       <= 1'b0;
                            if (flag_rd) begin
                                bit_cnt <= 7'd32;
                                state   <= ST_SWD_RD_DATA;
                            end else begin
                                bit_cnt <= 7'd1;
                                state   <= ST_SWD_TRN_WR;
                            end
                        end else if ({rx_swdio, ack_sh[2:1]} == SWD_ACK_WAIT && !orun_en && (retry_rem != 8'd0)) begin
                            retry_rem     <= retry_rem - 8'd1;
                            retry_pending <= 1'b1;
                            orun_err      <= 1'b0;
                            bit_cnt       <= 7'd1;
                            state         <= ST_SWD_TRN_WR;
                        end else if (orun_en) begin
                            orun_err      <= 1'b1;
                            retry_pending <= 1'b0;
                            if (flag_rd) begin
                                bit_cnt <= 7'd32;
                                state   <= ST_SWD_RD_DATA;
                            end else begin
                                bit_cnt <= 7'd1;
                                state   <= ST_SWD_TRN_WR;
                            end
                        end else begin
                            orun_err      <= 1'b1;
                            retry_pending <= 1'b0;
                            bit_cnt       <= 7'd1;
                            state         <= ST_SWD_TRN_WR;
                        end
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_RD_DATA: if (wire_tick_r) begin
                    shift_r <= {rx_swdio, shift_r[31:1]};
                    par_acc <= par_acc ^ rx_swdio;
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= 7'd1;
                        state   <= ST_SWD_RD_PAR;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_RD_PAR: if (wire_tick_r) begin
                    if (!orun_err)
                        par_err <= (rx_swdio != par_acc);
                    bit_cnt <= 7'd1;
                    state   <= ST_SWD_TRN_WR;
                end

                ST_SWD_TRN_WR: if (wire_tick_r) begin
                    if (retry_pending) begin
                        retry_pending <= 1'b0;
                        bit_cnt       <= 7'd2;
                        state         <= ST_SWD_WAIT_IDLE;
                    end else if (flag_rd) begin
                        if (orun_err || par_err) begin
                            swd_abort <= 1'b1;
                            if (!flag_ign_err) begin
                                err_latched <= 1'b1;
                                err_op      <= {4'h4, par_err, last_ack};
                            end
                            bit_cnt <= 7'd2;
                            state   <= ST_SWD_IDLE_RUN;
                        end else begin
                            words_done     <= words_done + 12'd1;
                            rsp_sel        <= 3'd0;
                            next_after_rsp <= ST_SWD_NEXT_WORD;
                            state          <= ST_PUSH_RSP;
                        end
                    end else begin
                        if (orun_err && !orun_en) begin
                            swd_abort <= 1'b1;
                            if (!flag_ign_err) begin
                                err_latched <= 1'b1;
                                err_op      <= {4'h4, 1'b0, last_ack};
                            end
                            bit_cnt <= 7'd2;
                            state   <= ST_SWD_IDLE_RUN;
                        end else begin
                            par_acc <= 1'b0;
                            bit_cnt <= 7'd32;
                            state   <= ST_SWD_WR_DATA;
                        end
                    end
                end

                ST_SWD_WR_DATA: if (wire_tick_r) begin
                    par_acc <= par_acc ^ shift_r[0];
                    shift_r <= {1'b0, shift_r[31:1]};
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= 7'd1;
                        state   <= ST_SWD_WR_PAR;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_SWD_WR_PAR: if (wire_tick_r) begin
                    if (orun_err) begin
                        swd_abort <= 1'b1;
                        if (!flag_ign_err) begin
                            err_latched <= 1'b1;
                            err_op      <= {4'h4, 1'b0, last_ack};
                        end
                        bit_cnt <= 7'd2;
                        state   <= ST_SWD_IDLE_RUN;
                    end else begin
                        words_done <= words_done + 12'd1;
                        state      <= ST_SWD_NEXT_WORD;
                    end
                end

                ST_SWD_NEXT_WORD: begin
                    if (words_rem > 12'd1) begin
                        words_rem <= words_rem - 12'd1;
                        if (flag_rd) begin
                            req_sh    <= req_orig;
                            bit_cnt   <= 7'd8;
                            retry_rem <= cfg_retry;
                            orun_err  <= 1'b0;
                            state     <= ST_SWD_REQ;
                        end else begin
                            next_after_pay <= ST_SWD_REQ;
                            state          <= ST_LOAD_PAY;
                        end
                    end else begin
                        bit_cnt <= 7'd2;
                        state   <= ST_SWD_IDLE_RUN;
                    end
                end

                ST_SWD_FIN_STAT: begin
                    if (flag_push_stat) begin
                        rsp_sel        <= 3'd2;
                        next_after_rsp <= ST_IDLE;
                        state          <= ST_PUSH_RSP;
                    end else begin
                        state <= ST_IDLE;
                    end
                end

                ST_SWD_WAIT_IDLE: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        req_sh  <= req_orig;
                        bit_cnt <= 7'd8;
                        state   <= ST_SWD_REQ;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                // ---- JTAG SHIFT / TMS / PACKED PAIR ----
                ST_JTAG_SHIFT_S: if (wire_tick_r) begin
                    shift_r    <= {1'b0, shift_r[31:1]};
                    rx_shift_r <= {rx_tdo, rx_shift_r[31:1]};
                    if (bit_cnt == 7'd1) begin
                        if (flag_cap_tdo) begin
                            rsp_sel        <= 3'd1;
                            next_after_rsp <= ST_IDLE;
                            state          <= ST_PUSH_RSP;
                        end else begin
                            state <= ST_IDLE;
                        end
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_JTAG_TMS_S: if (wire_tick_r) begin
                    shift_r <= {1'b0, shift_r[31:1]};
                    if (bit_cnt == 7'd1)
                        state <= ST_IDLE;
                    else
                        bit_cnt <= bit_cnt - 7'd1;
                end

                ST_JTAG_PAIR_LD: begin
                    if (!cmd_pop && !cmd_empty) begin
                        cmd_pop      <= 1'b1;
                        shift_r      <= cmd_data;
                        pair_in_word <= (words_rem >= 12'd16) ? 5'd16 : words_rem[4:0];
                        state        <= ST_JTAG_PAIR_S;
                    end
                end

                ST_JTAG_PAIR_S: if (wire_tick_r) begin
                    shift_r <= {2'b00, shift_r[31:2]};
                    if (flag_cap_tdo)
                        rx_shift_r <= (tdo_bit_idx == 5'd0) ? {rx_tdo, 31'd0} : {rx_tdo, rx_shift_r[31:1]};
                    words_rem    <= words_rem - 12'd1;
                    pair_in_word <= pair_in_word - 5'd1;

                    if (flag_cap_tdo && (tdo_bit_idx == 5'd31 || words_rem == 12'd1)) begin
                        // Push right-shifted TDO word (zero barrel-shifter LUTs; partial <32b words sit in upper bits)
                        rsp_sel     <= 3'd1;
                        tdo_bit_idx <= 5'd0;
                        if (words_rem == 12'd1)
                            next_after_rsp <= ST_IDLE;
                        else if (pair_in_word == 5'd1)
                            next_after_rsp <= ST_JTAG_PAIR_LD;
                        else
                            next_after_rsp <= ST_JTAG_PAIR_S;
                        state <= ST_PUSH_RSP;
                    end else begin
                        if (flag_cap_tdo)
                            tdo_bit_idx <= tdo_bit_idx + 5'd1;
                        if (words_rem == 12'd1)
                            state <= ST_IDLE;
                        else if (pair_in_word == 5'd1)
                            state <= ST_JTAG_PAIR_LD;
                    end
                end

                // ---- Hardware ARM-JTAG APACC DRW Burst (zero per-word AHB gap, WAIT-safe!) ----
                ST_AJ_PRE: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        ack_sh  <= 3'd0;
                        bit_cnt <= 7'd3;
                        state   <= ST_AJ_ACK;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_AJ_ACK: if (wire_tick_r) begin
                    ack_sh <= {rx_tdo, ack_sh[2:1]};
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= flag_tms_last ? 7'd33 : 7'd32;
                        state   <= ST_AJ_DATA;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_AJ_DATA: if (wire_tick_r) begin
                    shift_r <= {1'b0, shift_r[31:1]};
                    if (!(flag_tms_last && (bit_cnt == 7'd1)))
                        rx_shift_r <= {rx_tdo, rx_shift_r[31:1]};
                    if (bit_cnt == 7'd1) begin
                        bit_cnt <= req_orig[6:0];
                        state   <= ST_AJ_POST;
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_AJ_POST: if (wire_tick_r) begin
                    if (bit_cnt == 7'd1) begin
                        last_ack <= ack_sh;
                        if (ack_sh != 3'b010) begin
                            if (flag_ign_err && (ack_sh == 3'b001) && (retry_rem != 8'd0)) begin
                                retry_rem <= retry_rem - 8'd1;
                                bit_cnt   <= 7'd3;
                                state     <= ST_AJ_PRE;
                            end else begin
                                if (flag_ign_err) begin
                                    err_latched <= 1'b1;
                                    err_op      <= {4'hA, 1'b0, ack_sh};
                                end
                                if (!flag_rd && words_rem > 12'd1)
                                    state <= ST_DRAIN_WR;
                                else
                                    state <= ST_SWD_FIN_STAT;
                            end
                        end else begin
                            words_done <= words_done + 12'd1;
                            if (flag_rd && (words_done != 12'd0 || flag_ign_err)) begin
                                rsp_sel        <= 3'd1;
                                next_after_rsp <= ST_AJ_NEXT;
                                state          <= ST_PUSH_RSP;
                            end else begin
                                state <= ST_AJ_NEXT;
                            end
                        end
                    end else begin
                        bit_cnt <= bit_cnt - 7'd1;
                    end
                end

                ST_AJ_NEXT: begin
                    if (words_rem > 12'd1) begin
                        words_rem <= words_rem - 12'd1;
                        if (flag_rd) begin
                            bit_cnt <= 7'd3;
                            state   <= ST_AJ_PRE;
                        end else begin
                            next_after_pay <= ST_AJ_PRE;
                            state          <= ST_LOAD_PAY;
                        end
                    end else begin
                        state <= ST_SWD_FIN_STAT;
                    end
                end

                // ---- WCH 2-Wire RVSWD (52-bit Short Frame, Glitch-Free 4-Phase) ----
                ST_RV_START: if (wire_tick_r) begin
                    if (rv_step == 2'd0) begin
                        rv_swdio_oe_r  <= 1'b1;
                        rv_swdio_out_r <= 1'b0; // START: SWDIO 1->0 while SWCLK=1
                        rv_swclk_r     <= 1'b1;
                        rv_step        <= 2'd1;
                    end else if (rv_step == 2'd1) begin
                        rv_step <= 2'd2;
                    end else begin
                        rv_swclk_r     <= 1'b0; // Drop SWCLK first
                        rv_swdio_oe_r  <= 1'b1;
                        rv_swdio_out_r <= 1'b0;
                        bit_cnt        <= 7'd0;
                        rv_phase       <= 2'd0;
                        state          <= ST_RV_SHIFT;
                    end
                end

                ST_RV_SHIFT: if (wire_tick_r) begin
                    case (rv_phase)
                        2'd0: begin
                            rv_phase <= 2'd1;
                            if (bit_cnt < 7'd7) begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= rv_addr[6 - bit_cnt[2:0]];
                            end else if (bit_cnt == 7'd7) begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= (rv_subop == 2'd2);
                            end else if (bit_cnt == 7'd8) begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= rv_hdr_par;
                            end else if (bit_cnt < 7'd12) begin
                                rv_swdio_oe_r  <= 1'b0;
                            end else if (bit_cnt == 7'd12) begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= 1'b0;
                            end else if (bit_cnt == 7'd13) begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= 1'b1;
                            end else if (bit_cnt < 7'd46) begin
                                if (rv_subop == 2'd2) begin
                                    rv_swdio_oe_r  <= 1'b1;
                                    rv_swdio_out_r <= shift_r[31];
                                end else begin
                                    rv_swdio_oe_r  <= 1'b0;
                                end
                            end else if (bit_cnt == 7'd46) begin
                                if (rv_subop == 2'd2) begin
                                    rv_swdio_oe_r  <= 1'b1;
                                    rv_swdio_out_r <= rv_data_par;
                                end else begin
                                    rv_swdio_oe_r  <= 1'b0;
                                end
                            end else if (bit_cnt < 7'd50) begin
                                rv_swdio_oe_r  <= 1'b0;
                            end else begin
                                rv_swdio_oe_r  <= 1'b1;
                                rv_swdio_out_r <= 1'b1;
                            end
                        end
                        2'd1: begin
                            rv_swclk_r <= 1'b1;
                            rv_phase   <= 2'd2;
                        end
                        2'd2: begin
                            rv_phase <= 2'd3;
                        end
                        default: begin
                            if (rv_subop == 2'd1) begin
                                if ((bit_cnt >= 7'd14) && (bit_cnt < 7'd46)) begin
                                    shift_r <= {shift_r[30:0], sample_swdio_r};
                                    par_acc <= par_acc ^ sample_swdio_r;
                                end else if (bit_cnt == 7'd46) begin
                                    rv_par_err <= (par_acc != sample_swdio_r);
                                    par_err    <= (par_acc != sample_swdio_r);
                                end
                            end else begin
                                if ((bit_cnt >= 7'd14) && (bit_cnt < 7'd46))
                                    shift_r <= {shift_r[30:0], 1'b0};
                            end
                            if (bit_cnt == 7'd48)      rv_ack[1] <= sample_swdio_r;
                            else if (bit_cnt == 7'd49) rv_ack[0] <= sample_swdio_r;

                            rv_swclk_r <= 1'b0;
                            if (bit_cnt == 7'd51) begin
                                rv_step <= 2'd0;
                                state   <= ST_RV_STOP;
                            end else begin
                                bit_cnt  <= bit_cnt + 7'd1;
                                rv_phase <= 2'd0;
                            end
                        end
                    endcase
                end

                ST_RV_RESET: if (wire_tick_r) begin
                    rv_swdio_oe_r  <= 1'b1;
                    rv_swdio_out_r <= 1'b1;
                    case (rv_phase)
                        2'd0: begin rv_swclk_r <= 1'b0; rv_phase <= 2'd1; end
                        2'd1: begin rv_swclk_r <= 1'b1; rv_phase <= 2'd2; end
                        2'd2: begin rv_phase   <= 2'd3; end
                        default: begin
                            rv_swclk_r <= 1'b0;
                            if (bit_cnt == 7'd99) begin
                                rv_step <= 2'd0;
                                state   <= ST_RV_STOP;
                            end else begin
                                bit_cnt  <= bit_cnt + 7'd1;
                                rv_phase <= 2'd0;
                            end
                        end
                    endcase
                end

                ST_RV_STOP: if (wire_tick_r) begin
                    case (rv_step)
                        2'd0: begin rv_swclk_r <= 1'b0; rv_swdio_oe_r <= 1'b1; rv_swdio_out_r <= 1'b0; rv_step <= 2'd1; end
                        2'd1: begin rv_swclk_r <= 1'b1; rv_swdio_oe_r <= 1'b1; rv_swdio_out_r <= 1'b0; rv_step <= 2'd2; end
                        2'd2: begin rv_swclk_r <= 1'b1; rv_swdio_oe_r <= 1'b1; rv_swdio_out_r <= 1'b1; rv_step <= 2'd3; end
                        default: begin
                            rv_swclk_r     <= 1'b1;
                            rv_swdio_oe_r  <= 1'b0;
                            rv_swdio_out_r <= 1'b1;
                            last_ack       <= {1'b0, rv_ack};
                            if (rv_subop == 2'd1) begin
                                rsp_sel        <= 3'd0;
                                next_after_rsp <= ST_RV_FIN_STAT;
                                state          <= ST_PUSH_RSP;
                            end else begin
                                state <= ST_RV_FIN_STAT;
                            end
                        end
                    endcase
                end

                ST_RV_FIN_STAT: begin
                    if (flag_push_stat) begin
                        rsp_sel        <= 3'd3;
                        next_after_rsp <= ST_IDLE;
                        state          <= ST_PUSH_RSP;
                    end else begin
                        state <= ST_IDLE;
                    end
                end

                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
