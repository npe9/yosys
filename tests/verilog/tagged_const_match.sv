// IEEE 1800-2017 12.6, 12.6.1: constant expression patterns in
// case/casez/casex ... matches, `if (x matches k)' and `x matches k ? :'.
// casez ignores z/? bits of the pattern, casex also x bits; case, if and
// ?: compare every bit, so a pattern with an x/z bit never matches a
// two-state value. The constant takes the width of the matched value.
module tagged_const_match(input logic [7:0] a, input logic f, output logic ok);
	logic [1:0] o_case, o_casez, o_casex, o_if, o_cond;
	logic [1:0] e_case, e_casez, e_casex, e_if, e_cond;

	always_comb begin
		o_case = 0;
		case (a) matches
			8'b1z00_0000 : o_case = 1;	// z compared: never
			8'h18 : o_case = 2;
			-1 : o_case = 3;		// converted to 8'hff
		endcase
		o_casez = 0;
		casez (a) matches
			4'b1?0z : o_casez = 1;		// narrow: a[7:4] must be 0
			8'bx000_0001 : o_casez = 2;	// x compared under casez: never
			8'h55 &&& f : o_casez = 3;
		endcase
		o_casex = 0;
		casex (a) matches
			8'b1x?z_0000 : o_casex = 1;
			8'h01 : o_casex = 2;
		endcase
		if (a matches 8'b0000_00z1) o_if = 1;	// never
		else if (a matches 8'h03) o_if = 2;
		else o_if = 0;
	end
	assign o_cond = (a matches 4'b1??1) ? 2'd1 : (a matches 8'h07) ? 2'd2 : 2'd0;

	assign e_case = a == 8'h18 ? 2 : a == 8'hff ? 3 : 0;
	assign e_casez = (a[7:4] == 0 && a[3] && !a[1]) ? 1 : (a == 8'h55 && f) ? 3 : 0;
	assign e_casex = (a[7] && a[3:0] == 0) ? 1 : a == 8'h01 ? 2 : 0;
	assign e_if = a == 8'h03 ? 2 : 0;
	assign e_cond = a == 8'h07 ? 2 : 0;
	assign ok = o_case == e_case && o_casez == e_casez && o_casex == e_casex && o_if == e_if && o_cond == e_cond;
endmodule
