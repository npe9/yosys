// A read of a memory in an initial block sees the writes before it, and not
// the ones after it (IEEE 1800-2017 10.4.1, 10.4.2). Every memory here stays
// a memory: it has more than 1024 entries, or it is small and only written
// in initial blocks or declarations. Each bit of ok is one check.
module mem_init_read_order(output [24:0] ok);
  // blocking write after the read
  logic [7:0] m1 [0:2047]; logic [7:0] a1, b1, c1;
  initial begin m1[5] = 8'h11; a1 = m1[5]; m1[5] = 8'h22; b1 = m1[5]; m1[5] = 8'h33; end
  assign ok[0] = a1 == 8'h11 && b1 == 8'h22;
  always_comb c1 = m1[5];
  assign ok[1] = c1 == 8'h33;

  // small memory, default path: the declaration's value is read
  logic [7:0] m2 [0:3] = '{1, 2, 3, 4}; logic [7:0] a2;
  initial begin a2 = m2[1]; m2[1] = 8'h22; end
  assign ok[2] = a2 == 2;
  assign ok[3] = m2[1] == 8'h22 && m2[2] == 3;

  // the same in a generate scope
  for (genvar g = 0; g < 1; g++) begin : G
    logic [7:0] m [0:3] = '{5, 6, 7, 8}; logic [7:0] a;
    initial begin a = m[g+1]; m[g+1] = 8'h44; end
  end
  assign ok[4] = G[0].a == 6 && G[0].m[1] == 8'h44;

  // unrolled loop: each iteration reads the word the one before wrote
  logic [7:0] m3 [0:2047]; logic [7:0] a3;
  initial begin m3[0] = 1; for (int i = 1; i < 4; i++) begin a3 = m3[0]; m3[0] = i + 8; end end
  assign ok[5] = a3 == 10;
  assign ok[6] = m3[0] == 11;

  // the index is a variable
  logic [7:0] m4 [0:2047]; logic [7:0] a4; int k4;
  initial begin k4 = 1; m4[1] = 1; a4 = m4[k4]; m4[k4] = 2; k4 = 7; end
  assign ok[7] = a4 == 1;

  // the read is in a function, the writes in a task
  logic [7:0] m5 [0:2047]; logic [7:0] a5;
  function automatic [7:0] rd(input int i); rd = m5[i]; endfunction
  task automatic wr(input int i, input [7:0] d); m5[i] = d; endtask
  initial begin wr(5, 8'h11); a5 = rd(5); wr(5, 8'h22); end
  assign ok[8] = a5 == 8'h11;

  // a nonblocking write takes effect after the whole block
  logic [7:0] m6 [0:2047]; logic [7:0] a6, b6;
  initial begin m6[5] = 8'h11; a6 = m6[5]; m6[5] <= 8'h22; b6 = m6[5]; m6[6] <= 8'h31; m6[6] = 8'h32; end
  assign ok[9] = a6 == 8'h11;
  assign ok[10] = b6 == 8'h11;
  assign ok[11] = m6[5] == 8'h22;
  assign ok[12] = m6[6] == 8'h31;

  // the read is a condition
  logic [7:0] m7 [0:2047]; logic [7:0] a7;
  initial begin m7[1] = 1; if (m7[1] == 1) a7 = 5; else a7 = 6; m7[1] = 2; end
  assign ok[13] = a7 == 5;

  // a write in a branch, before and after the read
  logic [7:0] m8 [0:2047]; logic [7:0] a8; int k8;
  initial begin k8 = 3; m8[1] = 1; if (k8 == 4) m8[1] = 2; a8 = m8[1]; if (k8 == 3) m8[1] = 4; end
  assign ok[14] = a8 == 1;
  assign ok[15] = m8[1] == 4;

  // part of a word
  logic [7:0] m9 [0:2047]; logic [7:0] a9, b9;
  initial begin m9[1] = 8'h12; a9 = m9[1][3:0]; m9[1][3:0] = 4'h5; b9 = m9[1]; m9[1][7:4] = 4'h6; end
  assign ok[16] = a9 == 2;
  assign ok[17] = b9 == 8'h15;

  // $readmemh before the read, and after it
  logic [7:0] ma [0:2047]; logic [7:0] aa;
  initial begin $readmemh("mem_init_read_order.hex", ma, 0, 3); aa = ma[1]; ma[1] = 8'h77; end
  assign ok[18] = aa == 8'h44;
  assign ok[19] = ma[1] == 8'h77 && ma[2] == 8'h55;
  logic [7:0] mb [0:2047]; logic [7:0] ab;
  initial begin mb[1] = 8'h11; ab = mb[1]; $readmemh("mem_init_read_order.hex", mb, 0, 3); end
  assign ok[20] = ab == 8'h11;
  assign ok[21] = mb[1] == 8'h44;

  // a range below 0, and a slice of words
  logic signed [7:0] mc [-2:2000]; logic [7:0] ac;
  initial begin mc[-1] = 8'h11; ac = mc[-1]; mc[-1] = 8'h22; end
  assign ok[22] = ac == 8'h11;
  logic [7:0] md [0:2047]; logic [7:0] ad [0:1];
  initial begin md[2] = 1; md[3] = 2; ad[0:1] = md[2:3]; md[3] = 9; end
  assign ok[23] = ad[0] == 1 && ad[1] == 2;

  // neighbours that need no copy: nothing overwrites the word that is read
  logic [7:0] me [0:2047]; logic [7:0] ae;
  initial begin me[1] = 8'h12; me[1] = 8'h13; ae = me[1]; me[2] = 8'h14; end
  assign ok[24] = ae == 8'h13;
endmodule
