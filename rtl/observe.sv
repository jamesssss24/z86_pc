// Simulation-only observation of the shared CPU's architectural and bus ports.
// The platform instantiates z86/rtl/z86_top.sv.
module z86_pc_observe (
    input logic clk, reset_n, init_valid, valid, ready, write, io, inta, resp_valid,
    input logic [31:2] addr,
    input logic [3:0] be,
    input logic [31:0] dout, din,
    input logic retire_valid, retire_valid1, retire_valid2, event_delivered, checkpoint_valid, checkpoint_continue,
    input logic [5:0] checkpoint_elements,
    input logic [1:0] cpu_write_valid,
    input logic [31:0] cpu_write_addr[2],
    input logic [31:0] cpu_write_data[2],
    input logic [3:0] cpu_write_be[2],
    input logic cpu_write_io,
    input logic [7:0] event_vector, fault_vector,
    input logic faulted,
    input logic [31:0] retire_pc, retire_next, retire_pc1, retire_next1, retire_pc2, retire_next2,
    input logic [31:0] eflags, prefix_flags, prefix1_flags, cr0, cycles, dbg_EIP,
    input logic [31:0] gpr[8], prefix_gpr[8], prefix1_gpr[8],
    input logic [15:0] segments[6],
    input logic [31:0] fetch_pc, window_pc, ifu_pc,
    input logic [4:0] available, window_available,
    input logic fetch_advance, macro_valid, macro_ready,
    input logic frontend_stop_fetch, frontend_stop_decode, frontend_redirect,
    input logic ifu_held, window_valid, window_marks_pending, serial_active,
    input logic grabbed_valid, ifu_candidate_valid,
    input logic [1:0] ifu_line_valid, ifu_line_pending,
    input logic [31:0] ifu_line0_base, ifu_line1_base,
    input logic [31:0] ifu_mark_pc, ifu_mark_input_pc,
    input logic [5:0] ifu_mark_input_count, ifu_marked_bytes,
    input logic ifu_mark_input_valid, ifu_mark_result_valid,
    input z86_pkg::instruction_byte_mark_t [15:0] ifu_line0_marks, ifu_line1_marks,
    input logic [5:0] rob_used,
    input logic [2:0] decode_context_used,
    input logic [31:0] ifu_outstanding
);
    integer trace_fd = 0;
    string trace_path, console_path;
    typedef enum logic [2:0] {
        REC_NONE       = 3'd0,
        REC_BUS        = 3'd1,
        REC_RESPONSE   = 3'd2,
        REC_RESET      = 3'd3,
        REC_RETIRE     = 3'd4,
        REC_EVENT      = 3'd5,
        REC_CHECKPOINT = 3'd6
    } recent_kind_t;
    typedef struct {
        recent_kind_t kind;
        logic [31:0]  cycle, a, b, c, d, e, f;
        logic [31:0]  gpr[8];
        logic [15:0]  seg[6];
        logic [7:0]   vec;
        logic [5:0]   elems;
        logic [3:0]   be;
        logic         w, io, inta, more, has_elems;
    } recent_entry_t;
    recent_entry_t recent_ring[64];
    int unsigned recent_wr = 0;
    int unsigned recent_count = 0;
    byte text_cells[4000];
    string previous_rows[25];
    bit stalled = 0;
    bit was_running = 0;
    bit read_pending = 0;
    logic [31:0] read_address, read_cycle;
    logic [70:0] held_request;
    bit pipeline_debug;
    longint unsigned trace_start_cycle;
    int unsigned idle_clocks;
    initial pipeline_debug = $test$plusargs("pc_pipeline");
    initial begin
        trace_start_cycle = 0;
        void'($value$plusargs("pc_trace_start=%d", trace_start_cycle));
    end
    function automatic string format_entry(input recent_entry_t r);
        string line, kind_s;
        case (r.kind)
            REC_BUS: return $sformatf(
                "{\"type\":\"bus\",\"cycle\":%0d,\"address\":%0d,\"be\":%0d,\"write\":%0d,\"io\":%0d,\"inta\":%0d,\"data\":%0d}",
                r.cycle, r.a, r.be, r.w, r.io, r.inta, r.b);
            REC_RESPONSE: return $sformatf(
                "{\"type\":\"response\",\"cycle\":%0d,\"address\":%0d,\"latency\":%0d,\"data\":%0d}",
                r.cycle, r.a, r.b, r.c);
            REC_RESET: return "{\"type\":\"reset\"}";
            default: begin
                kind_s = (r.kind == REC_RETIRE) ? "retire" : ((r.kind == REC_EVENT) ? "event" : "checkpoint");
                if (r.has_elems)
                    line = $sformatf(
                        "{\"type\":\"%s\",\"cycle\":%0d,\"pc\":%0d,\"next\":%0d,\"flags\":%0d,\"cr0\":%0d,\"vector\":%0d,\"more\":%0d,\"elements\":%0d,\"regs\":[%0d,%0d,%0d,%0d,%0d,%0d,%0d,%0d],\"segments\":[%0d,%0d,%0d,%0d,%0d,%0d]}",
                        kind_s, r.cycle, r.a, r.b, r.c, r.d, r.vec, r.more, r.elems,
                        r.gpr[0], r.gpr[1], r.gpr[2], r.gpr[3], r.gpr[4], r.gpr[5], r.gpr[6], r.gpr[7],
                        r.seg[0], r.seg[1], r.seg[2], r.seg[3], r.seg[4], r.seg[5]);
                else
                    line = $sformatf(
                        "{\"type\":\"%s\",\"cycle\":%0d,\"pc\":%0d,\"next\":%0d,\"flags\":%0d,\"cr0\":%0d,\"vector\":%0d,\"more\":0,\"regs\":[%0d,%0d,%0d,%0d,%0d,%0d,%0d,%0d],\"segments\":[%0d,%0d,%0d,%0d,%0d,%0d]}",
                        kind_s, r.cycle, r.a, r.b, r.c, r.d, r.vec,
                        r.gpr[0], r.gpr[1], r.gpr[2], r.gpr[3], r.gpr[4], r.gpr[5], r.gpr[6], r.gpr[7],
                        r.seg[0], r.seg[1], r.seg[2], r.seg[3], r.seg[4], r.seg[5]);
                return line;
            end
        endcase
    endfunction
    task automatic record_bus(input logic [31:0] cyc, input logic [31:0] a, input logic [3:0] b_be,
                              input logic b_w, input logic b_io, input logic b_inta, input logic [31:0] d);
        recent_entry_t e;
        e.kind = REC_BUS; e.cycle = cyc; e.a = a; e.b = d; e.be = b_be;
        e.w = b_w; e.io = b_io; e.inta = b_inta;
        recent_ring[recent_wr] = e;
        recent_wr = (recent_wr + 1) & 63;
        if (recent_count < 64) recent_count++;
        if (trace_fd != 0 && cyc >= trace_start_cycle) $fdisplay(trace_fd, "%s", format_entry(e));
    endtask
    task automatic record_resp(input logic [31:0] cyc, input logic [31:0] a, input logic [31:0] lat, input logic [31:0] d);
        recent_entry_t e;
        e.kind = REC_RESPONSE; e.cycle = cyc; e.a = a; e.b = lat; e.c = d;
        recent_ring[recent_wr] = e;
        recent_wr = (recent_wr + 1) & 63;
        if (recent_count < 64) recent_count++;
        if (trace_fd != 0 && cyc >= trace_start_cycle) $fdisplay(trace_fd, "%s", format_entry(e));
    endtask
    task automatic record_reset();
        recent_entry_t e;
        e.kind = REC_RESET;
        recent_ring[recent_wr] = e;
        recent_wr = (recent_wr + 1) & 63;
        if (recent_count < 64) recent_count++;
        if (trace_fd != 0 && cycles >= trace_start_cycle) $fdisplay(trace_fd, "{\"type\":\"reset\"}");
    endtask
    task automatic record_arch(input recent_kind_t k, input logic [31:0] cyc, input logic [31:0] pc,
                               input logic [31:0] nxt, input logic [31:0] fl, input logic [31:0] c0,
                               input logic [7:0] v, input logic m, input logic [5:0] el, input logic has_el,
                               input logic [31:0] r0, input logic [31:0] r1, input logic [31:0] r2, input logic [31:0] r3,
                               input logic [31:0] r4, input logic [31:0] r5, input logic [31:0] r6, input logic [31:0] r7);
        recent_entry_t e;
        e.kind = k; e.cycle = cyc; e.a = pc; e.b = nxt; e.c = fl; e.d = c0;
        e.vec = v; e.more = m; e.elems = el; e.has_elems = has_el;
        e.gpr[0] = r0; e.gpr[1] = r1; e.gpr[2] = r2; e.gpr[3] = r3;
        e.gpr[4] = r4; e.gpr[5] = r5; e.gpr[6] = r6; e.gpr[7] = r7;
        for (int i = 0; i < 6; i++) e.seg[i] = segments[i];
        recent_ring[recent_wr] = e;
        recent_wr = (recent_wr + 1) & 63;
        if (recent_count < 64) recent_count++;
        if (trace_fd != 0 && cyc >= trace_start_cycle) $fdisplay(trace_fd, "%s", format_entry(e));
    endtask
    // Host file handles are not checkpoint state. Close before serialization,
    // then reopen against the current process's output paths after restoration.
    export "DPI-C" task pc_close_trace;
    task pc_close_trace;
        if (trace_fd != 0) $fclose(trace_fd);
        trace_fd = 0;
    endtask
    export "DPI-C" task pc_open_trace;
    task pc_open_trace(input bit append);
        trace_path = "";
        if ($value$plusargs("pc_trace=%s", trace_path)) begin
            trace_fd = $fopen(trace_path, append ? "a" : "w");
            assert (trace_fd != 0) else $fatal(1, "Cannot open PC trace");
        end
    endtask
    export "DPI-C" task pc_dump_console;
    task pc_dump_console(input longint unsigned host_cycle);
        integer fd;
        string line;
        console_path = "";
        if ($value$plusargs("pc_console=%s", console_path)) begin
            fd = $fopen(console_path, "w");
            assert (fd != 0) else $fatal(1, "Cannot open PC console");
            for (int row = 0; row < 25; row++) begin
                line = "";
                for (int col = 0; col < 80; col++)
                    line = {line, text_cells[(row*80+col)*2] >= 32 ? text_cells[(row*80+col)*2] : 8'd32};
                $fdisplay(fd, "%s", line);
                if (line != previous_rows[row]) begin
                    $display("CONSOLE cycle=%0d row=%0d |%s|", host_cycle, row, line);
                    previous_rows[row] = line;
                end
            end
            $fclose(fd);
        end
    endtask
    always @(posedge clk) begin
        if (reset_n) begin
            if (stalled) assert (valid && held_request == {addr, be, dout, write, io, inta, 2'b0})
                else $fatal(1, "PC CPU request changed under backpressure: held %h, now valid=%0d %h cycle=%0d",
                            held_request, valid, {addr, be, dout, write, io, inta, 2'b0}, cycles);
            // As z86's own request assertions, exempt the init (snapshot
            // load) clock: its redirect may withdraw an unaccepted request.
            stalled = valid && !ready && !init_valid;
            held_request = {addr, be, dout, write, io, inta, 2'b0};
`ifndef Z86_UNCACHED
`ifndef Z86_IDEAL_DCACHE
            for (int wlane = 0; wlane < 2; wlane++) begin
                if (cpu_write_valid[wlane] && !cpu_write_io) begin
                    record_bus(cycles, cpu_write_addr[wlane], cpu_write_be[wlane], 1'b1, 1'b0, 1'b0, cpu_write_data[wlane]);
                    if (cpu_write_addr[wlane] >= 32'hb8000 && cpu_write_addr[wlane] < 32'hb8fa0)
                        for (int lane = 0; lane < 4; lane++)
                            if (cpu_write_be[wlane][lane])
                                text_cells[(cpu_write_addr[wlane] - 32'hb8000) + lane] = cpu_write_data[wlane][lane*8+:8];
                end
            end
`define Z86_PC_CPU_WRITE_TRACE
`endif
`endif
            if (valid && ready) begin
                if (!write) begin
                    assert (!read_pending) else $fatal(1, "PC read accepted with an outstanding owner");
                    read_pending = 1;
                    read_address = {addr, 2'b0};
                    read_cycle = cycles;
                    record_bus(cycles, {addr, 2'b0}, be, 1'b0, io, inta, din);
                end
`ifdef Z86_PC_CPU_WRITE_TRACE
                if (write && io) begin
                    record_bus(cycles, {addr, 2'b0}, be, 1'b1, 1'b1, inta, dout);
                end
`else
                if (write) begin
                    record_bus(cycles, {addr, 2'b0}, be, 1'b1, io, inta, dout);
                    if (!io && {addr, 2'b0} >= 32'hb8000 && {addr, 2'b0} < 32'hb8fa0)
                        for (int lane = 0; lane < 4; lane++)
                            if (be[lane]) text_cells[({addr, 2'b0} - 32'hb8000) + lane] = dout[lane*8+:8];
                end
`endif
`undef Z86_PC_CPU_WRITE_TRACE
            end
            if (resp_valid) begin
                assert (read_pending) else $fatal(1, "Unowned PC read response");
                record_resp(cycles, read_address, cycles - read_cycle, din);
                read_pending = 0;
            end
        end else begin
            stalled = 0;
            read_pending = 0;
        end
    end
    always @(negedge clk) begin : architectural_trace
        if (!reset_n || retire_valid || retire_valid1 || retire_valid2 || event_delivered || checkpoint_valid)
            idle_clocks = 0;
        else
            idle_clocks++;
        if (pipeline_debug && idle_clocks >= 1000 &&
                (idle_clocks == 1000 || idle_clocks % 10000 == 0))
            $display("PC_PIPELINE cycle=%0d idle=%0d eip=%08x ifu=%08x fetch=%08x avail=%0d window=%08x/%0d valid=%0d marks=%0d advance=%0d macro=%0d/%0d stop=%0d/%0d redirect=%0d held=%0d outstanding=%0d contexts=%0d rob=%0d serial=%0d grab=%0d candidate=%0d lines=%b/%b bases=%08x/%08x",
                cycles, idle_clocks, dbg_EIP, ifu_pc, fetch_pc, available,
                window_pc, window_available, window_valid, window_marks_pending,
                fetch_advance, macro_valid, macro_ready, frontend_stop_fetch,
                frontend_stop_decode, frontend_redirect, ifu_held,
                ifu_outstanding, decode_context_used, rob_used, serial_active,
                grabbed_valid, ifu_candidate_valid,
                ifu_line_valid, ifu_line_pending, ifu_line0_base, ifu_line1_base);
        if (pipeline_debug && idle_clocks >= 1000 &&
                (idle_clocks == 1000 || idle_clocks % 10000 == 0))
            $display("PC_MARK cycle=%0d cursor=%08x input=%0d/%08x/%0d result=%0d marked=%0d lines=%h/%h",
                cycles, ifu_mark_pc, ifu_mark_input_valid, ifu_mark_input_pc,
                ifu_mark_input_count, ifu_mark_result_valid, ifu_marked_bytes,
                ifu_line0_marks, ifu_line1_marks);
        if (reset_n && faulted) begin
            $display("PC_FAULT cpu_cycle=%0d cs=%04x eip=%08x vector=%0d",
                     cycles, segments[1], dbg_EIP, fault_vector);
            $finish;
        end
        if (!reset_n && was_running) record_reset();
        was_running = reset_n;
        if (reset_n && (retire_valid || event_delivered || checkpoint_valid)) begin
            record_arch(retire_valid ? REC_RETIRE : (event_delivered ? REC_EVENT : REC_CHECKPOINT),
                cycles, checkpoint_valid ? dbg_EIP : retire_pc, retire_next,
                retire_valid1 ? prefix_flags : eflags, cr0, event_vector, checkpoint_continue, checkpoint_elements, 1'b1,
                retire_valid1 ? prefix_gpr[0] : gpr[0], retire_valid1 ? prefix_gpr[1] : gpr[1],
                retire_valid1 ? prefix_gpr[2] : gpr[2], retire_valid1 ? prefix_gpr[3] : gpr[3],
                retire_valid1 ? prefix_gpr[4] : gpr[4], retire_valid1 ? prefix_gpr[5] : gpr[5],
                retire_valid1 ? prefix_gpr[6] : gpr[6], retire_valid1 ? prefix_gpr[7] : gpr[7]);
        end
        // Up to three macros can publish on one edge. RRF provides the state
        // after macro 0 and macro 1 separately so the trace checks every boundary.
        if (reset_n && retire_valid1) begin
            assert (retire_valid);
            record_arch(REC_RETIRE, cycles, retire_pc1, retire_next1,
                retire_valid2 ? prefix1_flags : eflags, cr0, event_vector, 1'b0, 6'd0, 1'b0,
                retire_valid2 ? prefix1_gpr[0] : gpr[0], retire_valid2 ? prefix1_gpr[1] : gpr[1],
                retire_valid2 ? prefix1_gpr[2] : gpr[2], retire_valid2 ? prefix1_gpr[3] : gpr[3],
                retire_valid2 ? prefix1_gpr[4] : gpr[4], retire_valid2 ? prefix1_gpr[5] : gpr[5],
                retire_valid2 ? prefix1_gpr[6] : gpr[6], retire_valid2 ? prefix1_gpr[7] : gpr[7]);
        end
        if (reset_n && retire_valid2) begin
            assert (retire_valid && retire_valid1);
            record_arch(REC_RETIRE, cycles, retire_pc2, retire_next2,
                eflags, cr0, event_vector, 1'b0, 6'd0, 1'b0,
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7]);
        end
    end
    final begin
        int unsigned start_idx;
        start_idx = (recent_count == 64) ? recent_wr : 0;
        $display("PC_RECENT_BEGIN");
        for (int unsigned k = 0; k < recent_count; k++)
            $display("%s", format_entry(recent_ring[(start_idx + k) & 63]));
        $display("PC_RECENT_END");
        pc_close_trace();
    end
endmodule

bind z86 z86_pc_observe pc_observe (
    .fetch_pc           (cpu.marked_fetch_window.pc),
    .window_pc          (cpu.decoder.decode_window.pc + 32'(cpu.decoder.decode_window.lanes[0].offset)),
    .available          (cpu.marked_fetch_window.count),
    .window_available   (cpu.decoder.window_available),
    .fetch_advance      (cpu.decoder.advance_valid),
    .macro_valid        (cpu.decoder.macro_valid),
    .macro_ready        (cpu.decoder.macro_ready),
    .frontend_stop_fetch(cpu.frontend_stop_fetch),
    .frontend_stop_decode(cpu.frontend_stop_decode),
    .frontend_redirect  (cpu.frontend_redirect),
    .grabbed_valid      (cpu.decoder.grabbed_valid),
    .ifu_pc             (cpu.ifu.fetch_state_view.pc),
    .ifu_held           (cpu.ifu.instruction_fetch.state_q.held),
    .ifu_outstanding    (cpu.ifu.instruction_fetch.state_q.outstanding),
    .ifu_candidate_valid(cpu.ifu.instruction_fetch.candidate_valid),
    .ifu_line_valid     ({cpu.ifu.instruction_fetch.state_q.lines[1].valid,
                          cpu.ifu.instruction_fetch.state_q.lines[0].valid}),
    .ifu_line_pending   ({cpu.ifu.instruction_fetch.state_q.lines[1].pending,
                          cpu.ifu.instruction_fetch.state_q.lines[0].pending}),
    .ifu_line0_base     (cpu.ifu.instruction_fetch.state_q.lines[0].base),
    .ifu_line1_base     (cpu.ifu.instruction_fetch.state_q.lines[1].base),
    .ifu_mark_pc        (cpu.ifu.instruction_fetch.state_q.mark_pc),
    // The four-byte scanner owns its payload in ILD, independently of IFU.
    .ifu_mark_input_pc  (cpu.ifu.instruction_ild.owner_q.block_pc),
    .ifu_mark_input_count(cpu.ifu.instruction_ild.count_q),
    .ifu_marked_bytes   (cpu.ifu.instruction_fetch.marked_bytes),
    .ifu_mark_input_valid(cpu.ifu.instruction_ild.owner_q.valid),
    .ifu_mark_result_valid(cpu.ifu.instruction_fetch.mark_result_valid),
    .ifu_line0_marks    (cpu.ifu.instruction_fetch.state_q.lines[0].marks),
    .ifu_line1_marks    (cpu.ifu.instruction_fetch.state_q.lines[1].marks),
    .window_valid       (cpu.decoder.instruction_window.valid_q),
    .window_marks_pending(cpu.decoder.instruction_window.waiting_for_marks),
    .decode_context_used(cpu.decoder.full_decoder.context_used),
    .rob_used           (cpu.rob_used),
    .serial_active      (cpu.serial_active),
    .*
);
