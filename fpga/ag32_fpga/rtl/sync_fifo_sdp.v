// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, ProbeX Contributors
//
// sync_fifo_sdp.v - Ultra-Lean Single-Clock Simple Dual-Port M9K FIFO (FWFT)
// Supports optional hardware replay loop (ENABLE_LOOP=1) for zero-jitter paced sampling.
// Uses ~25 LUTs + 1..2 M9Ks (zero Gray-code CDC overhead!).
`timescale 1ns/1ps

module sync_fifo_sdp #(
    parameter integer DATA_W      = 32,
    parameter integer ADDR_W      = 8,   // 256x32 = 1 M9K, 512x32 = 2 M9K
    parameter integer ENABLE_LOOP = 0
) (
    input  wire                clk,
    input  wire                rstn,

    input  wire                wr_en,
    input  wire [DATA_W-1:0]   wr_data,
    output wire                wr_full,

    input  wire                rd_en,
    output wire [DATA_W-1:0]   rd_data,
    output wire                rd_empty,
    output wire [ADDR_W:0]     level,

    input  wire                loop_en,
    input  wire [3:0]          loop_len,
    input  wire [7:0]          loop_cnt_cfg,
    output reg                 loop_done
);
    localparam integer DEPTH = (1 << ADDR_W);

    (* ram_style = "block" *) reg [DATA_W-1:0] mem [0:DEPTH-1];

    reg [ADDR_W-1:0] wr_ptr;
    reg [ADDR_W-1:0] rd_ptr;
    reg [ADDR_W:0]   cnt;
    reg [7:0]        loop_rem;
    reg              loop_active;
    reg              loop_en_d;
    reg              rd_valid;

    wire use_loop = (ENABLE_LOOP != 0) && loop_active && !loop_done;

    assign wr_full  = (cnt == DEPTH[ADDR_W:0]);
    assign rd_empty = use_loop ? !rd_valid : ((cnt == {(ADDR_W+1){1'b0}}) || !rd_valid);
    assign level    = rd_valid ? cnt : {(ADDR_W+1){1'b0}};

    wire wr_fire = wr_en && !wr_full;
    wire rd_fire = rd_en && !rd_empty;

    wire [3:0]        loop_last   = loop_len - 4'd1;
    wire              loop_wrap   = use_loop && (rd_ptr[3:0] >= loop_last);
    wire [ADDR_W-1:0] rd_ptr_next = loop_wrap ? {ADDR_W{1'b0}} : (rd_ptr + {{(ADDR_W-1){1'b0}}, 1'b1});
    wire [ADDR_W-1:0] ram_raddr   = rd_fire ? rd_ptr_next : rd_ptr;

    reg [DATA_W-1:0] ram_q;
    always @(posedge clk) begin
        if (wr_fire)
            mem[wr_ptr] <= wr_data;
        ram_q <= mem[ram_raddr];
    end
    assign rd_data = ram_q;

    wire loop_start = (ENABLE_LOOP != 0) && loop_en && !loop_en_d;
    wire rw_hazard  = wr_fire && (wr_ptr == ram_raddr);

    always @(posedge clk or negedge rstn) begin
        if (!rstn) begin
            wr_ptr      <= {ADDR_W{1'b0}};
            rd_ptr      <= {ADDR_W{1'b0}};
            cnt         <= {(ADDR_W+1){1'b0}};
            loop_rem    <= 8'd0;
            loop_active <= 1'b0;
            loop_done   <= 1'b0;
            loop_en_d   <= 1'b0;
            rd_valid    <= 1'b0;
        end else begin
            loop_en_d <= loop_en;

            if (wr_fire)
                wr_ptr <= wr_ptr + {{(ADDR_W-1){1'b0}}, 1'b1};

            if (loop_start) begin
                loop_active <= (loop_len != 4'd0);
                loop_rem    <= loop_cnt_cfg;
                loop_done   <= 1'b0;
                rd_ptr      <= {ADDR_W{1'b0}};
                rd_valid    <= 1'b0;
            end else begin
                if (ENABLE_LOOP != 0) begin
                    if (!loop_en) begin
                        loop_active <= 1'b0;
                        loop_done   <= 1'b0;
                    end else if (use_loop && rd_fire && loop_wrap) begin
                        if (loop_rem == 8'd1) begin
                            loop_done   <= 1'b1;
                            loop_active <= 1'b0;
                        end else if (loop_rem > 8'd1) begin
                            loop_rem <= loop_rem - 8'd1;
                        end
                    end
                end
                if (rd_fire)
                    rd_ptr <= rd_ptr_next;
                rd_valid <= !rw_hazard;
            end

            if (!use_loop) begin
                case ({wr_fire, rd_fire})
                    2'b10:   cnt <= cnt + {{ADDR_W{1'b0}}, 1'b1};
                    2'b01:   cnt <= cnt - {{ADDR_W{1'b0}}, 1'b1};
                    default: ;
                endcase
            end
        end
    end
endmodule
