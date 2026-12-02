// cdc10 (2026-12-02): an asynchronous reset launched by a flop of another
// clock domain, with no reset synchronizer in the destination domain, is
// ERROR reset-unsync-foreign; a raw input-port reset stays WARNING
// reset-cdc.  Domains are judged per bit: an own-domain reset bit sliced
// out of a wide cell whose other bit is foreign gets no reset finding.
// See cdc_reset_foreign.ys.

// clk_x-launched clear, active low through logic with a port: ERROR
module rf_foreign (input logic clk_x, input logic clk_y, input logic por_n,
                   input logic clr, input logic [2:0] d, output logic [2:0] q);
  logic clr_x, rn;
  always_ff @(posedge clk_x) clr_x <= clr;
  assign rn = por_n & ~clr_x;
  always_ff @(posedge clk_y or negedge rn)
    if (!rn) q <= '0; else q <= d;
endmodule

// raw port reset: WARNING reset-cdc only
module rf_port (input logic clk_y, input logic rst_n, input logic [2:0] d,
                output logic [2:0] q);
  always_ff @(posedge clk_y or negedge rst_n)
    if (!rst_n) q <= '0; else q <= d;
endmodule

// own-domain reset bit from a 2-bit inverter that also carries a clk_x bit
module rf_wide (input logic clk_x, input logic clk_y, input logic gx, input logic gy,
                input logic [2:0] d, output logic [2:0] q, output logic zx);
  logic kx, ky;
  logic [1:0] nk;
  always_ff @(posedge clk_x) kx <= gx;
  always_ff @(posedge clk_y) ky <= gy;
  assign nk = ~{kx, ky};
  assign zx = nk[1];
  always_ff @(posedge clk_y or negedge nk[0])
    if (!nk[0]) q <= '0; else q <= d;
endmodule
