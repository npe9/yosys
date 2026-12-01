// cdc7 (2026-12-01) pins: Gray-only pointer step check (C), a registered
// decode whose MSB is a pass-through stage (D), and a FIFO read word
// consumed through destination-side logic (B).

// C: Gray-only counter g <= b2g(g2b(g) + inc), no binary register
module c7_gray #(parameter STEP2 = 0, BADG2B = 0) (
  input  logic       clk_a, clk_b, rst_n, inc,
  output logic [3:0] cnt_b
);
  function automatic logic [3:0] g2b(input logic [3:0] g);
    g2b[3] = g[3];
    for (int i = 2; i >= 0; i--) g2b[i] = g2b[i+1] ^ g[i];
  endfunction
  function automatic logic [3:0] b2g(input logic [3:0] b);
    return b ^ (b >> 1);
  endfunction
  logic [3:0] g_a, cur, step;
  assign cur = BADG2B ? g_a : g2b(g_a);
  assign step = STEP2 ? {2'b00, inc, 1'b0} : {3'b000, inc};
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) g_a <= '0;
    else g_a <= b2g(cur + step);
  logic [3:0] s1_b, s2_b;
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin s1_b <= '0; s2_b <= '0; cnt_b <= '0; end
    else begin s1_b <= g_a; s2_b <= s1_b; cnt_b <= g2b(s2_b); end
endmodule

// D: registered Gray of a binary counter, per-bit registered decode
// (cnt_b[4] <= s2_b[4] extends that bit's synchronizer chain); MIX = 1:
// bit 0 reads the stage-3 MSB with stage-2 bits (two clk_b cycles mixed)
module c7_dec #(parameter BIN = 0, MIX = 0) (
  input  logic       clk_a, clk_b, rst_a_n, rst_b_n, en,
  output logic [4:0] cnt_b
);
  logic [4:0] b_a, g_a;
  always_ff @(posedge clk_a or negedge rst_a_n)
    if (!rst_a_n) begin b_a <= '0; g_a <= '0; end
    else begin
      if (en) b_a <= b_a - 5'd1;
      g_a <= BIN ? b_a : b_a ^ (b_a >> 1);
    end
  logic [4:0] s1_b, s2_b;
  always_ff @(posedge clk_b or negedge rst_b_n)
    if (!rst_b_n) begin s1_b <= '0; s2_b <= '0; cnt_b <= '0; end
    else begin
      s1_b <= g_a; s2_b <= s1_b;
      cnt_b[4] <= s2_b[4];
      cnt_b[3] <= s2_b[4] ^ s2_b[3];
      cnt_b[2] <= s2_b[4] ^ s2_b[3] ^ s2_b[2];
      cnt_b[1] <= s2_b[4] ^ s2_b[3] ^ s2_b[2] ^ s2_b[1];
      cnt_b[0] <= (MIX ? cnt_b[4] : s2_b[4]) ^ s2_b[3] ^ s2_b[2] ^ s2_b[1] ^ s2_b[0];
    end
endmodule

// B: depth-4 async FIFO, request-gated read, combinational read word
// consumed by acc + word and err | (word != exp).
// V = 1: the sum also adds a raw clk_a register; V = 2: the compare reads
// storage m0 directly; V = 3: storage is written one clk_a cycle after the
// pointer that publishes it (unsafe, the obligation fails)
module c7_fifo #(parameter V = 0) (
  input  logic clk_a, clk_b, rst_n, push, pop,
  input  logic [7:0] din,
  output logic [7:0] q, output logic flag
);
  logic [2:0] wb_a, wg_a, rb_b, rg_b, wn, rn, wgn, rgn;
  logic [2:0] ws1_b, ws2_b, rs1_a, rs2_a;
  logic full_a, empty_b, we, re, we_d;
  logic [1:0] wa_d;
  logic [7:0] m0, m1, m2, m3, word, din_a, din_d, wdat;
  logic [1:0] wadr;
  logic wen;
  assign we = push & ~full_a;
  assign re = pop & ~empty_b;
  assign wn = wb_a + {2'b00, we};
  assign rn = rb_b + {2'b00, re};
  assign wgn = wn ^ (wn >> 1);
  assign rgn = rn ^ (rn >> 1);
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) begin wb_a <= '0; wg_a <= '0; rs1_a <= '0; rs2_a <= '0; full_a <= 1'b0; end
    else begin
      wb_a <= wn; wg_a <= wgn; rs1_a <= rg_b; rs2_a <= rs1_a;
      full_a <= wgn == {~rs2_a[2:1], rs2_a[0]};
    end
  assign wen = V == 3 ? we_d : we;
  assign wadr = V == 3 ? wa_d : wb_a[1:0];
  assign wdat = V == 3 ? din_d : din;
  always_ff @(posedge clk_a) begin
    din_a <= din; we_d <= we; wa_d <= wb_a[1:0]; din_d <= din;
    if (wen) case (wadr) 2'd0: m0 <= wdat; 2'd1: m1 <= wdat; 2'd2: m2 <= wdat; default: m3 <= wdat; endcase
  end
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin rb_b <= '0; rg_b <= '0; ws1_b <= '0; ws2_b <= '0; empty_b <= 1'b1; end
    else begin
      rb_b <= rn; rg_b <= rgn; ws1_b <= wg_a; ws2_b <= ws1_b;
      empty_b <= rgn == ws2_b;
    end
  always_comb case (rb_b[1:0]) 2'd0: word = m0; 2'd1: word = m1; 2'd2: word = m2; default: word = m3; endcase
  logic [7:0] acc_b, exp_b;
  logic err_b;
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin acc_b <= '0; exp_b <= '0; err_b <= 1'b0; end
    else if (re) begin
      acc_b <= V == 1 ? acc_b + word + din_a : acc_b + word;
      exp_b <= exp_b + 8'd1;
      err_b <= err_b | ((V == 2 ? m0 : word) != exp_b);
    end
  assign q = acc_b;
  assign flag = err_b;
endmodule
