// A memory read after a blocking write in the same process sees the write
// (IEEE 1800-2017 10.4.1). mem2reg lowers it right; a memory kept as a
// memory would read the old contents, so the frontend refuses it.
module dut_s(input clk, input [1:0] a, input [3:0] d, output reg [3:0] q);
  reg [3:0] m [0:3];
  always @(posedge clk) begin m[a] = d; q <= m[a]; end
endmodule
module dut_c(input [1:0] a, input [3:0] d, output reg [3:0] q);
  reg [3:0] m [0:3];
  always @* begin m[0] = 0; m[1] = 0; m[2] = 0; m[3] = 0; m[a] = d; q = m[a]; end
endmodule
// a read before the write, in a loop: the second iteration reads it back
module dut_l(input clk, input [3:0] d, output reg [3:0] q);
  reg [3:0] m [0:3];
  integer i;
  always @(posedge clk) for (i = 0; i < 2; i = i + 1) begin q <= m[0]; m[0] = d; end
endmodule
module ref_s(input clk, input [1:0] a, input [3:0] d, output reg [3:0] q);
  always @(posedge clk) q <= d;
endmodule
module ref_c(input [1:0] a, input [3:0] d, output [3:0] q);
  assign q = d;
endmodule
module ref_l(input clk, input [3:0] d, output reg [3:0] q);
  always @(posedge clk) q <= d;
endmodule
