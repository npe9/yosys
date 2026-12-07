// IEEE 1800-2017 11.4.6 / 11.4.13: the operands of ==?, !=? and inside
// extend to the wider width as for == (zero-extended unless both are
// signed) before the item's x/z/? bits become don't-cares.
module wildcard_eq_width(
	input logic [7:0] a,
	input logic signed [7:0] s,
	input logic [3:0] n,
	input logic signed [3:0] ns,
	output logic ok
);
	// narrow unsigned item: upper bits of a must be 0
	wire u_weq = a ==? 4'b1???;
	wire u_wne = a !=? 4'b1???;
	wire u_in  = a inside {4'b1???};
	wire u_in2 = a inside {4'b0001, 4'b1?0?};
	// both signed: the item sign-extends
	wire s_weq = s ==? 4'sb1???;
	wire s_in  = s inside {4'sb1???};
	// only one side signed: zero-extend
	wire m_weq = s ==? 4'b1???;
	// narrow left operand, wide item
	wire n_weq = n ==? 8'b0000_1??1;
	wire n_hi  = n ==? 8'b1???_????;
	wire ns_weq = ns ==? 8'sb1111_1???;
	// unsized fill: every bit a don't-care
	wire all_z = a ==? 'z;

	assign ok =
		u_weq == (a[7:4] == 4'b0000 && a[3]) &&
		u_wne == !(a[7:4] == 4'b0000 && a[3]) &&
		u_in  == (a[7:4] == 4'b0000 && a[3]) &&
		u_in2 == (a == 8'h01 || (a[7:4] == 4'b0000 && a[3] && !a[1])) &&
		s_weq == (s[7:3] == 5'b11111) &&
		s_in  == (s[7:3] == 5'b11111) &&
		m_weq == (s[7:3] == 5'b00001) &&
		n_weq == (n[3] && n[0]) &&
		n_hi  == 1'b0 &&
		ns_weq == ns[3] &&
		all_z == 1'b1;
endmodule
