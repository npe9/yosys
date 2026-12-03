// pulse loss (2026-12-03): a lone synchronizer whose launch flop provably
// carries a one-cycle pulse is WARNING pulse-launch.
module pl_edge(input clk_a, clk_b, p, output y);         // rising-edge detector
  reg pq = 0, src = 0; always @(posedge clk_a) begin pq <= p; src <= p & ~pq; end
  reg s1 = 0, s2 = 0; always @(posedge clk_b) begin s1 <= src; s2 <= s1; end
  assign y = s2;
endmodule
module pl_tick(input clk_a, clk_b, output y);            // terminal-count tick
  reg [2:0] cnt = 0; reg tick = 0;
  always @(posedge clk_a) begin cnt <= cnt + 1'b1; tick <= (cnt == 3'd7); end
  reg s1 = 0, s2 = 0; always @(posedge clk_b) begin s1 <= tick; s2 <= s1; end
  assign y = s2;
endmodule
module pl_toggle(input clk_a, clk_b, ev, output y);      // toggle: not a pulse
  reg src = 0; always @(posedge clk_a) if (ev) src <= ~src;
  reg s1 = 0, s2 = 0, s3 = 0; always @(posedge clk_b) begin s1 <= src; s2 <= s1; s3 <= s2; end
  assign y = s2 ^ s3;
endmodule
module pl_stretch(input clk_a, clk_b, p, output y);      // high for 2 cycles
  reg pq = 0, src = 0; always @(posedge clk_a) begin pq <= p; src <= p | pq; end
  reg s1 = 0, s2 = 0; always @(posedge clk_b) begin s1 <= src; s2 <= s1; end
  assign y = s2;
endmodule
