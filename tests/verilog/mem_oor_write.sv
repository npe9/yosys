// Writes to a memory through an index that can leave the range, and an index
// sum: each dut_N must match ref_N, which guards or narrows the index itself
// (7.4.6: a write out of range changes nothing; 11.5.1/11.5.2: an index is
// self-determined, so m[a+b] wraps at the width of a+b). mem2reg duts here;
// mem_oor_write_mem.sv has the same duts on the $mem path.
module dut_1(input clk, input [2:0] a, input [3:0] d, output [3:0] q0, q1, q2, q3); // narrow_u
  (* mem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) m[a] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
endmodule
module ref_1(input clk, input [2:0] a, input [3:0] d, output [3:0] q0, q1, q2, q3); // narrow_u
  (* nomem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) if (a <= 3) m[a[1:0]] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
endmodule
module dut_4(input clk, input signed [2:0] a, input [3:0] d, output [3:0] q0, q1, q2, q3, q4, q5, q6, q7); // signed
  (* mem2reg *) reg [3:0] m [0:7];
  always @(posedge clk) m[a] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
  assign q4 = m[4];
  assign q5 = m[5];
  assign q6 = m[6];
  assign q7 = m[7];
endmodule
module ref_4(input clk, input signed [2:0] a, input [3:0] d, output [3:0] q0, q1, q2, q3, q4, q5, q6, q7); // signed
  (* nomem2reg *) reg [3:0] m [0:7];
  always @(posedge clk) if (a >= 0) m[a[1:0]] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
  assign q4 = m[4];
  assign q5 = m[5];
  assign q6 = m[6];
  assign q7 = m[7];
endmodule
module dut_6(input clk, input [1:0] a, input [1:0] b, input [3:0] d, output [3:0] q0, q1, q2, q3, q4, q5); // sum_wrap
  (* mem2reg *) reg [3:0] m [0:5];
  always @(posedge clk) m[a + b] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
  assign q4 = m[4];
  assign q5 = m[5];
endmodule
module ref_6(input clk, input [1:0] a, input [1:0] b, input [3:0] d, output [3:0] q0, q1, q2, q3, q4, q5); // sum_wrap
  (* nomem2reg *) reg [3:0] m [0:5];
  always @(posedge clk) if (2'(a + b) <= 5) m[2'(a + b)] <= d;
  assign q0 = m[0];
  assign q1 = m[1];
  assign q2 = m[2];
  assign q3 = m[3];
  assign q4 = m[4];
  assign q5 = m[5];
endmodule
module dut_8(input clk, input rst, input [2:0] a, input d, output [3:0] q0, q1, q2, q3); // bitsel
  (* mem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) if (rst) begin m[0] <= 1; m[1] <= 2; m[2] <= 3; m[3] <= 4; end else m[a][1] <= d;
  assign q0 = m[0]; assign q1 = m[1]; assign q2 = m[2]; assign q3 = m[3];
endmodule
module ref_8(input clk, input rst, input [2:0] a, input d, output [3:0] q0, q1, q2, q3);
  (* nomem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) if (rst) begin m[0] <= 1; m[1] <= 2; m[2] <= 3; m[3] <= 4; end else if (a <= 3) m[a[1:0]][1] <= d;
  assign q0 = m[0]; assign q1 = m[1]; assign q2 = m[2]; assign q3 = m[3];
endmodule
module dut_9(input clk, input rst, input [3:0] d, output [3:0] q0, q1, q2, q3); // const_oor
  (* mem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) if (rst) begin m[0] <= 1; m[1] <= 2; m[2] <= 3; m[3] <= 4; end else begin m[5] <= d; m[4] <= ~d; end
  assign q0 = m[0]; assign q1 = m[1]; assign q2 = m[2]; assign q3 = m[3];
endmodule
module ref_9(input clk, input rst, input [3:0] d, output [3:0] q0, q1, q2, q3);
  (* nomem2reg *) reg [3:0] m [0:3];
  always @(posedge clk) if (rst) begin m[0] <= 1; m[1] <= 2; m[2] <= 3; m[3] <= 4; end
  assign q0 = m[0]; assign q1 = m[1]; assign q2 = m[2]; assign q3 = m[3];
endmodule
module dut_11(input clk, input [1:0] a, b, input [3:0] d, output [3:0] r, q1, q5); // sum_rw
  (* mem2reg *) reg [3:0] m [0:5];
  always @(posedge clk) m[a+b] <= d;
  assign r = m[a+b]; assign q1 = m[1]; assign q5 = m[5];
endmodule
module ref_11(input clk, input [1:0] a, b, input [3:0] d, output [3:0] r, q1, q5);
  (* nomem2reg *) reg [3:0] m [0:5]; wire [1:0] s = a + b;
  always @(posedge clk) m[s] <= d;
  assign r = m[s]; assign q1 = m[1]; assign q5 = m[5];
endmodule
