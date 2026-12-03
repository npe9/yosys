// cdc11 (2026-12-02): the first synchronizer stage read by an output port
// is sync-fanout. The output port is an alias of the stage-1 net, and
// SigMap's representative of that net is not the port wire.
module sp_q1(input clk_a, clk_b, d, output q, output m);
  reg s0; always @(posedge clk_a) s0 <= d;
  reg s1, s2; always @(posedge clk_b) begin s1 <= s0; s2 <= s1; end
  assign q = s2; assign m = s1;
endmodule
module sp_bus(input clk_a, clk_b, input [1:0] d, output [1:0] q, output m);
  reg [1:0] s0; always @(posedge clk_a) s0 <= d;
  reg [1:0] s1, s2; always @(posedge clk_b) begin s1 <= s0; s2 <= s1; end
  assign q = s2; assign m = s1[1];
endmodule
module sp_sub(input clk, d, output q, output q1);
  reg s1, s2; always @(posedge clk) begin s1 <= d; s2 <= s1; end
  assign q = s2; assign q1 = s1;
endmodule
module sp_hier(input clk_a, clk_b, d, output q, output m);
  reg s0; always @(posedge clk_a) s0 <= d;
  sp_sub u(.clk(clk_b), .d(s0), .q(q), .q1(m));
endmodule
module sp_q2(input clk_a, clk_b, d, output q);
  reg s0; always @(posedge clk_a) s0 <= d;
  reg s1, s2; always @(posedge clk_b) begin s1 <= s0; s2 <= s1; end
  assign q = s2;
endmodule
