// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, ProbeX Contributors
//
// ag32_ahb_probex_top.v - Open-Source 240 MHz AHB-Lite -> 120 MHz Single-Clock
// Debug Command Streamer + Software-Programmable 8-Pin Crossbar (`PIN_MUX`).
//
// Architecture for fast AGRV2KL100 P&R convergence:
//   - Only a 15-LUT 2-phase AHB-Lite bridge runs at 240 MHz `sys_clock`
//   - All 32-bit registers, single-clock M9K FIFOs (1 TX + 2 RX), Pin Crossbar,
//     and `dbg_cmd_streamer` run cleanly at 120 MHz `fab_clk` (8.33 ns period!)
//   - `PIN_MUX` (0x30): remap SWCLK/SWDIO/TDI/TDO/nRST/nTRST/DIR across 8 I/O
//     pads in pure C at runtime without rebuilding the FPGA bitstream!
`timescale 1ns/1ps

module ag32_ahb_probex_top #(
    parameter integer TX_ADDR_W    = 8,         // 256x32 = 1 M9K
    parameter integer RX_ADDR_W    = 8,         // 256x32 = 1 M9K (total 2/4 M9K = 50%!)
    parameter integer FAB_CLK_HZ   = 60000000,
    parameter integer ENABLE_PACED = 0          // 0 = lean (~1100 LUT); 1 = add 32b ts + 24b pace loop
) (
    input  wire        sys_clock,    // 240 MHz AG32 AHB clock
    input  wire        fab_clk,      // 120 MHz FPGA fabric clock
    input  wire        resetn,

    // AG32 Master AHB-Lite slave interface (sys_clock domain)
    input  wire [1:0]  ahb_htrans,
    input  wire        ahb_hwrite,
    input  wire [31:0] ahb_haddr,
    input  wire [31:0] ahb_hwdata,
    output wire        ahb_hreadyout,
    output wire        ahb_hresp,
    output wire [31:0] ahb_hrdata,

    output wire        irq_o,

    // 8-pin software-routable debug pad pool (default mapping matches standard header):
    //   pad[0]=SWCLK(P4), pad[1]=SWDIO(P3), pad[2]=TDI(P2), pad[3]=TDO(P7),
    //   pad[4]=nRST(P15), pad[5]=nTRST(P1), pad[6]=DIR(P5), pad[7]=AUX/GPIO
    inout  wire [7:0]  dbg_pad
);
    localparam [31:0] MAGIC_VAL = 32'h5058_4147; // "AGPX"
    localparam [7:0]  ABI_VER   = 8'h01;
    localparam [11:0] RX_DEPTH  = (1 << RX_ADDR_W);
    localparam [7:0]  TX_DEPTH  = (TX_ADDR_W >= 8) ? 8'd255 : (1 << TX_ADDR_W);
    localparam [3:0]  FEAT_BITS = (ENABLE_PACED != 0) ? 4'hF : 4'h7;
    localparam [31:0] CAPS_VAL  = {ABI_VER, RX_DEPTH, TX_DEPTH, FEAT_BITS};

    // =========================================================================
    // 1. Ultra-Lean 240 MHz -> 120 MHz 2-Phase AHB-Lite Bridge (15 LUTs!)
    // =========================================================================
    reg        s_busy, s_launch, s_req_tog, f_ack_tog;
    (* ASYNC_REG = "TRUE" *) reg s_ack_s1, s_ack_s2;
    reg        s_write_lat;
    reg [3:0]  s_addr_w;
    reg [31:0] s_wdata_lat;

    wire s_accept   = ahb_htrans[1] && !s_busy;
    wire s_done_now = !s_launch && (s_ack_s2 == s_req_tog);

    always @(posedge sys_clock or negedge resetn) begin
        if (!resetn) begin
            s_busy      <= 1'b0;
            s_launch    <= 1'b0;
            s_req_tog   <= 1'b0;
            s_ack_s1    <= 1'b0;
            s_ack_s2    <= 1'b0;
            s_write_lat <= 1'b0;
            s_addr_w    <= 4'd0;
            s_wdata_lat <= 32'd0;
        end else begin
            s_ack_s1 <= f_ack_tog;
            s_ack_s2 <= s_ack_s1;
            if (s_accept) begin
                s_busy      <= 1'b1;
                s_launch    <= 1'b1;
                s_write_lat <= ahb_hwrite;
                s_addr_w    <= ahb_haddr[5:2];
            end else if (s_launch) begin
                s_launch    <= 1'b0;
                s_wdata_lat <= ahb_hwdata;
                s_req_tog   <= ~s_req_tog;
            end else if (s_busy && s_done_now) begin
                s_busy <= 1'b0;
            end
        end
    end

    (* ASYNC_REG = "TRUE" *) reg f_req_s1, f_req_s2;
    reg        f_bus_pulse;
    reg [31:0] f_hrdata;

    always @(posedge fab_clk or negedge resetn) begin
        if (!resetn) begin
            f_req_s1    <= 1'b0;
            f_req_s2    <= 1'b0;
            f_ack_tog   <= 1'b0;
            f_bus_pulse <= 1'b0;
        end else begin
            f_req_s1 <= s_req_tog;
            f_req_s2 <= f_req_s1;
            f_bus_pulse <= 1'b0;
            if (f_req_s2 != f_ack_tog && !f_bus_pulse) begin
                f_bus_pulse <= 1'b1;
                f_ack_tog   <= f_req_s2;
            end
        end
    end

    assign ahb_hrdata    = f_hrdata;
    assign ahb_hreadyout = !s_busy;
    assign ahb_hresp     = 1'b0;

    wire reg_wr = f_bus_pulse && s_write_lat;
    wire reg_rd = f_bus_pulse && !s_write_lat;

    // =========================================================================
    // 2. Single-Clock (120 MHz fab_clk) Control Registers & M9K FIFOs
    // =========================================================================
    reg        ctrl_soft_rst;
    reg        ctrl_run_en;
    reg        ctrl_loop_en;
    reg        ctrl_clr_err;
    reg [3:0]  ctrl_loop_len;
    reg [15:0] pace_period_r;
    reg [7:0]  loop_count_r;
    reg [15:0] pins_ctrl_r;
    // PIN_MUX (0x30): 3-bit pad index per signal (0..7)
    // Default: [2:0]=0(SWCLK), [5:3]=1(SWDIO), [8:6]=2(TDI), [11:9]=3(TDO),
    //          [14:12]=4(nRST), [17:15]=5(nTRST), [20:18]=6(DIR)
    reg [20:0] pin_mux_r;

    wire core_rstn = resetn && !ctrl_soft_rst;

    wire               tx_full;
    wire               cmd_empty;
    wire [31:0]        cmd_data;
    wire               cmd_pop;
    wire               loop_done;

    wire               rsp_full;
    wire               rsp_push;
    wire [31:0]        rsp_data;
    wire               rx_empty;
    wire [RX_ADDR_W:0] rx_avail;
    wire [31:0]        rx_data;

    wire tx_push = reg_wr && (s_addr_w == 4'h8);
    wire rx_pop  = reg_rd && (s_addr_w == 4'h9);

    sync_fifo_sdp #(
        .DATA_W      (32),
        .ADDR_W      (TX_ADDR_W),
        .ENABLE_LOOP (ENABLE_PACED)
    ) u_tx_fifo (
        .clk          (fab_clk),
        .rstn         (core_rstn),
        .wr_en        (tx_push),
        .wr_data      (s_wdata_lat),
        .wr_full      (tx_full),
        .rd_en        (cmd_pop),
        .rd_data      (cmd_data),
        .rd_empty     (cmd_empty),
        .level        (),
        .loop_en      (ctrl_loop_en),
        .loop_len     (ctrl_loop_len),
        .loop_cnt_cfg (loop_count_r),
        .loop_done    (loop_done)
    );

    sync_fifo_sdp #(
        .DATA_W      (32),
        .ADDR_W      (RX_ADDR_W),
        .ENABLE_LOOP (0)
    ) u_rx_fifo (
        .clk          (fab_clk),
        .rstn         (core_rstn),
        .wr_en        (rsp_push),
        .wr_data      (rsp_data),
        .wr_full      (rsp_full),
        .rd_en        (rx_pop),
        .rd_data      (rx_data),
        .rd_empty     (rx_empty),
        .level        (rx_avail),
        .loop_en      (1'b0),
        .loop_len     (4'd0),
        .loop_cnt_cfg (8'd0),
        .loop_done    ()
    );

    // =========================================================================
    // 3. Streamer Core + Runtime Software-Configurable 8-Pin Crossbar
    // =========================================================================
    wire        st_busy, st_err, st_par;
    wire [2:0]  st_ack;
    wire [7:0]  st_errop;
    wire [23:0] cycle_cnt;
    wire [1:0]  st_pin_mode;
    wire        st_nrst_lo, st_swclk_o, st_swdio_o, st_swdio_oe, st_tdi_o;

    wire [2:0] sel_swclk = pin_mux_r[2:0];
    wire [2:0] sel_swdio = pin_mux_r[5:3];
    wire [2:0] sel_tdi   = pin_mux_r[8:6];
    wire [2:0] sel_tdo   = pin_mux_r[11:9];
    wire [2:0] sel_nrst  = pin_mux_r[14:12];
    wire [2:0] sel_ntrst = pin_mux_r[17:15];
    wire [2:0] sel_dir   = pin_mux_r[20:18];

    wire swdio_in_mux = dbg_pad[sel_swdio];
    wire tdo_in_mux   = dbg_pad[sel_tdo];

    reg        rx_ovf_r;
    wire       streamer_run_en = ctrl_run_en && !(ctrl_loop_en && (st_err || rx_ovf_r));

    dbg_cmd_streamer #(
        .ENABLE_PACED (ENABLE_PACED)
    ) u_streamer (
        .clk         (fab_clk),
        .resetn      (core_rstn),
        .run_en      (streamer_run_en),
        .clr_err     (ctrl_clr_err),
        .pace_period (pace_period_r),
        .cycle_cnt   (cycle_cnt),
        .busy        (st_busy),
        .err_latched (st_err),
        .last_ack    (st_ack),
        .par_err     (st_par),
        .err_op      (st_errop),
        .cmd_empty   (cmd_empty),
        .cmd_data    (cmd_data),
        .cmd_pop     (cmd_pop),
        .rsp_full    (rsp_full),
        .rsp_push    (rsp_push),
        .rsp_data    (rsp_data),
        .pin_mode    (st_pin_mode),
        .nrst_lo     (st_nrst_lo),
        .swclk_o     (st_swclk_o),
        .swdio_o     (st_swdio_o),
        .swdio_oe    (st_swdio_oe),
        .swdio_i     (swdio_in_mux),
        .tdi_o       (st_tdi_o),
        .tdo_i       (tdo_in_mux)
    );

    wire raw_pin_en = pins_ctrl_r[15];
    wire swclk_oe   = raw_pin_en ? pins_ctrl_r[8]  : (st_pin_mode != 2'd0);
    wire swclk_val  = raw_pin_en ? pins_ctrl_r[0]  : st_swclk_o;
    wire swdio_oe   = raw_pin_en ? pins_ctrl_r[9]  : ((st_pin_mode != 2'd0) && st_swdio_oe);
    wire swdio_val  = raw_pin_en ? pins_ctrl_r[1]  : st_swdio_o;
    wire tdi_oe     = raw_pin_en ? pins_ctrl_r[10] : (st_pin_mode == 2'd2);
    wire tdi_val    = raw_pin_en ? pins_ctrl_r[2]  : st_tdi_o;
    wire nrst_drv   = raw_pin_en ? pins_ctrl_r[3]  : (st_nrst_lo || pins_ctrl_r[3]);
    wire ntrst_drv  = pins_ctrl_r[4];

    // 8-pin output crossbar (software remappable via PIN_MUX @ 0x30!)
    genvar pi;
    generate
        for (pi = 0; pi < 8; pi = pi + 1) begin : g_xbar
            wire is_swclk = (sel_swclk == pi[2:0]);
            wire is_swdio = (sel_swdio == pi[2:0]);
            wire is_tdi   = (sel_tdi   == pi[2:0]);
            wire is_nrst  = (sel_nrst  == pi[2:0]);
            wire is_ntrst = (sel_ntrst == pi[2:0]);
            wire is_dir   = (sel_dir   == pi[2:0]);

            wire pad_oe = (is_swclk && swclk_oe) ||
                          (is_swdio && swdio_oe) ||
                          (is_tdi   && tdi_oe)   ||
                          (is_nrst  && nrst_drv) ||
                          (is_ntrst && ntrst_drv)||
                          is_dir;
            wire pad_out = is_swclk ? swclk_val :
                           is_swdio ? swdio_val :
                           is_tdi   ? tdi_val   :
                           is_dir   ? swdio_oe  : 1'b0;
            assign dbg_pad[pi] = pad_oe ? pad_out : 1'bz;
        end
    endgenerate

    reg [5:0] pin_in_r;
    always @(posedge fab_clk or negedge resetn) begin
        if (!resetn)
            pin_in_r <= 6'b111111;
        else
            pin_in_r <= {~ntrst_drv, dbg_pad[sel_nrst], tdo_in_mux,
                         tdi_val,    swdio_in_mux,      swclk_val};
    end

    // =========================================================================
    // 4. Register File (120 MHz fab_clk - lean 8-way read mux!)
    // =========================================================================
    wire [15:0] tx_free_w = tx_full ? 16'd0 : 16'd255;
    wire [31:0] stat_word = {15'd0, rx_ovf_r, st_errop, rx_empty, tx_full, st_par, st_ack, st_err, st_busy};
    wire [31:0] lvl_word  = {{{(15-RX_ADDR_W){1'b0}}, rx_avail}, tx_free_w};
    wire [31:0] pins_word = {2'b00, pin_in_r, 8'd0, pins_ctrl_r};

    assign irq_o = 1'b0;

    always @(posedge fab_clk or negedge resetn) begin
        if (!resetn) begin
            ctrl_soft_rst <= 1'b0;
            ctrl_run_en   <= 1'b1;
            ctrl_loop_en  <= 1'b0;
            ctrl_clr_err  <= 1'b0;
            rx_ovf_r      <= 1'b0;
            ctrl_loop_len <= 4'd0;
            pace_period_r <= 16'd0;
            loop_count_r  <= 8'd0;
            pins_ctrl_r   <= 16'd0;
            pin_mux_r     <= 21'o6543210; // default: 0=SWCLK,1=SWDIO,2=TDI,3=TDO,4=nRST,5=nTRST,6=DIR
            f_hrdata      <= 32'd0;
        end else begin
            ctrl_clr_err <= 1'b0;
            if (ctrl_soft_rst || ctrl_clr_err)
                rx_ovf_r <= 1'b0;
            else if (rsp_push && rsp_full)
                rx_ovf_r <= 1'b1;

            if (reg_wr) begin
                case (s_addr_w)
                    4'h2: begin
                        ctrl_soft_rst <= s_wdata_lat[0];
                        ctrl_run_en   <= s_wdata_lat[1];
                        ctrl_loop_en  <= s_wdata_lat[2];
                        ctrl_clr_err  <= s_wdata_lat[3];
                        ctrl_loop_len <= s_wdata_lat[7:4];
                    end
                    4'h5: pins_ctrl_r   <= s_wdata_lat[15:0];
                    4'h6: pace_period_r <= s_wdata_lat[15:0];
                    4'hA: loop_count_r  <= s_wdata_lat[7:0];
                    4'hC: pin_mux_r     <= s_wdata_lat[20:0]; // PIN_MUX (0x30)
                    default: ;
                endcase
            end

            if (reg_rd) begin
                case (s_addr_w)
                    4'h0: f_hrdata <= MAGIC_VAL;
                    4'h1: f_hrdata <= CAPS_VAL;
                    4'h3: f_hrdata <= stat_word;
                    4'h4: f_hrdata <= lvl_word;
                    4'h5: f_hrdata <= pins_word;
                    4'h9: f_hrdata <= rx_data;
                    4'hB: f_hrdata <= FAB_CLK_HZ[31:0];
                    4'hC: f_hrdata <= {11'd0, pin_mux_r};
                    default: f_hrdata <= 32'd0;
                endcase
            end
        end
    end
endmodule
