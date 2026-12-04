// IEEE 1800-2017 6.10: only a continuous-assignment LHS or a port
// expression declares an implicit net. An undeclared name used anywhere
// else is not one (implicit_other_ctx.ys).
module E_evctl(input a, output reg q);
  always @(posedge undecl_clk) q <= a;
endmodule
module E_proc_lhs(input a, output y);
  always @* undecl_l = a;
  assign y = a;
endmodule
module E_sysarg(input clk);
  always @(posedge clk) $display("%b", undecl_s);
endmodule
module E_assert(input clk);
  a1: assert property (@(posedge clk) undecl_p);
endmodule
// still implicit nets: a continuous-assignment LHS, a port expression
// of an instance or of a primitive (an input terminal included)
module W_sub(input i, output o);
  assign o = i;
endmodule
module W_ports(input a, output y);
  assign lhs_net = a;
  W_sub u(.i(port_in), .o(port_out));
  and g(prim_out, a, prim_in);
  assign y = lhs_net ^ port_out ^ prim_out;
endmodule
