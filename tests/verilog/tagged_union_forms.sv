// IEEE 1800-2017 11.9 / 12.6: tagged union and structure pattern forms
// beyond the parenthesized payload: `tagged m <primary>' (an identifier,
// number, concatenation, cast or nested tagged expression), structure
// patterns with member names (any order, omitted members ignored), and
// tagged union values in continuous assignments and declarations.
// paren-less payloads (construction and patterns)
module tf_paren(input logic [1:0] op, input logic [7:0] d, input logic [9:0] a, output logic ok);
	typedef union tagged { void None; bit [7:0] Some; } opt;
	typedef union tagged {
		struct packed { bit [4:0] r1, r2; } Add;
		union tagged { bit [9:0] JmpU; struct packed { bit [1:0] cc; bit [9:0] addr; } JmpC; } Jmp;
	} Instr;
	opt v;
	Instr i;
	logic [7:0] o, e;
	logic [9:0] pc, epc;
	always_comb begin
		case (op)
			0: v = tagged Some d;
			1: v = tagged Some 8'd5;
			2: v = tagged Some {d[3:0], d[7:4]};
			default: v = tagged None;
		endcase
		o = 8'haa;
		case (v) matches
			tagged Some 8'd5 : o = 8'h55;
			tagged Some .n : o = n;
			tagged None : o = 8'h11;
		endcase
		case (op)
			0: e = d == 5 ? 8'h55 : d;
			1: e = 8'h55;
			2: e = {d[3:0], d[7:4]} == 5 ? 8'h55 : {d[3:0], d[7:4]};
			default: e = 8'h11;
		endcase
	end
	always_comb begin
		case (op)
			0: i = tagged Jmp tagged JmpU a;
			1: i = tagged Jmp tagged JmpC '{op, a};
			default: i = tagged Add '{d[4:0], a[4:0]};
		endcase
		pc = 0;
		case (i) matches
			tagged Jmp tagged JmpU .t : pc = t;
			tagged Jmp tagged JmpC '{.c, .t} : pc = t + 10'(c);
			tagged Add '{.x, .y} : pc = 10'(x) - 10'(y);
		endcase
		case (op)
			0: epc = a;
			1: epc = a + 1;
			default: epc = 10'(d[4:0]) - 10'(a[4:0]);
		endcase
	end
	assign ok = o == e && pc == epc;
endmodule

// structure patterns with member names: any order, omitted members
module tf_named(input logic [3:0] x, y, input logic s, output logic ok);
	typedef struct packed { bit [3:0] a, b; } ab;
	typedef union tagged { void N; ab S; } u;
	u v;
	ab w;
	logic [3:0] o, e, o2, e2, o3, e3;
	logic m1, m2, m3, m4;
	always_comb begin
		if (s) v = tagged S '{b: y, a: x}; else v = tagged N;
		o = 4'hf;
		case (v) matches
			tagged S '{b: 4'd3, a: 4'd5} : o = 4'h1;
			tagged S '{b: 0, a: .p} : o = p;
			tagged S '{a: 4'd7} : o = 4'h2;
			tagged S '{b: .q, a: .p} : o = p ^ q;
			tagged N : o = 4'h0;
		endcase
		if (!s) e = 0;
		else if (x == 5 && y == 3) e = 1;
		else if (y == 0) e = x;
		else if (x == 7) e = 2;
		else e = x ^ y;
	end
	assign w = '{b: y, a: x};
	always_comb begin
		o2 = 4'hf;
		case (w) matches
			'{b: 4'd3, a: 4'd5} : o2 = 4'h1;
			'{b: 0, a: .p} : o2 = p;
			'{b: 4'd9} : o2 = 4'h2;
			'{.p, .q} : o2 = p - q;
		endcase
		if (x == 5 && y == 3) e2 = 1;
		else if (y == 0) e2 = x;
		else if (y == 9) e2 = 2;
		else e2 = x - y;
	end
	assign m1 = w matches '{b: 4'd3, a: 4'd5};
	assign m2 = w matches '{a: 4'd5};
	assign m3 = v matches tagged S '{b: 4'd3};
	assign m4 = w matches '{4'd5, 4'd3};
	assign ok = o == e && o2 == e2 && m1 == (x == 5 && y == 3) && m2 == (x == 5) && m3 == (s && y == 3) && m4 == (x == 5 && y == 3);
endmodule

// continuous assignment of a tagged union value
module tf_cont(input logic [31:0] d, input logic [1:0] k, output logic ok);
	typedef union tagged { void Invalid; int Valid; } vint;
	typedef union tagged {
		bit [3:0] A;
		struct packed { bit [1:0] p, q; } B;
		vint C;
	} big;
	vint v1, v2;
	big b1, b2, b3;
	assign v1 = tagged Valid d;
	assign v2 = tagged Invalid;
	assign b1 = tagged B '{q: d[1:0], p: d[3:2]};
	assign b2 = tagged C tagged Valid (d);
	assign b3 = tagged A 4'(k);
	// layout: members from bit 0, the tag above the widest member (33 bits)
	assign ok = v1 == {1'b1, d} && v2 == 33'h0 &&
		b1 == {2'd1, 29'd0, d[3:2], d[1:0]} && b2 == {2'd2, 1'b1, d} && b3 == {2'd0, 29'd0, 2'b00, k};
endmodule

module tf_gen(input logic [7:0] d, output logic ok);
	typedef union tagged { void None; bit [7:0] Some; } opt;
	opt v [2];
	logic [1:0] okv;
	for (genvar g = 0; g < 2; g++) begin : G
		opt w;
		assign w = tagged Some (d + 8'(g));
		assign okv[g] = w == {1'b1, d + 8'(g)};
	end
	assign ok = &okv;
endmodule

// a declaration's initial value
module tf_init(output ok);
	typedef union tagged { bit [7:0] Some; void None; } opt;
	opt v1 = tagged Some 8'd7;
	opt v2 = tagged None;
	assign ok = v1 == {1'b0, 8'd7} && v2 == {1'b1, 8'd0};
endmodule
