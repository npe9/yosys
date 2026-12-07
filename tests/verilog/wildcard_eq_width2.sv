// More paths into the same comparison: case inside, an unpacked-array item,
// an expression operand (carry kept), a narrow signed operand against an
// unsigned item, a package function, a struct member, a part select and
// generate-scoped wires. Expectations checked in Verilator 5.052.
package wp;
	function automatic logic hit(input logic [7:0] v);
		return v ==? 4'b1???;
	endfunction
endpackage
module wildcard_eq_width2(
	input logic [7:0] a, b,
	input logic signed [3:0] ns,
	output logic ok
);
	localparam logic [3:0] ARR [2] = '{4'b1???, 4'b0001};
	typedef struct packed { logic [3:0] hi; logic [7:0] lo; } s_t;
	s_t st;
	assign st = {a[3:0], b};
	logic c_in;
	always_comb begin
		c_in = 0;
		case (a) inside
			4'b1???: c_in = 1;
			default: c_in = 0;
		endcase
	end
	wire arr_in = a inside {ARR};
	wire e_weq = (a + b) ==? 9'b1_????_????;
	wire ns_u = ns ==? 8'b0000_1???;
	wire f_hit = wp::hit(a);
	wire st_in = st.lo inside {4'b1???};
	wire ps_weq = a[7:2] ==? 4'b1?1?;
	logic [3:0] g;
	for (genvar i = 0; i < 4; i++) begin : gen
		wire [7:0] sh = a >> i;
		assign g[i] = sh ==? 4'b11??;
	end
	assign ok =
		c_in == (a[7:4] == 0 && a[3]) &&
		arr_in == (a == 8'h01 || (a[7:4] == 0 && a[3])) &&
		e_weq == ({1'b0, a} + {1'b0, b} >= 9'h100) &&
		ns_u == (ns[3]) && // ns zero-extends: 0000_1xxx needs ns[3]=1
		f_hit == (a[7:4] == 0 && a[3]) &&
		st_in == (b[7:4] == 0 && b[3]) &&
		ps_weq == (a[7:6] == 0 && a[5] && a[3]) &&
		g[0] == (a[7:4] == 0 && a[3:2] == 2'b11) &&
		g[1] == (a[7:5] == 0 && a[4:3] == 2'b11) &&
		g[2] == (a[7:6] == 0 && a[5:4] == 2'b11) &&
		g[3] == (a[7] == 0 && a[6:5] == 2'b11);
endmodule
