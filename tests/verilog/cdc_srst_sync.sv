// cdc9 (2026-12-02): synchronous reset on synchronizer stages.  proc leaves
// $mux(S=srst, const, d) in front of each stage D; with a destination-domain
// or input select the stage is still a stage.  See cdc_srst_sync.ys.

// active-low srst, reset value 1, both stages: OK
module c9_low (input logic clk_a, input logic clk_b, input logic rst_b_n, input logic v_in,
               output logic y);
  logic v_a, p, q;
  always_ff @(posedge clk_a) v_a <= v_in;
  always_ff @(posedge clk_b)
    if (!rst_b_n) begin p <= 1'b1; q <= 1'b1; end
    else begin p <= v_a; q <= p; end
  assign y = q;
endmodule

// one wide srst mux over a 3-stage shift register (per-bit domains): OK
module c9_wide (input logic clk_a, input logic clk_b, input logic srst_b, input logic v_in,
                output logic y);
  logic v_a;
  logic [2:0] st;
  always_ff @(posedge clk_a) v_a <= v_in;
  always_ff @(posedge clk_b)
    if (srst_b) st <= 3'b000; else st <= {st[1:0], v_a};
  assign y = st[2];
endmodule

// stage 1 also feeds a real data mux: sync-fanout ERROR
module c9_fan (input logic clk_a, input logic clk_b, input logic srst_b, input logic alt_in,
               input logic v_in, output logic y, output logic z);
  logic v_a, alt_b, f1, f2, zz;
  always_ff @(posedge clk_a) v_a <= v_in;
  always_ff @(posedge clk_b) alt_b <= alt_in;
  always_ff @(posedge clk_b)
    if (srst_b) begin f1 <= 1'b0; f2 <= 1'b0; zz <= 1'b0; end
    else begin f1 <= v_a; f2 <= f1; zz <= alt_b ? f1 : f2; end
  assign y = f2;
  assign z = zz;
endmodule

// the "reset" is a clk_a flop: not looked through, ERROR
module c9_fsel (input logic clk_a, input logic clk_b, input logic kill_in, input logic v_in,
                output logic y);
  logic v_a, kill_a, r1, r2;
  always_ff @(posedge clk_a) begin v_a <= v_in; kill_a <= kill_in; end
  always_ff @(posedge clk_b)
    if (kill_a) begin r1 <= 1'b0; r2 <= 1'b0; end
    else begin r1 <= v_a; r2 <= r1; end
  assign y = r2;
endmodule

// Cummings Gray pair with srst on both sides and on the sync stages: gray-bus OK
module c9_gray (input logic clk_a, input logic clk_b, input logic srst_a, input logic srst_b,
                input logic inc, output logic [3:0] bin_b);
  logic [3:0] bin_a, g_a, g1, g2, nx;
  assign nx = bin_a + {3'b000, inc};
  always_ff @(posedge clk_a)
    if (srst_a) begin bin_a <= '0; g_a <= '0; end
    else begin bin_a <= nx; g_a <= nx ^ (nx >> 1); end
  always_ff @(posedge clk_b)
    if (srst_b) begin g1 <= '0; g2 <= '0; end
    else begin g1 <= g_a; g2 <= g1; end
  always_comb begin
    bin_b[3] = g2[3];
    for (int i = 2; i >= 0; i--) bin_b[i] = bin_b[i+1] ^ g2[i];
  end
endmodule

// same pair, G resets to 0001 but B to 0000: the step is not proved
module c9_grayrst (input logic clk_a, input logic clk_b, input logic srst_a, input logic srst_b,
                   input logic inc, output logic [3:0] bin_b);
  logic [3:0] bin_a, g_a, g1, g2, nx;
  assign nx = bin_a + {3'b000, inc};
  always_ff @(posedge clk_a)
    if (srst_a) begin bin_a <= '0; g_a <= 4'b0001; end
    else begin bin_a <= nx; g_a <= nx ^ (nx >> 1); end
  always_ff @(posedge clk_b)
    if (srst_b) begin g1 <= '0; g2 <= '0; end
    else begin g1 <= g_a; g2 <= g1; end
  always_comb begin
    bin_b[3] = g2[3];
    for (int i = 2; i >= 0; i--) bin_b[i] = bin_b[i+1] ^ g2[i];
  end
endmodule

// Gray-only pointer with an async reset and a one-sided synchronous flush:
// the flush mux is logic (multi-bit jump), not looked through
module c9_flush (input logic clk_a, input logic clk_b, input logic rst_n, input logic flush,
                 input logic inc, output logic [3:0] bin_b);
  function automatic logic [3:0] g2b(input logic [3:0] g);
    g2b[3] = g[3];
    for (int i = 2; i >= 0; i--) g2b[i] = g2b[i+1] ^ g[i];
  endfunction
  logic [3:0] g_a, g1, g2, bn;
  assign bn = g2b(g_a) + {3'b000, inc};
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) g_a <= '0;
    else if (flush) g_a <= '0;
    else g_a <= bn ^ (bn >> 1);
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin g1 <= '0; g2 <= '0; end
    else begin g1 <= g_a; g2 <= g1; end
  assign bin_b = g2b(g2);
endmodule
