// IEEE 1800-2017 6.10: only a continuous-assignment LHS or an instance /
// primitive port expression declares an implicit net. An undeclared name
// read on the RHS of a procedural assignment is an undeclared identifier.
module sub_o(output o); assign o = 1'b1; endmodule

module E_rhs_ff(input clk, output reg q);
  always @(posedge clk) q <= undecl;
endmodule

module E_rhs_comb(input a, output reg y);
  always @* y = undecl & a;
endmodule

module E_rhs_init(output reg y);
  initial y = undecl;
endmodule

// an implicit net declared by a continuous-assignment LHS
module W_lhsnet(input clk, a, output reg q);
  assign undecl = a;
  always @(posedge clk) q <= undecl;
endmodule

// an implicit net declared by an instance port expression
module W_cellport(input clk, output reg q);
  sub_o u(.o(undecl));
  always @(posedge clk) q <= undecl;
endmodule
