// cdc12 (2026-12-02): a Gray-coded bus read in the destination with no
// decoder (the synced word used as is) is OK gray-bus once the encoder is
// recognized and the step proof holds.
module gn_ok(input clk_a, clk_b, output [3:0] q_b);
  reg [3:0] bin = 0, gray = 0;
  always @(posedge clk_a) bin <= bin + 1'b1;
  always @(posedge clk_a) gray <= bin ^ (bin >> 1);
  reg [3:0] s1, s2;
  always @(posedge clk_b) begin s1 <= gray; s2 <= s1; end
  assign q_b = s2;
endmodule
// the binary register can be loaded: the step proof fails
module gn_load(input clk_a, clk_b, ld, input [3:0] din, output [3:0] q_b);
  reg [3:0] bin = 0, gray = 0; wire [3:0] bnext = ld ? din : bin + 1'b1;
  always @(posedge clk_a) begin bin <= bnext; gray <= bnext ^ (bnext >> 1); end
  reg [3:0] s1, s2;
  always @(posedge clk_b) begin s1 <= gray; s2 <= s1; end
  assign q_b = s2;
endmodule
// destination logic combines the bits (not a decoder shape): no OK
module gn_comb(input clk_a, clk_b, output nz);
  reg [3:0] bin = 0, gray = 0;
  always @(posedge clk_a) bin <= bin + 1'b1;
  always @(posedge clk_a) gray <= bin ^ (bin >> 1);
  reg [3:0] s1, s2; reg f;
  always @(posedge clk_b) begin s1 <= gray; s2 <= s1; f <= |s2; end
  assign nz = f;
endmodule
// stage 1 of bit 0 also leaves through a port: bit 0 is sync-fanout and
// the rest of the word is not OK
module gn_drop(input clk_a, clk_b, output [3:0] q_b, output m);
  reg [3:0] bin = 0, gray = 0;
  always @(posedge clk_a) bin <= bin + 1'b1;
  always @(posedge clk_a) gray <= bin ^ (bin >> 1);
  reg [3:0] s1, s2;
  always @(posedge clk_b) begin s1 <= gray; s2 <= s1; end
  assign q_b = s2; assign m = s1[0];
endmodule
