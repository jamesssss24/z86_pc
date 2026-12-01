// PC memory clients onto z86's coherent port (z86/rtl/bus/bbl.sv).
// Arbitrates round-robin over the CPU's device-bus memory traffic (mem0),
// ISA DMA (mem1) and the 64-bit auxiliary window (ROM loading and packed VGA).
// z86's L2 lives in the CPU; the coherent port decides cacheability by the
// CPU's own memory types, so DMA and ROM loading see, and update, the L2.
// mem0 only carries what the CPU itself left uncached (above its cacheable
// limit, the BIOS reset alias).
module pc_memory (
    input  wire         aclk,
    input  wire         aresetn,
    input  wire         mem0_valid,
    input  wire         mem0_write,
    input  wire [31:0]  mem0_addr,
    input  wire [31:0]  mem0_din,
    input  wire  [3:0]  mem0_be,
    input  wire         mem0_line_read,
    output wire         mem0_ready,
    output wire [31:0]  mem0_dout,
    output wire         mem0_resp_valid,
    output wire [127:0] mem0_line_dout,
    output wire         mem0_line_resp_valid,
    input  wire         mem1_valid,
    input  wire         mem1_write,
    input  wire [31:0]  mem1_addr,
    input  wire [31:0]  mem1_din,
    input  wire  [3:0]  mem1_be,
    output wire         mem1_ready,
    output wire [31:0]  mem1_dout,
    output wire         mem1_resp_valid,
    // MiSTer DDRAM addresses count 64-bit words in the 0x3000_0000 window;
    // the prefix is stripped, so the CPU sees the same data at its address.
    input  wire         aux_rd,
    input  wire         aux_we,
    input  wire [28:0]  aux_addr,
    input  wire [63:0]  aux_din,
    input  wire  [7:0]  aux_be,
    output wire         aux_busy,
    output wire [63:0]  aux_dout,
    output wire         aux_dout_ready,
    output reg  [31:0]  request_count,
    output reg  [31:0]  stall_cycle_count,
    // z86's coherent port.
    input  wire         coherent_available,
    output wire         coherent_valid,
    input  wire         coherent_ready,
    output wire         coherent_write,
    output wire [31:0]  coherent_address,
    output wire  [2:0]  coherent_size,
    output wire [127:0] coherent_data,
    output wire [15:0]  coherent_mask,
    input  wire         coherent_response_valid,
    input  wire [127:0] coherent_response_data,
    input  wire         memory_idle
);
    reg [1:0] rr, selected, owner;
    reg [3:0] lane;
    reg line_q, write_q;
    reg selected_valid;
    wire [31:0] aux_guest = {aux_addr,3'b0}-32'h30000000;
    wire [31:0] selected_addr = selected==0 ? mem0_addr : selected==1 ? mem1_addr : aux_guest;
    wire selected_write = selected==0 ? mem0_write : selected==1 ? mem1_write : aux_we;
    wire [127:0] selected_data = selected==0 ? {4{mem0_din}} :
        selected==1 ? {4{mem1_din}} : {2{aux_din}};
    wire [15:0] selected_mask = selected==0 ? ({12'b0,mem0_be} << {mem0_addr[3:2],2'b0}) :
        selected==1 ? ({12'b0,mem1_be} << {mem1_addr[3:2],2'b0}) :
        (aux_addr[0] ? {aux_be,8'b0} : {8'b0,aux_be});
    // An aligned CPU line read is one 16-byte transfer; otherwise one beat
    // of the client's width (uncached AXI size; the L2 ignores it).
    wire selected_line = selected==0 && mem0_line_read && !mem0_write && mem0_addr[3:0]==0;
    wire [2:0] selected_size = selected==2 ? 3'd3 : selected_line ? 3'd4 : 3'd2;
    wire [31:0] selected_aligned = selected==2 ? {aux_guest[31:3],3'b0} :
        selected_line ? selected_addr : {selected_addr[31:2],2'b0};
    // Client selection: prioritize deadline-sensitive ISA DMA (mem1, e.g. SB16)
    // between complete transactions, then round-robin {mem0, aux}.
    always @* begin
        selected=0; selected_valid=0;
        if (mem1_valid) begin
            selected = 1;
            selected_valid = 1;
        end else if (rr[0]) begin
            if (aux_rd || aux_we) begin selected = 2; selected_valid = 1; end
            else if (mem0_valid)  begin selected = 0; selected_valid = 1; end
        end else begin
            if (mem0_valid)       begin selected = 0; selected_valid = 1; end
            else if (aux_rd || aux_we) begin selected = 2; selected_valid = 1; end
        end
    end
    assign coherent_valid = selected_valid;
    assign coherent_write = selected_write;
    assign coherent_address = selected_aligned;
    assign coherent_size = selected_size;
    assign coherent_data = selected_data;
    assign coherent_mask = selected_mask;
    wire accepted = selected_valid && coherent_ready;
    assign mem0_ready = accepted && selected==0;
    assign mem1_ready = accepted && selected==1;
    // The aux producer needs advance backpressure, even before asserting rd.
    assign aux_busy = !coherent_available || ((aux_rd || aux_we) && !(accepted && selected==2));
    assign mem0_dout = coherent_response_data[lane[3:2]*32+:32];
    assign mem1_dout = coherent_response_data[lane[3:2]*32+:32];
    assign aux_dout = coherent_response_data[lane[3]*64+:64];
    assign mem0_line_dout = coherent_response_data;
    assign mem0_resp_valid = coherent_response_valid && owner==0 && !write_q && !line_q;
    assign mem0_line_resp_valid = coherent_response_valid && owner==0 && !write_q && line_q;
    assign mem1_resp_valid = coherent_response_valid && owner==1 && !write_q;
    assign aux_dout_ready = coherent_response_valid && owner==2 && !write_q;
    // Response routing for the accepted request, and the platform counters.
    always @(posedge aclk) begin
        if (!aresetn) begin
            rr<=0; owner<=0; lane<=0; line_q<=0; write_q<=0;
            request_count<=0; stall_cycle_count<=0;
        end else begin
            if (accepted) begin
                rr<=selected==2 ? 0 : selected+1'b1;
                request_count<=request_count+1'b1;
                owner<=selected; lane<=selected_addr[3:0];
                line_q<=selected_line;
                write_q<=selected_write;
            end
            if (!memory_idle) stall_cycle_count<=stall_cycle_count+1'b1;
        end
    end
`ifndef SYNTHESIS
    // Simulation trace (+pc_memory_trace): client requests and answers.
    bit trace;
    initial trace = $test$plusargs("pc_memory_trace");
    always @(posedge aclk) if (trace && aresetn) begin
        if (selected_valid) $display("%0t pc_memory sel %0d %s %h ready %0d avail %0d", $time, selected,
                                     selected_write ? "W" : "R", selected_aligned, coherent_ready, coherent_available);
        if (coherent_response_valid) $display("%0t pc_memory answer owner %0d", $time, owner);
    end
`endif
endmodule
