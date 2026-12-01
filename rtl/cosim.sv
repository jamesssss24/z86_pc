// Simulation-only co-simulation taps (sim/cosim_host.cpp): z86's external bus,
// its architectural records and the platform's DMA writes, passed to the 86Box
// reference host by DPI. Enabled by +cosim; otherwise no DPI call is made.
//
// z86 is checked at retirement, not at issue: retirement is in
// order and precise, so the host steps the reference once per retired
// instruction (or delivered event) and compares GPRs, EFLAGS and the next
// CS:EIP exactly. Writes leave after retirement (senior stores) and are
// matched against the reference's in program order. With the L1/L2 caches a
// write is observed where the D-cache hands it to the EBL (write-through to
// the L2, or the device bus), not on the device bus pins, which carry only
// uncached traffic; reads, I/O and INTA are still observed there.
package z86_pc_cosim_dpi;
    import "DPI-C" function void pc_cosim_reset(input bit running);
    import "DPI-C" function void pc_cosim_a20(input bit enable);
    // A bus transfer accepted on this edge; data is the write data.
    import "DPI-C" function void pc_cosim_accept(input int unsigned address, input int unsigned be,
        input bit write, input bit io, input bit inta, input int unsigned data);
    // The response to the outstanding read.
    import "DPI-C" function void pc_cosim_response(input int unsigned data);
    import "DPI-C" function void pc_cosim_dma(input int unsigned address, input int unsigned be,
        input int unsigned data);
    // Page-miss handler A/D update write (adopted by 86Box reference via cosim_walker_write).
    import "DPI-C" function void pc_cosim_walker(input int unsigned address, input int unsigned be,
        input int unsigned data);
    // kind: 0 retire, 1 event (exception or hardware interrupt), 2 REP element
    // checkpoint, 3 software interrupt (INT n retires when its delivery
    // publishes). The state is after the record: GPRs EAX..EDI, EFLAGS, CS
    // and the next EIP.
    import "DPI-C" function void pc_cosim_record(input int kind, input int unsigned pc,
        input int unsigned next, input int unsigned vector, input int unsigned more,
        input int unsigned flags, input int unsigned cs,
        input int unsigned eax, input int unsigned ecx, input int unsigned edx, input int unsigned ebx,
        input int unsigned esp, input int unsigned ebp, input int unsigned esi, input int unsigned edi);
    import "DPI-C" function void pc_cosim_fault(input int unsigned cs, input int unsigned eip,
        input int unsigned vector);
endpackage

module z86_pc_cosim (
    input logic clk, reset_n, valid, ready, write, io, inta, resp_valid, a20_enable,
    input logic [31:2] addr,
    input logic [3:0] be,
    input logic [31:0] dout, din,
    input logic retire_valid, retire_valid1, retire_valid2, event_delivered, checkpoint_valid, checkpoint_continue,
    input logic [7:0] event_vector, fault_vector,
    input logic faulted,
    input logic [31:0] retire_pc, retire_next, retire_pc1, retire_next1, retire_pc2, retire_next2,
    input logic [31:0] eflags, prefix_flags, prefix1_flags, dbg_EIP,
    input logic [31:0] gpr[8], prefix_gpr[8], prefix1_gpr[8],
    input logic [15:0] segments[6],
    // z86.sv's ordered CPU write trace, EBL channels, and bus/DCU idleness.
    input logic [1:0] cpu_write_valid,
    input logic [31:0] cpu_write_addr[2], cpu_write_data[2],
    input logic [3:0] cpu_write_be[2],
    input logic cpu_write_io,
    input logic cpu_write_walker,
    input logic [1:0] bus_req_valid,
    input logic d_outbound_empty, d_dirty_empty, bus_idle, bbl_idle
);
    import z86_pc_cosim_dpi::*;
    bit enabled, was_running, reported_fault, previous_a20, read_outstanding;
    // Clocks since the CPU last presented a bus request, had a read
    // outstanding or had memory traffic in its bus cluster: a portable
    // snapshot needs no transfer in flight, including an executed OUT whose
    // instruction has not retired yet and a write still on its way to the L2.
    int unsigned quiet_cycles;
    export "DPI-C" function pc_cosim_bus_quiet;
    function int unsigned pc_cosim_bus_quiet();
        return quiet_cycles;
    endfunction
    initial begin
        enabled = $test$plusargs("cosim");
        was_running = 0;
        reported_fault = 0;
        previous_a20 = 1;
        read_outstanding = 0;
        quiet_cycles = 0;
    end

    // External bus, sampled at the accepting edge as observe.sv does: write
    // data and accepted reads, then the read response.
    always @(posedge clk) if (enabled) begin
        if (reset_n != was_running) pc_cosim_reset(reset_n);
        was_running = reset_n;
        if (reset_n) begin
            if (a20_enable != previous_a20) pc_cosim_a20(a20_enable);
            previous_a20 = a20_enable;
            if (cpu_write_valid[0] && !cpu_write_io) begin
                if (cpu_write_walker)
                    pc_cosim_walker(cpu_write_addr[0], cpu_write_be[0], cpu_write_data[0]);
                else
                    pc_cosim_accept(cpu_write_addr[0], cpu_write_be[0], 1, 0, 0, cpu_write_data[0]);
            end
            if (cpu_write_valid[1] && !cpu_write_io)
                pc_cosim_accept(cpu_write_addr[1], cpu_write_be[1], 1, 0, 0, cpu_write_data[1]);
            if (valid && ready && (!write || io)) pc_cosim_accept({addr, 2'b0}, be, write, io, inta, dout);
            if (resp_valid) pc_cosim_response(din);
            if (valid && ready && !write) read_outstanding = 1;
            if (resp_valid) read_outstanding = 0;
            quiet_cycles = (valid || read_outstanding || |bus_req_valid || !d_outbound_empty || !bus_idle || !bbl_idle) ?
                           0 : quiet_cycles + 1;
        end else begin
            reported_fault = 0;
            read_outstanding = 0;
            quiet_cycles = 0;
        end
    end

    // Architectural records, sampled where observe.sv's trace samples them.
    // Lane 0 sees the RRF's intermediate state when lane 1 retires as well.
    always @(negedge clk) if (enabled && reset_n) begin
        // ip_calculation.sv: an event microprogram's publication retires the
        // macro only for a software interrupt, on the edge that delivers it.
        if (retire_valid && event_delivered)
            pc_cosim_record(3, retire_pc, retire_next, event_vector, 0, eflags, segments[1],
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        else if (retire_valid) begin
            if (retire_valid1)
                pc_cosim_record(0, retire_pc, retire_next, 0, 0, prefix_flags, segments[1],
                    prefix_gpr[0], prefix_gpr[1], prefix_gpr[2], prefix_gpr[3],
                    prefix_gpr[4], prefix_gpr[5], prefix_gpr[6], prefix_gpr[7]);
            else
                pc_cosim_record(0, retire_pc, retire_next, 0, 0, eflags, segments[1],
                    gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        end
        if (retire_valid1 && !event_delivered) begin
            if (retire_valid2)
                pc_cosim_record(0, retire_pc1, retire_next1, 0, 0, prefix1_flags, segments[1],
                    prefix1_gpr[0], prefix1_gpr[1], prefix1_gpr[2], prefix1_gpr[3],
                    prefix1_gpr[4], prefix1_gpr[5], prefix1_gpr[6], prefix1_gpr[7]);
            else
                pc_cosim_record(0, retire_pc1, retire_next1, 0, 0, eflags, segments[1],
                    gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        end
        if (retire_valid2 && !event_delivered)
            pc_cosim_record(0, retire_pc2, retire_next2, 0, 0, eflags, segments[1],
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        if (event_delivered && !retire_valid)
            pc_cosim_record(1, retire_pc, retire_next, event_vector, 0, eflags, segments[1],
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        if (checkpoint_valid && !retire_valid && !event_delivered)
            pc_cosim_record(2, dbg_EIP, dbg_EIP, 0, {31'd0, checkpoint_continue}, eflags, segments[1],
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        // Simulation check: a software interrupt retires alone.
        assert (!((retire_valid1 || retire_valid2) && event_delivered))
            else $fatal(1, "cosim: paired retirement with an event");
        if (faulted && !reported_fault) begin
            pc_cosim_fault(segments[1], dbg_EIP, fault_vector);
            reported_fault = 1;
        end
    end
endmodule

// Platform DMA (floppy, Sound Blaster) writes memory behind the CPU.
module z86_pc_cosim_dma (
    input logic clk_sys, ext_mem1_valid, ext_mem1_write, ext_mem1_ready,
    input logic [31:0] ext_mem1_addr, ext_mem1_din,
    input logic [3:0] ext_mem1_be
);
    import z86_pc_cosim_dpi::*;
    bit enabled;
    initial enabled = $test$plusargs("cosim");
    always @(posedge clk_sys)
        if (enabled && ext_mem1_valid && ext_mem1_write && ext_mem1_ready)
            pc_cosim_dma(ext_mem1_addr, ext_mem1_be, ext_mem1_din);
endmodule

// The platform's I/O byte sequencer: idle (S_IDLE) at a portable snapshot.
module z86_pc_cosim_io (input logic [4:0] state);
    export "DPI-C" function pc_cosim_io_idle;
    function bit pc_cosim_io_idle();
        return state == 5'd0;
    endfunction
endmodule

bind z86 z86_pc_cosim pc_cosim (.*);
bind iobus_adapter z86_pc_cosim_io pc_cosim_io (.*);
bind system z86_pc_cosim_dma pc_cosim_dma (.*);
