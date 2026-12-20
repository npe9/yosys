// The value a read in an initial block has (IEEE 1800-2017 4.6, 6.8, 10.4.1):
// the one the variable has at that point of the block, not the last one.
module initial_read_order(output [23:0] ok);
  typedef struct packed {logic [3:0] a; logic [3:0] b;} st;
  // a declaration's value, read before the block's first write
  logic [7:0] x0 = 2, r0;  initial begin r0 = x0; x0 = 8'h22; end
  assign ok[0] = r0 == 2 && x0 == 8'h22;
  // a 2-state variable without an initializer starts at 0
  bit [7:0] x1; logic [7:0] r1;  initial begin r1 = x1; x1 = 8'h22; end
  assign ok[1] = r1 == 0 && x1 == 8'h22;
  // the block reads what it writes
  logic [7:0] x2 = 2;  initial x2 = x2 + 1;
  assign ok[2] = x2 == 3;
  int s3;  initial for (int i = 1; i < 5; i++) s3 = s3 + i;
  assign ok[3] = s3 == 10;
  // a branch not taken keeps the value
  logic [7:0] x4 = 2;  initial if (x4 == 3) x4 = 4;
  assign ok[4] = x4 == 2;
  // part selects and struct members
  logic [7:0] x5 = 8'h12, r5;  initial begin r5 = x5; x5[3:0] = 5; end
  assign ok[5] = r5 == 8'h12 && x5 == 8'h15;
  st s6 = '{a: 1, b: 2}; logic [7:0] r6;  initial begin s6.b = 6; r6 = s6; s6.a = 7; end
  assign ok[6] = r6 == 8'h16 && s6 == 8'h76;
  // a nonblocking write takes effect after the read
  logic [7:0] x7 = 2, r7;  initial begin x7 <= 8'h22; r7 = x7; end
  assign ok[7] = r7 == 2 && x7 == 8'h22;
  // functions and tasks
  int s8 = 3, r8;  function int f(); return s8 + 1; endfunction
  initial begin r8 = f(); s8 = 9; end
  assign ok[8] = r8 == 4 && s8 == 9;
  int s9 = 3, r9;  task w; s9 = s9 + 1; endtask
  initial begin w; w; r9 = s9; s9 = 0; end
  assign ok[9] = r9 == 5 && s9 == 0;
  // a declaration reads another variable before any initial block runs
  int x10 = 1, y10 = x10 + 1;  initial x10 = 5;
  assign ok[10] = x10 == 5 && y10 == 2;
  int x11; int y11 = x11;  initial x11 = 5;
  assign ok[11] = x11 == 5 && y11 == 0;
  // the data of a write to a memory
  logic [7:0] x12 = 2; logic [7:0] m12 [0:2047];  initial begin m12[1] = x12; x12 = 4; end
  assign ok[12] = m12[1] == 2 && x12 == 4;
  // memories that become registers
  (* mem2reg *) logic [7:0] m13 [0:3] = '{1, 2, 3, 4}; logic [7:0] r13;
  initial begin r13 = m13[1]; m13[1] = 8'h22; end
  assign ok[13] = r13 == 2 && m13[1] == 8'h22 && m13[2] == 3;
  (* mem2reg *) bit [7:0] m14 [0:3]; logic [7:0] r14;
  initial begin r14 = m14[1]; m14[1] = 8'h22; end
  assign ok[14] = r14 == 0 && m14[1] == 8'h22;
  (* mem2reg *) logic [7:0] m15 [0:3] = '{1, 2, 3, 4}; logic [7:0] r15; int k15;
  initial begin k15 = 1; r15 = m15[k15]; m15[k15] = 8'h22; end
  assign ok[15] = r15 == 2 && m15[1] == 8'h22;
  // $readmemh keeps its place among the writes (words 33 44 55 66)
  (* mem2reg *) logic [7:0] m16 [0:3];
  initial begin $readmemh("mem_init_read_order.hex", m16); m16[1] = 8'h22; end
  assign ok[16] = m16[0] == 8'h33 && m16[1] == 8'h22;
  (* mem2reg *) logic [7:0] m17 [0:3]; logic [7:0] r17;
  initial begin m17[1] = 8'h11; r17 = m17[1]; $readmemh("mem_init_read_order.hex", m17); end
  assign ok[17] = r17 == 8'h11 && m17[1] == 8'h44;
  (* mem2reg *) logic [7:0] m18 [0:3]; logic [7:0] r18;
  initial begin $readmemh("mem_init_read_order.hex", m18); r18 = m18[1]; m18[1] = 8'h22; end
  assign ok[18] = r18 == 8'h44 && m18[1] == 8'h22;
  // generate scopes
  if (1) begin : g
    logic [7:0] x = 2, r;  initial begin r = x; x = 8'h22; end
    assign ok[19] = r == 2 && x == 8'h22;
  end
  // a condition on the value before the write
  logic [7:0] x20 = 2, r20;  initial begin if (x20 == 2) r20 = 5; else r20 = 6; x20 = 3; end
  assign ok[20] = r20 == 5 && x20 == 3;
  // another block wrote the variable, this one does not change it
  int x21; bit k21 = 0; initial x21 = 2; initial if (k21) x21 = 3;
  assign ok[21] = x21 == 2;
  (* mem2reg *) logic [7:0] m22 [0:3] = '{1, 2, 3, 4}; logic [7:0] r22;
  initial begin r22 = m22[1]; m22[1][7:4] = 5; end
  assign ok[22] = r22 == 2 && m22[1] == 8'h52;
  bit [7:0] x23; logic [7:0] r23;  initial begin x23 = 7; r23 = x23; x23 = x23 + r23; end
  assign ok[23] = r23 == 7 && x23 == 14;
endmodule
