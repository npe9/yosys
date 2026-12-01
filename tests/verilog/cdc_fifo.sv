// pins (fifo round): async FIFO, Cummings Gray pointers, depth 4, 2-bit data, one shared reset
module fp #(parameter OVW = 0, BIN = 0, RSTBAD = 0, FIRST = 0, STEP2 = 0, REQ = 0) (
  input  logic       clk_a, clk_b, rst_n,
  input  logic [1:0] din_a,
  input  logic       rd_req,
  output logic [1:0] dout_b,
  output logic       full_o
);
  logic [2:0] wbin_a, wgray_a, wbin_nx_a, wgray_nx_a, rq1_a, rq2_a;
  logic       full_a, we_a;
  logic [1:0] mem_a [4];
  logic [2:0] rbin_b, rgray_b, rbin_nx_b, rgray_nx_b, wq1_b, wq2_b;
  logic       empty_b, re_b, rreq_b;
  logic [1:0] rdata_b;
  assign we_a       = OVW ? 1'b1 : ~full_a;
  assign wbin_nx_a  = wbin_a + (STEP2 ? {1'b0, we_a, 1'b0} : {2'b00, we_a});
  assign wgray_nx_a = BIN ? wbin_nx_a : (wbin_nx_a >> 1) ^ wbin_nx_a;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) begin wbin_a <= 0; wgray_a <= RSTBAD ? 3'b001 : 3'b000; full_a <= 0; end
    else begin
      wbin_a <= wbin_nx_a; wgray_a <= wgray_nx_a;
      full_a <= (wgray_nx_a == {~rq2_a[2:1], rq2_a[0]});
    end
  always_ff @(posedge clk_a) if (we_a) mem_a[wbin_a[1:0]] <= din_a;
  always_ff @(posedge clk_a or negedge rst_n)
    if (!rst_n) begin rq1_a <= 0; rq2_a <= 0; end else begin rq1_a <= rgray_b; rq2_a <= rq1_a; end
  assign full_o = full_a;
  assign re_b       = rreq_b & ~empty_b;  // REQ: read gated by a registered request input
  assign rbin_nx_b  = rbin_b + {2'b00, re_b};
  assign rgray_nx_b = (rbin_nx_b >> 1) ^ rbin_nx_b;
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin wq1_b <= 0; wq2_b <= 0; end else begin wq1_b <= wgray_a; wq2_b <= wq1_b; end
  always_ff @(posedge clk_b or negedge rst_n)
    if (!rst_n) begin rbin_b <= 0; rgray_b <= 0; empty_b <= 1; rdata_b <= 0; rreq_b <= 0; end
    else begin
      rreq_b <= REQ ? rd_req : 1'b1;
      rbin_b <= rbin_nx_b; rgray_b <= rgray_nx_b; empty_b <= (rgray_nx_b == (FIRST ? wq1_b : wq2_b));
      if (re_b) rdata_b <= mem_a[rbin_b[1:0]];
    end
  assign dout_b = rdata_b;
endmodule
