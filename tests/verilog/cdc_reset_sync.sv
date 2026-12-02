// cdc8 (2026-12-01): reset-synchronizer ERROR classes reset-sync-oneflop and
// reset-glitch, with OK twins.  See cdc_reset_sync.ys.

// 1: 2-flop reset sync from an external port, consumers on the tail: OK
module c8_sync2 (input logic clk, input logic arst_n, input logic [3:0] d, output logic [3:0] q);
  logic m1, m2;
  always_ff @(posedge clk or negedge arst_n)
    if (!arst_n) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk or negedge m2)
    if (!m2) q <= '0; else q <= d;
endmodule

// 3: one-flop sync from an external port: ERROR
module c8_one_port (input logic clk, input logic arst_n, input logic [3:0] d, output logic [3:0] q);
  logic ready;
  always_ff @(posedge clk or negedge arst_n)
    if (!arst_n) ready <= 1'b0; else ready <= 1'b1;
  always_ff @(posedge clk or negedge ready)
    if (!ready) q <= '0; else q <= d;
endmodule

// 4: one-flop sync of another domain's reset flop, active-high, inverter on the way: ERROR
module c8_one_foreign (input logic clk_a, input logic clk_b, input logic rst_n, input logic go,
                      input logic [3:0] d, output logic [3:0] q);
  logic kill_a, hold_b, rst_b;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) kill_a <= 1'b1; else kill_a <= go;
  always_ff @(posedge clk_b or posedge kill_a)
    if (kill_a) hold_b <= 1'b1; else hold_b <= 1'b0;
  assign rst_b = ~(~hold_b);
  always_ff @(posedge clk_b or posedge rst_b)
    if (rst_b) q <= '0; else q <= d;
endmodule

// 5: valid 2-flop chain but the consumers tap stage 1: ERROR
module c8_tap1 (input logic clk, input logic arst_n, input logic [3:0] d, output logic [3:0] q,
               output logic [3:0] p);
  logic m1, m2;
  always_ff @(posedge clk or negedge arst_n)
    if (!arst_n) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk or negedge m1)
    if (!m1) q <= '0; else q <= d;
  always_ff @(posedge clk or negedge m2)
    if (!m2) p <= '0; else p <= d;
endmodule

// 6: reset decoded combinationally from a multi-bit register, then a 2-flop sync: ERROR
module c8_dec_comb (input logic clk_a, input logic clk_b, input logic rst_n, input logic [2:0] op,
                   input logic [3:0] d, output logic [3:0] q);
  logic [2:0] op_a;
  logic kill, m1, m2;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) op_a <= 3'd0; else op_a <= op;
  assign kill = (op_a == 3'd5);
  always_ff @(posedge clk_b or posedge kill)
    if (kill) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk_b or negedge m2)
    if (!m2) q <= '0; else q <= d;
endmodule

// 7: same decode, registered in the source domain first, then a 2-flop sync: OK
module c8_dec_reg (input logic clk_a, input logic clk_b, input logic rst_n, input logic [2:0] op,
                  input logic [3:0] d, output logic [3:0] q);
  logic [2:0] op_a;
  logic kill_q, m1, m2;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) op_a <= 3'd0; else op_a <= op;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) kill_q <= 1'b0; else kill_q <= (op_a == 3'd5);
  always_ff @(posedge clk_b or posedge kill_q)
    if (kill_q) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk_b or negedge m2)
    if (!m2) q <= '0; else q <= d;
endmodule

// 8: power-on reset ANDed with a registered soft reset (one flop leaf), then a 2-flop sync: OK
module c8_and_soft (input logic clk_a, input logic clk_b, input logic por_n, input logic sw,
                   input logic [3:0] d, output logic [3:0] q);
  logic sw_q, comb_n, m1, m2;
  always_ff @(posedge clk_a or negedge por_n)
    if (!por_n) sw_q <= 1'b0; else sw_q <= sw;
  assign comb_n = por_n & ~sw_q;
  always_ff @(posedge clk_b or negedge comb_n)
    if (!comb_n) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk_b or negedge m2)
    if (!m2) q <= '0; else q <= d;
endmodule

// 9: same-domain decode after the synchronizer: tail AND a local flop drives an async reset: ERROR
module c8_dec_after (input logic clk, input logic arst_n, input logic en, input logic [3:0] d,
                    output logic [3:0] q);
  logic m1, m2, en_q, lrst_n;
  always_ff @(posedge clk or negedge arst_n)
    if (!arst_n) begin m1 <= 1'b0; m2 <= 1'b0; end else begin m1 <= 1'b1; m2 <= m1; end
  always_ff @(posedge clk or negedge m2)
    if (!m2) en_q <= 1'b0; else en_q <= en;
  assign lrst_n = m2 & en_q;
  always_ff @(posedge clk or negedge lrst_n)
    if (!lrst_n) q <= '0; else q <= d;
endmodule

