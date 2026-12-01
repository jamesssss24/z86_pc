// Simulation-only performance counters for CPI work (main.cpp --perf-window).
// 64-bit totals since the CPU left reset, sampled by the harness through
// pc_perf_sample at a window's start and end. Not architectural state, and
// not part of portable snapshots: a restored run counts from its own start.
// main.cpp --perf-mark sets up to eight CS:IP marks; each retirement of one
// prints a PERF_MARK record of the running totals.
module z86_pc_perf (
    input logic clk, reset_n, valid, ready, write, io, resp_valid,
    input logic i_req_valid, i_req_ready, d_req_valid, d_req_ready,
    input logic [31:0] retired, uops_retired,
    input logic retire_valid, retire_valid1, retire_valid2,
    input logic [31:0] retire_pc, retire_pc1, retire_pc2,
    input logic [15:0] segments[6],
    // Cumulative L1 (0 I-cache, 1 D-cache), L2, and fast-REP counters.
    input logic [31:0] cache_hits[2], cache_misses[2], cache_merges[2], l2_hits, l2_misses,
    input logic [31:0] dcache_writebacks, dcache_alloc_coalesced, perf_fast_rep_chunks
);
    longint unsigned cycles_q = 0, retired_q = 0, uops_q = 0;
    longint unsigned bus_reads = 0, bus_writes = 0, bus_io = 0, bus_wait = 0, read_busy = 0;
    longint unsigned fetch_requests = 0, fetch_wait = 0, data_requests = 0, data_wait = 0;
    logic [31:0] last_retired = 0, last_uops = 0;
    bit read_pending = 0;
    int mark_count = 0;
    logic [15:0] mark_cs[8];
    logic [31:0] mark_ip[8];

    // Non-pipelined observation of z86's retirement counters, its IFU and
    // MOB request ports, and the external bus, once per clock.
    always @(posedge clk) begin
        if (!reset_n) begin
            last_retired = retired;
            last_uops = uops_retired;
            read_pending = 0;
        end else begin
            cycles_q++;
            retired_q += 64'(retired - last_retired);
            uops_q += 64'(uops_retired - last_uops);
            last_retired = retired;
            last_uops = uops_retired;
            if (valid && !ready) bus_wait++;
            if (valid && ready) begin
                if (io) bus_io++;
                else if (write) bus_writes++;
                else bus_reads++;
                if (!write) read_pending = 1;
            end
            if (read_pending) read_busy++;
            if (resp_valid) read_pending = 0;
            if (i_req_valid && i_req_ready) fetch_requests++;
            if (i_req_valid && !i_req_ready) fetch_wait++;
            if (d_req_valid && d_req_ready) data_requests++;
            if (d_req_valid && !d_req_ready) data_wait++;
            // Retirement marks: the totals include this clock's retirements.
            for (int m = 0; m < mark_count; m++)
                if (segments[1] == mark_cs[m] &&
                    ((retire_valid && retire_pc == mark_ip[m]) ||
                     (retire_valid1 && retire_pc1 == mark_ip[m]) ||
                     (retire_valid2 && retire_pc2 == mark_ip[m])))
                    $display("PERF_MARK %0d %04x:%04x cycles=%0d retired=%0d uops=%0d bus_reads=%0d bus_writes=%0d bus_io=%0d i_misses=%0d d_hits=%0d d_misses=%0d d_wbs=%0d d_coal=%0d fast_rep=%0d l2_hits=%0d l2_misses=%0d",
                             m, mark_cs[m], mark_ip[m], cycles_q, retired_q, uops_q, bus_reads, bus_writes, bus_io,
                             cache_misses[0], cache_hits[1], cache_misses[1], dcache_writebacks, dcache_alloc_coalesced,
                             perf_fast_rep_chunks, l2_hits, l2_misses);
        end
    end

    export "DPI-C" function pc_perf_set_mark;
    function void pc_perf_set_mark(input int index, input int unsigned cs, input int unsigned ip);
        mark_cs[index] = cs[15:0];
        mark_ip[index] = ip;
        if (index + 1 > mark_count) mark_count = index + 1;
    endfunction

    export "DPI-C" function pc_perf_sample;
    function void pc_perf_sample(output longint unsigned cycles, retired_x86, uops, reads, writes, io_count,
                                 wait_cycles, busy_cycles, fetches, fetch_waits, data, data_waits,
                                 i_hits, i_misses, i_replays, d_hits, d_misses, d_joins,
                                 l2_hit_count, l2_miss_count);
        cycles = cycles_q; retired_x86 = retired_q; uops = uops_q;
        reads = bus_reads; writes = bus_writes; io_count = bus_io;
        wait_cycles = bus_wait; busy_cycles = read_busy;
        fetches = fetch_requests; fetch_waits = fetch_wait; data = data_requests; data_waits = data_wait;
        i_hits = cache_hits[0]; i_misses = cache_misses[0]; i_replays = cache_merges[0];
        d_hits = cache_hits[1]; d_misses = cache_misses[1]; d_joins = cache_merges[1];
        l2_hit_count = l2_hits; l2_miss_count = l2_misses;
    endfunction
endmodule

bind z86 z86_pc_perf pc_perf (.*);
