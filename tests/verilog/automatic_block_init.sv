// Every bit of ok is one check; Verilator agrees with the values.
module automatic_block_init(input clk, input [7:0] i, output [13:0] ok);
	typedef struct packed {logic [3:0] h, l;} s_t;
	typedef struct {bit [7:0] h; bit [7:0] l;} u_t;
	typedef enum logic [7:0] {E4 = 4, E5 = 5} e_t;
	function automatic [7:0] inc(input [7:0] x); return x + 1; endfunction

	// initial blocks: one value, a list, a struct, an enum, an array, in a loop
	bit [7:0] a0, a1, a2, a3, a4, a5, b;
	initial begin automatic bit [7:0] j = 1; a0 = j; end
	initial begin b = 5; begin automatic bit [7:0] j = b, k = j + 1; a1 = k; end end
	initial begin automatic s_t j = '{1, 2}; a2 = j; end
	initial begin : named automatic e_t j = E5; a3 = j; end
	initial begin automatic bit [7:0] j[2] = '{3, 4}; a4 = j[1]; end
	initial for (int n = 0; n < 4; n++) begin automatic int j = n; j = j + 1; a5 = a5 + j; end
	assign ok[5:0] = {a5 == 10, a4 == 4, a3 == 5, a2 == 8'h12, a1 == 6, a0 == 1};

	// combinational logic: the value of each evaluation
	logic [7:0] c0, c1, c2, c3;
	always_comb begin automatic logic [7:0] j = i; j = j + 1; c0 = j; end
	always_comb if (i[0]) begin automatic bit [7:0] j = i; c1 = j + 2; end
		else begin automatic bit [7:0] j = 5; c1 = j; end
	always_comb begin automatic u_t j = '{h: i, l: 2}; c2 = j.h + j.l; end
	always_comb begin
		c3 = 0;
		for (int n = 0; n < 4; n++) begin automatic bit s = i[n]; if (s) break; c3 = c3 + 1; end
	end
	assign ok[9:6] = {c3 == (i[0] ? 0 : i[1] ? 1 : i[2] ? 2 : i[3] ? 3 : 4), c2 == 8'(i + 2),
			c1 == (i[0] ? 8'(i + 2) : 8'd5), c0 == 8'(i + 1)};

	// registers: initialized again at each clock edge
	bit [7:0] r0 = 0, r1 = 1, p1 = 0;
	bit q1 = 0, q2 = 0;
	always_ff @(posedge clk) begin automatic bit [7:0] j = 7; j = j + 1; r0 <= j; end
	always_ff @(posedge clk) begin automatic bit [7:0] j = inc(i), k = inc(j); r1 <= k; end
	always_ff @(posedge clk) begin p1 <= i; q1 <= 1; q2 <= q1; end
	// a static one is initialized once
	bit [7:0] t0 = 0;
	always @(posedge clk) begin static bit [7:0] j = 1; t0 <= j; j = 2; end
	assign ok[10] = r0 == 0 || r0 == 8;
	assign ok[11] = q1 == 0 || r1 == 8'(p1 + 2);
	assign ok[12] = t0 == (q2 ? 2 : q1 ? 1 : 0);
	// the variable of the block hides the one of the module
	bit [7:0] j = 9, h0;
	always_comb begin automatic bit [7:0] j = i; h0 = j; end
	assign ok[13] = h0 == i && j == 9;
endmodule
