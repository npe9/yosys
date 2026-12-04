// Memories whose unpacked range reaches below 0 (IEEE 1800-2017 7.4.2):
// every element exists and is addressed by its declared index, through
// mem2reg (registers `m[-3]'..) and through $mem (OFFSET < 0), for
// constant and dynamic, signed and unsigned indices, and 2-D arrays.
// Each dut_* is checked against ref_*, the same design over a 0-based
// range with explicit index arithmetic (mem_negative_index.ys).
module dut_a(input clk, input we, input we2, input we3, input [2:0] ua, input signed [2:0] sa, input [3:0] wd, input [3:0] wd2,
  output [3:0] r_u, output [3:0] r_s, output [3:0] r_c, output [3:0] q_u, output [3:0] q_s, output [3:0] q_c, output [3:0] q2);
  reg [3:0] m2 [-3:2][0:1];
  // in range only: out-of-range mem2reg aliasing is a separate, pre-existing issue
  wire v2 = sa >= -3 && sa <= 2;
  always @(posedge clk) if (we && v2) m2[sa][ua[0]] <= wd;
  assign q2 = v2 ? m2[sa][ua[0]] : 4'bx;
  wire [3:0] c [-3:2];
  assign c[-3] = 4'd12;
  assign c[-2] = 4'd15;
  assign c[-1] = 4'd2;
  assign c[0] = 4'd5;
  assign c[1] = 4'd8;
  assign c[2] = 4'd11;
  assign r_u = c[ua];
  assign r_s = c[sa];
  assign r_c = c[-2];
  reg [3:0] m [-3:2];
  always @(posedge clk) begin
    if (we) m[sa] <= wd;
    if (we2) m[ua] <= wd2;
    if (we3) m[-3] <= wd ^ wd2;
  end
  assign q_u = m[ua];
  assign q_s = m[sa];
  assign q_c = m[2];
endmodule
module ref_a(input clk, input we, input we2, input we3, input [2:0] ua, input signed [2:0] sa, input [3:0] wd, input [3:0] wd2,
  output [3:0] r_u, output [3:0] r_s, output [3:0] r_c, output [3:0] q_u, output [3:0] q_s, output [3:0] q_c, output [3:0] q2);
  localparam integer LO = -3, HI = 2;
  wire signed [31:0] iu = $signed({29'd0, ua});
  wire signed [31:0] is_ = sa;
  wire vu = iu >= LO && iu <= HI, vs = is_ >= LO && is_ <= HI;
  wire [31:0] ou = iu - LO, os = is_ - LO;
  reg [3:0] m2 [0:5][0:1];
  always @(posedge clk) if (we && vs) m2[os][ua[0]] <= wd;
  assign q2 = vs ? m2[os][ua[0]] : 4'bx;
  wire [3:0] c [0:5];
  assign c[0] = 4'd12;
  assign c[1] = 4'd15;
  assign c[2] = 4'd2;
  assign c[3] = 4'd5;
  assign c[4] = 4'd8;
  assign c[5] = 4'd11;
  assign r_u = vu ? c[ou] : 4'bx;
  assign r_s = vs ? c[os] : 4'bx;
  assign r_c = c[1];
  reg [3:0] m [0:5];
  always @(posedge clk) begin
    if (we && vs) m[os] <= wd;
    if (we2 && vu) m[ou] <= wd2;
    if (we3) m[0] <= wd ^ wd2;
  end
  assign q_u = vu ? m[ou] : 4'bx;
  assign q_s = vs ? m[os] : 4'bx;
  assign q_c = m[5];
endmodule
module dut_b(input clk, input we, input we2, input we3, input [2:0] ua, input signed [2:0] sa, input [3:0] wd, input [3:0] wd2,
  output [3:0] r_u, output [3:0] r_s, output [3:0] r_c, output [3:0] q_u, output [3:0] q_s, output [3:0] q_c, output [3:0] q2);
  reg [3:0] m2 [-2:-5][0:1];
  // in range only: out-of-range mem2reg aliasing is a separate, pre-existing issue
  wire v2 = sa >= -5 && sa <= -2;
  always @(posedge clk) if (we && v2) m2[sa][ua[0]] <= wd;
  assign q2 = v2 ? m2[sa][ua[0]] : 4'bx;
  wire [3:0] c [-2:-5];
  assign c[-5] = 4'd6;
  assign c[-4] = 4'd9;
  assign c[-3] = 4'd12;
  assign c[-2] = 4'd15;
  assign r_u = c[ua];
  assign r_s = c[sa];
  assign r_c = c[-4];
  reg [3:0] m [-2:-5];
  always @(posedge clk) begin
    if (we) m[sa] <= wd;
    if (we2) m[ua] <= wd2;
    if (we3) m[-5] <= wd ^ wd2;
  end
  assign q_u = m[ua];
  assign q_s = m[sa];
  assign q_c = m[-2];
endmodule
module ref_b(input clk, input we, input we2, input we3, input [2:0] ua, input signed [2:0] sa, input [3:0] wd, input [3:0] wd2,
  output [3:0] r_u, output [3:0] r_s, output [3:0] r_c, output [3:0] q_u, output [3:0] q_s, output [3:0] q_c, output [3:0] q2);
  localparam integer LO = -5, HI = -2;
  wire signed [31:0] iu = $signed({29'd0, ua});
  wire signed [31:0] is_ = sa;
  wire vu = iu >= LO && iu <= HI, vs = is_ >= LO && is_ <= HI;
  wire [31:0] ou = iu - LO, os = is_ - LO;
  reg [3:0] m2 [0:3][0:1];
  always @(posedge clk) if (we && vs) m2[os][ua[0]] <= wd;
  assign q2 = vs ? m2[os][ua[0]] : 4'bx;
  wire [3:0] c [0:3];
  assign c[0] = 4'd6;
  assign c[1] = 4'd9;
  assign c[2] = 4'd12;
  assign c[3] = 4'd15;
  assign r_u = vu ? c[ou] : 4'bx;
  assign r_s = vs ? c[os] : 4'bx;
  assign r_c = c[1];
  reg [3:0] m [0:3];
  always @(posedge clk) begin
    if (we && vs) m[os] <= wd;
    if (we2 && vu) m[ou] <= wd2;
    if (we3) m[0] <= wd ^ wd2;
  end
  assign q_u = vu ? m[ou] : 4'bx;
  assign q_s = vs ? m[os] : 4'bx;
  assign q_c = m[3];
endmodule
