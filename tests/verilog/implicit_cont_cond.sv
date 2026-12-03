// IEEE 1800-2017 6.10: only a continuous-assignment LHS or an instance /
// primitive port expression declares an implicit net. An undeclared name
// read on the RHS of a continuous assignment or in a condition is an
// undeclared identifier.
module sub_o(output o); assign o = 1'b1; endmodule

module E_assign_rhs(output y);
  assign y = undecl;
endmodule

module E_if_cond(input clk, a, output reg q);
  always @(posedge clk) if (undecl) q <= a;
endmodule

module E_case_sel(input clk, output reg q);
  always @(posedge clk) case (undecl) 1'b1: q <= 1'b1; default: q <= 1'b0; endcase
endmodule

module E_case_item(input clk, input [1:0] s, output reg q);
  always @(posedge clk) case (s) undecl: q <= 1'b1; default: q <= 1'b0; endcase
endmodule

// an implicit net declared by a continuous-assignment LHS
module W_lhsnet(input a, output y);
  assign undecl = a;
  assign y = undecl;
endmodule

// an implicit net declared by an instance port expression
module W_cellport(input clk, a, output reg q, output y);
  sub_o u(.o(undecl));
  assign y = undecl;
  always @(posedge clk) if (undecl) q <= a;
endmodule

// declared inside a generate block and read there
module W_gen_lhs(input a, output y);
  if (1) begin : g
    assign un = a;
    assign y = un;
  end
endmodule

// an implicit net declared by a primitive terminal, input included: the
// primitive is lowered to an assignment before this check runs
module W_prim_in(input a, output y);
  xor g(y, a, undecl);
endmodule
