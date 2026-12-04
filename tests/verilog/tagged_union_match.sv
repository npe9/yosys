// IEEE 1800-2017 11.9 / 12.6: tagged union construction and pattern
// matching (tag compare, member patterns, pattern variable bindings)
module tagged_match(input logic [1:0] sel, input logic [15:0] x, y, output logic ok);
	typedef union tagged {
		struct { bit [3:0] val1, val2; } a;
		struct { bit [7:0] val1, val2; } b;
		struct { bit [15:0] val1, val2; } c;
	} u;
	typedef union tagged {
		void Invalid;
		int Valid;
	} vint;
	u t;
	vint vi;
	logic [15:0] o1, o2, o4, e1, e2, e4;
	logic [31:0] o3, e3;
	logic m1, m2, em1, em2;

	always_comb begin
		case (sel)
			0: t = tagged a '{x[3:0], y[3:0]};
			1: t = tagged b '{x[7:0], y[7:0]};
			default: t = tagged c '{x, y};
		endcase
		if (sel[0])
			vi = tagged Valid (32'(x));
		else
			vi = tagged Invalid;
	end

	// case matches: the same name bound at two widths, a constant field
	always_comb begin
		o1 = 16'hdead;
		case (t) matches
			tagged a '{.v, 0} : o1 = 16'(v) + 16'h100;
			tagged a '{.v1, .v2} : o1 = {8'(v1), 8'(v2)};
			tagged b '{.v1, .v2} &&& (v1 > v2) : o1 = {v1, v2};
			tagged c '{0, .v} : o1 = v;
			default : o1 = 16'hffff;
		endcase
	end

	// casez: a z/? bit of a constant field is a don't care
	always_comb begin
		o4 = 0;
		casez (t) matches
			tagged a '{4'b1?0?, .w} : o4 = 16'(w);
			tagged b .* : o4 = 1;
		endcase
	end

	// if: the pattern variables live in the true branch
	always_comb begin
		if (t matches tagged c '{.p, .q})
			o2 = p ^ q;
		else
			o2 = 16'h1234;
	end

	// conditional expression, void member
	assign o3 = vi matches tagged Valid .n ? n + 1 : 32'hffffffff;
	assign m1 = vi matches tagged Invalid;
	assign m2 = t matches tagged b '{.*, 8'h5};

	// the expected values, written without tagged unions
	always_comb begin
		case (sel)
			0: e1 = y[3:0] == 0 ? 16'(x[3:0]) + 16'h100 : {4'h0, x[3:0], 4'h0, y[3:0]};
			1: e1 = x[7:0] > y[7:0] ? {x[7:0], y[7:0]} : 16'hffff;
			default: e1 = x == 0 ? y : 16'hffff;
		endcase
		e2 = sel[1] ? x ^ y : 16'h1234;
		e3 = sel[0] ? 32'(x) + 1 : 32'hffffffff;
		e4 = sel == 0 ? (x[3] == 1'b1 && x[1] == 1'b0 ? 16'(y[3:0]) : 0) : sel == 1 ? 1 : 0;
		em1 = !sel[0];
		em2 = sel == 1 && y[7:0] == 8'h5;
	end
	assign ok = o1 == e1 && o2 == e2 && o3 == e3 && o4 == e4 && m1 == em1 && m2 == em2;
endmodule
// IEEE 1800-2017 12.6.1 Example 5: nested tagged union patterns; a
// nonblocking construction in a clocked process
module tagged_nested(input logic clk, input logic [1:0] op, input logic [4:0] r1, r2, input logic [9:0] a, output logic ok);
	typedef union tagged {
		struct { bit [4:0] reg1, reg2, regd; } Add;
		union tagged {
			bit [9:0] JmpU;
			struct { bit [1:0] cc; bit [9:0] addr; } JmpC;
		} Jmp;
	} Instr;
	Instr i, q;
	logic [9:0] pc, epc;
	always_comb begin
		case (op)
			0: i = tagged Add '{r1, r2, 5'd3};
			1: i = tagged Jmp (tagged JmpU (a));
			default: i = tagged Jmp (tagged JmpC '{op, a});
		endcase
	end
	always_ff @(posedge clk)
		if (op == 1)
			q <= tagged Jmp (tagged JmpU (a));
		else
			q <= tagged Add '{r1, r2, 5'd0};
	always_comb begin
		pc = 0;
		case (i) matches
			tagged Add '{.s1, .s2, .rd} &&& (rd != 0) : pc = 10'(s1) + 10'(s2) + 10'(rd);
			tagged Jmp (tagged JmpU .t) : pc = t;
			tagged Jmp (tagged JmpC '{.c, .t}) : if (c == 2'b11) pc = ~t; else pc = t + 1;
		endcase
		case (op)
			0: epc = 10'(r1) + 10'(r2) + 3;
			1: epc = a;
			2: epc = a + 1;
			default: epc = ~a;
		endcase
	end
	logic qok;
	always_comb begin
		qok = 1;
		case (q) matches
			tagged Add '{.*, .*, .rd} : qok = rd == 0;
			tagged Jmp (tagged JmpC .*) : qok = 0;
		endcase
	end
	assign ok = pc == epc && qok;
endmodule
