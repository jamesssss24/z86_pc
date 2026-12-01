// Simulation only: the KV260/ZCU104 memory path for z86_pc_sim's Z86_WB_SIM
// slot. z86 owns the L2 (z86/rtl/bus/bbl.sv): the CPU's AXI4 master reaches
// an AXI DDR latency model here, whose data the host serves through
// kv260_memory_read/write (sim/guest_memory.cpp), and the PC's memory clients
// reach the CPU's coherent port through pc_memory. The DDR delay is
// configurable and reads are pipelined; the model takes one write burst at a
// time and throttles AXI handshakes to three of every four clocks.
module z86_wb_sim_memory(
input wire  aclk,
input wire  aresetn,
input wire [39:0] memory_base,
input wire  cache_invalidate,
output wire  cache_ready,
input wire  mem0_valid,
input wire  mem0_write,
input wire [31:0] mem0_addr,
input wire [31:0] mem0_din,
input wire [3:0] mem0_be,
input wire  mem0_line_read,
output wire  mem0_ready,
output wire [31:0] mem0_dout,
output wire  mem0_resp_valid,
output wire [127:0] mem0_line_dout,
output wire  mem0_line_resp_valid,
input wire  mem1_valid,
input wire  mem1_write,
input wire [31:0] mem1_addr,
input wire [31:0] mem1_din,
input wire [3:0] mem1_be,
output wire  mem1_ready,
output wire [31:0] mem1_dout,
output wire  mem1_resp_valid,
input wire  aux_rd,
input wire  aux_we,
input wire [28:0] aux_addr,
input wire [63:0] aux_din,
input wire [7:0] aux_be,
output wire  aux_busy,
output wire [63:0] aux_dout,
output wire  aux_dout_ready,
output wire [31:0] request_count,
output wire [31:0] stall_cycle_count,
// z86's bus cluster (directions seen from this block).
output wire  z86_memory_reset_n,
output wire [39:0] z86_memory_base,
output wire  z86_cache_invalidate,
input wire  z86_cache_ready,
input wire  z86_memory_idle,
input wire  z86_coherent_available,
output wire  z86_coherent_valid,
input wire  z86_coherent_ready,
output wire  z86_coherent_write,
output wire [31:0] z86_coherent_address,
output wire [2:0] z86_coherent_size,
output wire [127:0] z86_coherent_data,
output wire [15:0] z86_coherent_mask,
input wire  z86_coherent_response_valid,
input wire [127:0] z86_coherent_response_data,
input wire [31:0] z86_l2_hits,
input wire [31:0] z86_l2_misses,
input wire [31:0] z86_l2_fill_beats,
input wire [31:0] z86_l2_read_beats,
input wire [31:0] z86_l2_errors,
input wire [23:0] z86_bus_debug,
input wire [0:0] z86_m_axi_awid,
input wire [39:0] z86_m_axi_awaddr,
input wire [7:0] z86_m_axi_awlen,
input wire [2:0] z86_m_axi_awsize,
input wire [1:0] z86_m_axi_awburst,
input wire  z86_m_axi_awlock,
input wire [3:0] z86_m_axi_awcache,
input wire [2:0] z86_m_axi_awprot,
input wire [3:0] z86_m_axi_awqos,
input wire  z86_m_axi_awvalid,
output wire z86_m_axi_awready,
input wire [127:0] z86_m_axi_wdata,
input wire [15:0] z86_m_axi_wstrb,
input wire  z86_m_axi_wlast,
input wire  z86_m_axi_wvalid,
output wire z86_m_axi_wready,
output reg [0:0] z86_m_axi_bid=0,
output reg [1:0] z86_m_axi_bresp=0,
output reg  z86_m_axi_bvalid=0,
input wire  z86_m_axi_bready,
input wire [0:0] z86_m_axi_arid,
input wire [39:0] z86_m_axi_araddr,
input wire [7:0] z86_m_axi_arlen,
input wire [2:0] z86_m_axi_arsize,
input wire [1:0] z86_m_axi_arburst,
input wire  z86_m_axi_arlock,
input wire [3:0] z86_m_axi_arcache,
input wire [2:0] z86_m_axi_arprot,
input wire [3:0] z86_m_axi_arqos,
input wire  z86_m_axi_arvalid,
output wire z86_m_axi_arready,
output reg [0:0] z86_m_axi_rid=0,
output reg [127:0] z86_m_axi_rdata=0,
output reg [1:0] z86_m_axi_rresp=0,
output reg  z86_m_axi_rlast=0,
output reg  z86_m_axi_rvalid=0,
input wire  z86_m_axi_rready
);
assign z86_memory_reset_n = aresetn;
assign z86_memory_base = memory_base;
assign z86_cache_invalidate = cache_invalidate;
assign cache_ready = z86_cache_ready;
pc_memory bridge(
    .aclk, .aresetn,
    .mem0_valid, .mem0_write, .mem0_addr, .mem0_din, .mem0_be, .mem0_line_read,
    .mem0_ready, .mem0_dout, .mem0_resp_valid, .mem0_line_dout, .mem0_line_resp_valid,
    .mem1_valid, .mem1_write, .mem1_addr, .mem1_din, .mem1_be,
    .mem1_ready, .mem1_dout, .mem1_resp_valid,
    .aux_rd, .aux_we, .aux_addr, .aux_din, .aux_be, .aux_busy, .aux_dout, .aux_dout_ready,
    .request_count, .stall_cycle_count,
    .coherent_available(z86_coherent_available), .coherent_valid(z86_coherent_valid),
    .coherent_ready(z86_coherent_ready), .coherent_write(z86_coherent_write),
    .coherent_address(z86_coherent_address), .coherent_size(z86_coherent_size),
    .coherent_data(z86_coherent_data), .coherent_mask(z86_coherent_mask),
    .coherent_response_valid(z86_coherent_response_valid),
    .coherent_response_data(z86_coherent_response_data),
    .memory_idle(z86_memory_idle)
);
import "DPI-C" function int unsigned kv260_memory_read(input int unsigned address);
import "DPI-C" function void kv260_memory_write(input int unsigned address,input int unsigned data,input int unsigned mask);
integer cycle=0,wr_count=0,wr_index=0,b_delay=0,rd_index=0;
// The board's DDR takes about 25 PL0 clocks per request: 24 here plus the
// AXI handshake. +kv260_ddr_delay=N overrides it, and +kv260_ddr_jitter=SEED
// enables deterministic per-request latency/handshake jitter for cosim triage.
integer ddr_delay=24;
integer unsigned ddr_jitter_seed=0;
integer ddr_jitter_max=31;
reg [31:0] jitter_lfsr=32'h1;
initial begin
    void'($value$plusargs("kv260_ddr_delay=%d", ddr_delay));
    void'($value$plusargs("kv260_ddr_jitter=%d", ddr_jitter_seed));
    void'($value$plusargs("kv260_ddr_jitter_max=%d", ddr_jitter_max));
    if (ddr_jitter_seed != 0) jitter_lfsr = ddr_jitter_seed;
end
function automatic [31:0] next_jitter(input [31:0] s);
    reg [31:0] x;
    x = s;
    x = x ^ (x << 13);
    x = x ^ (x >> 17);
    x = x ^ (x << 5);
    return (x == 32'd0) ? 32'h1 : x;
endfunction
reg [31:0] rd_addr_q[8];
reg [3:0] rd_len_q[8];
integer rd_ready_q[8];
reg [2:0] rd_head=0,rd_tail=0;
reg [3:0] rd_count=0;
reg [31:0] wr_addr;
wire ar_stall = (ddr_jitter_seed != 0) ? (jitter_lfsr[1:0] == 2'b01) : (cycle%4==1);
wire aw_stall = (ddr_jitter_seed != 0) ? (jitter_lfsr[3:2] == 2'b10) : (cycle%4==2);
wire w_stall  = (ddr_jitter_seed != 0) ? (jitter_lfsr[5:4] == 2'b11) : (cycle%4==3);
assign z86_m_axi_arready=rd_count!=8 && !ar_stall;
assign z86_m_axi_awready=wr_count==0 && !z86_m_axi_bvalid && b_delay==0 && !aw_stall;
assign z86_m_axi_wready=wr_count!=0 && !w_stall;
// Simulation trace (+pc_memory_trace): AXI handshakes.
bit axi_trace;
initial axi_trace=$test$plusargs("pc_memory_trace");
always @(posedge aclk) if(axi_trace && aresetn) begin
    if(z86_m_axi_arvalid && z86_m_axi_arready) $display("%0d AXI AR %h len %0d",cycle,z86_m_axi_araddr,z86_m_axi_arlen);
    if(z86_m_axi_rvalid && z86_m_axi_rready) $display("%0d AXI R last %0d",cycle,z86_m_axi_rlast);
    if(z86_m_axi_awvalid && z86_m_axi_awready) $display("%0d AXI AW %h",cycle,z86_m_axi_awaddr);
    if(z86_m_axi_wvalid && z86_m_axi_wready) $display("%0d AXI W last %0d",cycle,z86_m_axi_wlast);
    if(z86_m_axi_bvalid && z86_m_axi_bready) $display("%0d AXI B",cycle);
end
always @(posedge aclk) begin
    cycle<=cycle+1;
    if (ddr_jitter_seed != 0) jitter_lfsr <= next_jitter(jitter_lfsr);
    if(!aresetn) begin
        rd_head<=0; rd_tail<=0; rd_count<=0; rd_index<=0;
        wr_count<=0; wr_index<=0; b_delay<=0; z86_m_axi_rvalid<=0; z86_m_axi_bvalid<=0;
    end else begin
        reg [3:0] count;
        integer rd_eff_delay, wr_eff_delay;
        rd_eff_delay = ddr_delay + ((ddr_jitter_seed != 0 && ddr_jitter_max > 0) ? int'(jitter_lfsr[15:8] % (ddr_jitter_max + 1)) : 0);
        wr_eff_delay = ddr_delay + ((ddr_jitter_seed != 0 && ddr_jitter_max > 0) ? int'(jitter_lfsr[23:16] % (ddr_jitter_max + 1)) : 0);
        if (rd_eff_delay < 1) rd_eff_delay = 1;
        if (wr_eff_delay < 1) wr_eff_delay = 1;
        count=rd_count;
        if(z86_m_axi_arvalid && z86_m_axi_arready) begin
            rd_addr_q[rd_tail]<={z86_m_axi_araddr[31:4],4'b0};
            rd_len_q[rd_tail]<=4'(z86_m_axi_arlen);
            rd_ready_q[rd_tail]<=cycle+rd_eff_delay;
            rd_tail<=rd_tail+1'b1;
            count=count+1'b1;
        end
        if(z86_m_axi_rvalid && z86_m_axi_rready) begin
            z86_m_axi_rvalid<=0;
            if(rd_index==int'(rd_len_q[rd_head])) begin
                rd_index<=0; rd_head<=rd_head+1'b1; count=count-1'b1;
            end else rd_index<=rd_index+1;
        end else if(rd_count!=0 && cycle>=rd_ready_q[rd_head] && !z86_m_axi_rvalid) begin
            z86_m_axi_rvalid<=1; z86_m_axi_rlast<=rd_index==int'(rd_len_q[rd_head]);
            for(integer w=0;w<4;w++)
                z86_m_axi_rdata[w*32+:32]<=kv260_memory_read(rd_addr_q[rd_head]+rd_index*16+w*4);
        end
        rd_count<=count;
        if(z86_m_axi_awvalid && z86_m_axi_awready) begin
            wr_count<=int'(z86_m_axi_awlen)+1; wr_addr<={z86_m_axi_awaddr[31:4],4'b0}; wr_index<=0;
        end
        if(z86_m_axi_wvalid && z86_m_axi_wready) begin
            for(integer w=0;w<4;w++)
                kv260_memory_write(wr_addr+wr_index*16+w*4,z86_m_axi_wdata[w*32+:32],{28'b0,z86_m_axi_wstrb[w*4+:4]});
            assert(z86_m_axi_wlast==(wr_count==1)) else $fatal(1,"DDR model burst mismatch");
            wr_count<=wr_count-1; wr_index<=wr_index+1;
            if(wr_count==1) b_delay<=wr_eff_delay;
        end
        if(b_delay!=0) begin
            b_delay<=b_delay-1;
            if(b_delay==1) z86_m_axi_bvalid<=1;
        end
        if(z86_m_axi_bvalid && z86_m_axi_bready) z86_m_axi_bvalid<=0;
    end
end
endmodule
