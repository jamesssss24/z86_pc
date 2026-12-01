`timescale 1ns/1ps

// Lightweight BUFGCE hardware debugger for z86_pc (ZCU104 / KV260).
// Runs entirely on always-running aclk so Linux (z86-dbg) can always inspect
// state, configure triggers, read the BRAM36 trace ring buffer, single-step,
// and resume while clk_cpu is cleanly frozen.
//
// AXI safety invariant: before clk_cpu_ce drops to 0, axi_gate_allow_q blocks
// any new AR/AW/W handshakes while allowing already-exposed or in-flight AXI
// transactions (and any 3-cycle IDE mgmt pulse) to finish cleanly. When !run,
// clk_cpu_ce and axi_gate_allow are forced high so cold reset and L2 flush
// drain normally for stop_and_drain.
module z86_hw_debug #(
    parameter bit     ENABLE_HW_DEBUG  = 1'b1,
    parameter integer TRACE_LOG2_DEPTH = 9
) (
    input  logic        aclk,
    input  logic        aresetn,
    input  logic        run,
    input  logic        mgmt_busy,

    // Register sideband from z86_control (always-running aclk).
    input  logic        reg_wr,
    input  logic  [3:0] reg_waddr,
    input  logic [31:0] reg_wdata,
    input  logic  [3:0] reg_raddr,
    output logic [31:0] reg_rdata,

    // Clock gate and platform freeze handshake.
    output logic        clk_cpu_ce,
    output logic        dbg_frozen,

    // AXI4 quiesce shim between z86 m_axi master (clk_cpu) and memory_bus (aclk).
    input  logic        z86_arvalid,
    output logic        z86_arready,
    output logic        bus_arvalid,
    input  logic        bus_arready,

    input  logic        z86_awvalid,
    output logic        z86_awready,
    output logic        bus_awvalid,
    input  logic        bus_awready,

    input  logic        z86_wvalid,
    input  logic        z86_wlast,
    output logic        z86_wready,
    output logic        bus_wvalid,
    input  logic        bus_wready,

    input  logic        bus_rvalid,
    input  logic        bus_rlast,
    input  logic        z86_rready,
    output logic        bus_rready,
    output logic        z86_rvalid,

    input  logic        bus_bvalid,
    input  logic        z86_bready,
    output logic        bus_bready,
    output logic        z86_bvalid,

    // Read-only CPU debug tap (from core/z86_top/system).
    output logic  [4:0] cpu_dbg_sel,
    input  logic [31:0] cpu_dbg_data,
    input  logic [15:0] cpu_cs,
    input  logic [31:0] cpu_eip,
    input  logic  [2:0] cpu_retire_valid,
    input  logic [31:0] cpu_retire_pc0,
    input  logic [31:0] cpu_retire_pc1,
    input  logic [31:0] cpu_retire_pc2,
    input  logic        cpu_event_valid,
    input  logic  [7:0] cpu_event_vector,
    input  logic        cpu_halted,
    input  logic        cpu_faulted,
    input  logic        cpu_triple_fault,
    input  logic [15:0] cpu_ms_uip,
    input  logic        cpu_fetch_valid,
    input  logic [31:0] cpu_fetch_pc
);
    localparam integer TRACE_DEPTH = 1 << TRACE_LOG2_DEPTH;

    localparam logic [1:0] ST_RUN    = 2'd0;
    localparam logic [1:0] ST_STEP   = 2'd1;
    localparam logic [1:0] ST_DRAIN  = 2'd2;
    localparam logic [1:0] ST_HALTED = 2'd3;

    localparam logic [3:0] REASON_NONE         = 4'd0;
    localparam logic [3:0] REASON_MANUAL       = 4'd1;
    localparam logic [3:0] REASON_STEP_CYC     = 4'd2;
    localparam logic [3:0] REASON_STEP_INST    = 4'd3;
    localparam logic [3:0] REASON_STEP_TIMEOUT = 4'd4;
    localparam logic [3:0] REASON_BP0          = 4'd5;
    localparam logic [3:0] REASON_BP1          = 4'd6;
    localparam logic [3:0] REASON_WATCHDOG     = 4'd7;
    localparam logic [3:0] REASON_FAULT        = 4'd8;
    localparam logic [3:0] REASON_TRIPLE       = 4'd9;

    generate
        if (!ENABLE_HW_DEBUG) begin : gen_disabled
            assign clk_cpu_ce  = 1'b1;
            assign dbg_frozen  = 1'b0;
            assign reg_rdata   = 32'd0;
            assign cpu_dbg_sel = 5'd0;
            assign bus_arvalid = z86_arvalid;
            assign z86_arready = bus_arready;
            assign bus_awvalid = z86_awvalid;
            assign z86_awready = bus_awready;
            assign bus_wvalid  = z86_wvalid;
            assign z86_wready  = bus_wready;
            assign bus_rready  = z86_rready;
            assign z86_rvalid  = bus_rvalid;
            assign bus_bready  = z86_bready;
            assign z86_bvalid  = bus_bvalid;
        end else begin : gen_enabled
            // -----------------------------------------------------------------
            // Control, configuration, and trigger registers (aclk domain)
            // -----------------------------------------------------------------
            logic [1:0]  dbg_state_q;
            logic        clk_cpu_ce_q;
            logic        clk_cpu_ticked_q;
            logic        axi_gate_allow_q;
            logic        run_prev_q;

            logic        cfg_trace_en_q;
            logic        cfg_trace_cycle_q;
            logic        cfg_halt_on_triple_q;
            logic        cfg_halt_on_fault_q;
            logic        cfg_wd_ignore_hlt_q;

            logic [3:0]  halt_reason_q;
            logic [3:0]  pending_reason_q;
            logic [7:0]  last_exc_vec_q;

            logic [4:0]  dbg_sel_q;
            logic [31:0] dbg_data_q;

            logic [31:0] step_cnt_q;
            logic [31:0] step_rem_q;
            logic        step_is_inst_q;
            logic        step_exact_no_axi_q;

            logic [31:0] wd_limit_q;
            logic [31:0] wd_cnt_q;

            logic [31:0] bp0_eip_q, bp1_eip_q;
            logic [15:0] bp0_cs_q,  bp1_cs_q;
            logic        bp0_en_q,  bp1_en_q;
            logic        bp0_cs_wild_q, bp1_cs_wild_q;
            logic        bp0_on_fetch_q, bp1_on_fetch_q;

            logic [31:0] exc_mask_q;

            // -----------------------------------------------------------------
            // AXI4 quiesce shim and live transaction tracker (aclk domain)
            // -----------------------------------------------------------------
            logic        ar_exposed_q;
            logic        aw_exposed_q;
            logic        w_in_burst_q;
            logic [3:0]  rd_inflight_q;
            logic [3:0]  wr_aw_inflight_q;
            logic [3:0]  wr_w_inflight_q;

            wire ar_pass = axi_gate_allow_q || ar_exposed_q;
            wire wr_in_progress = aw_exposed_q || w_in_burst_q ||
                                  (wr_aw_inflight_q != wr_w_inflight_q);
            wire wr_pass = axi_gate_allow_q || wr_in_progress;

            assign bus_arvalid = z86_arvalid && ar_pass;
            assign z86_arready = bus_arready && ar_pass;
            assign bus_awvalid = z86_awvalid && wr_pass;
            assign z86_awready = bus_awready && wr_pass;
            assign bus_wvalid  = z86_wvalid  && wr_pass;
            assign z86_wready  = bus_wready  && wr_pass;
            assign bus_rready  = z86_rready  && clk_cpu_ce_q;
            assign z86_rvalid  = bus_rvalid  && clk_cpu_ce_q;
            assign bus_bready  = z86_bready  && clk_cpu_ce_q;
            assign z86_bvalid  = bus_bvalid  && clk_cpu_ce_q;

            wire ar_fire = bus_arvalid && bus_arready;
            wire r_last  = bus_rvalid  && bus_rready && bus_rlast;
            wire aw_fire = bus_awvalid && bus_awready;
            wire w_fire  = bus_wvalid  && bus_wready;
            wire w_last  = w_fire && z86_wlast;
            wire b_fire  = bus_bvalid  && bus_bready;

            wire axi_idle_live = !ar_exposed_q && !aw_exposed_q && !w_in_burst_q &&
                                 (rd_inflight_q == 4'd0) &&
                                 (wr_aw_inflight_q == 4'd0) &&
                                 (wr_w_inflight_q == 4'd0);
            wire axi_quiesced  = !axi_gate_allow_q && axi_idle_live;

            always_ff @(posedge aclk) begin : axi_tracker_ff
                if (!aresetn) begin
                    ar_exposed_q     <= 1'b0;
                    aw_exposed_q     <= 1'b0;
                    w_in_burst_q     <= 1'b0;
                    rd_inflight_q    <= 4'd0;
                    wr_aw_inflight_q <= 4'd0;
                    wr_w_inflight_q  <= 4'd0;
                end else begin
                    // Exposed-valid latches ensure VALID is never deasserted before READY.
                    if (bus_arvalid && !bus_arready)
                        ar_exposed_q <= 1'b1;
                    else if (ar_fire)
                        ar_exposed_q <= 1'b0;

                    if (bus_awvalid && !bus_awready)
                        aw_exposed_q <= 1'b1;
                    else if (aw_fire)
                        aw_exposed_q <= 1'b0;

                    if (bus_wvalid && !bus_wready)
                        w_in_burst_q <= 1'b1;
                    else if (w_fire && !z86_wlast)
                        w_in_burst_q <= 1'b1;
                    else if (w_last)
                        w_in_burst_q <= 1'b0;

                    rd_inflight_q    <= rd_inflight_q    + {3'd0, ar_fire} - {3'd0, r_last};
                    wr_aw_inflight_q <= wr_aw_inflight_q + {3'd0, aw_fire} - {3'd0, b_fire};
                    wr_w_inflight_q  <= wr_w_inflight_q  + {3'd0, w_last}  - {3'd0, b_fire};
                end
            end

            // -----------------------------------------------------------------
            // Trigger evaluation (qualified by clk_cpu_ticked_q so each CPU
            // clock edge is observed exactly once, never on stale frozen state)
            // -----------------------------------------------------------------
            wire retire_any = |cpu_retire_valid;

            wire bp0_cs_ok = bp0_cs_wild_q || (cpu_cs == bp0_cs_q);
            wire bp0_ret_hit = (cpu_retire_valid[0] && (cpu_retire_pc0 == bp0_eip_q)) ||
                               (cpu_retire_valid[1] && (cpu_retire_pc1 == bp0_eip_q)) ||
                               (cpu_retire_valid[2] && (cpu_retire_pc2 == bp0_eip_q));
            wire bp0_hit = bp0_en_q && bp0_cs_ok &&
                           (bp0_on_fetch_q ? (cpu_fetch_valid && (cpu_fetch_pc == bp0_eip_q))
                                           : bp0_ret_hit);

            wire bp1_cs_ok = bp1_cs_wild_q || (cpu_cs == bp1_cs_q);
            wire bp1_ret_hit = (cpu_retire_valid[0] && (cpu_retire_pc0 == bp1_eip_q)) ||
                               (cpu_retire_valid[1] && (cpu_retire_pc1 == bp1_eip_q)) ||
                               (cpu_retire_valid[2] && (cpu_retire_pc2 == bp1_eip_q));
            wire bp1_hit = bp1_en_q && bp1_cs_ok &&
                           (bp1_on_fetch_q ? (cpu_fetch_valid && (cpu_fetch_pc == bp1_eip_q))
                                           : bp1_ret_hit);

            wire exc_vec_match = cpu_event_valid && (cpu_event_vector[7:5] == 3'd0) &&
                                 exc_mask_q[cpu_event_vector[4:0]];
            wire exc_hit    = cfg_halt_on_fault_q  && exc_vec_match;
            wire triple_hit = cfg_halt_on_triple_q && cpu_triple_fault;

            wire wd_counting = run && (dbg_state_q == ST_RUN) && clk_cpu_ticked_q &&
                               (wd_limit_q != 32'd0) && !retire_any &&
                               !(cfg_wd_ignore_hlt_q && cpu_halted);
            wire wd_trip = wd_counting && ((wd_cnt_q + 32'd1) >= wd_limit_q);

            wire cmd_write       = reg_wr && (reg_waddr == 4'h0);
            wire cmd_halt        = cmd_write && reg_wdata[0];
            wire cmd_resume      = cmd_write && reg_wdata[1];
            wire cmd_step_cycles = cmd_write && reg_wdata[2];
            wire cmd_step_inst   = cmd_write && reg_wdata[3];
            wire cmd_trace_clear = cmd_write && reg_wdata[4];
            wire cmd_clr_reason  = cmd_write && reg_wdata[5];
            wire cmd_cfg_write   = cmd_write && reg_wdata[31];

            // -----------------------------------------------------------------
            // 512 x 72-bit Trace Ring Buffer (1 RAMB36E2 SDP BRAM on aclk)
            // Format: {cycle_delta[7:0], cyc_flag, ev_flag, uip14_or_vec[13:0],
            //          cs[15:0], eip[31:0]}
            // -----------------------------------------------------------------
            (* ram_style = "block" *) logic [71:0] trace_ram [0:TRACE_DEPTH-1];
            logic [TRACE_LOG2_DEPTH-1:0] trace_wr_ptr_q;
            logic [TRACE_LOG2_DEPTH-1:0] trace_rd_idx_q;
            logic                        trace_wrapped_q;
            logic [7:0]                  trace_delta_q;
            logic [71:0]                 trace_rdata_q;

            wire trace_fire = run && clk_cpu_ticked_q && cfg_trace_en_q &&
                              (cfg_trace_cycle_q ? 1'b1 : (retire_any || cpu_event_valid));
            wire [31:0] trace_eip_in = retire_any ? cpu_retire_pc0 : cpu_eip;
            wire [13:0] trace_uip_in = cpu_event_valid ? {6'd0, cpu_event_vector}
                                                       : cpu_ms_uip[13:0];
            wire [71:0] trace_wdata  = {trace_delta_q, cfg_trace_cycle_q, cpu_event_valid,
                                        trace_uip_in, cpu_cs, trace_eip_in};

            always_ff @(posedge aclk) begin : trace_ram_ff
                if (trace_fire)
                    trace_ram[trace_wr_ptr_q] <= trace_wdata;
                trace_rdata_q <= trace_ram[trace_rd_idx_q];
            end

            // -----------------------------------------------------------------
            // Debugger FSM, register writes, trace pointers, and data capture
            // -----------------------------------------------------------------
            assign clk_cpu_ce  = clk_cpu_ce_q;
            assign dbg_frozen  = (dbg_state_q == ST_HALTED) || (dbg_state_q == ST_DRAIN);
            assign cpu_dbg_sel = dbg_sel_q;

            wire [31:0] step_eff_cycles = (step_cnt_q == 32'd0) ? 32'd1 : step_cnt_q;
            wire        no_axi_waiting  = !z86_arvalid && !z86_awvalid && !z86_wvalid;

            always_ff @(posedge aclk) begin : dbg_main_ff
                if (!aresetn) begin
                    dbg_state_q          <= ST_RUN;
                    clk_cpu_ce_q         <= 1'b1;
                    clk_cpu_ticked_q     <= 1'b0;
                    axi_gate_allow_q     <= 1'b1;
                    run_prev_q           <= 1'b0;
                    cfg_trace_en_q       <= 1'b1;
                    cfg_trace_cycle_q    <= 1'b0;
                    cfg_halt_on_triple_q <= 1'b0;
                    cfg_halt_on_fault_q  <= 1'b0;
                    cfg_wd_ignore_hlt_q  <= 1'b0;
                    halt_reason_q        <= REASON_NONE;
                    pending_reason_q     <= REASON_NONE;
                    last_exc_vec_q       <= 8'd0;
                    dbg_sel_q            <= 5'd0;
                    dbg_data_q           <= 32'd0;
                    step_cnt_q           <= 32'd1;
                    step_rem_q           <= 32'd0;
                    step_is_inst_q       <= 1'b0;
                    step_exact_no_axi_q  <= 1'b0;
                    wd_limit_q           <= 32'd0;
                    wd_cnt_q             <= 32'd0;
                    bp0_eip_q            <= 32'd0;
                    bp0_cs_q             <= 16'd0;
                    bp0_en_q             <= 1'b0;
                    bp0_cs_wild_q        <= 1'b0;
                    bp0_on_fetch_q       <= 1'b0;
                    bp1_eip_q            <= 32'd0;
                    bp1_cs_q             <= 16'd0;
                    bp1_en_q             <= 1'b0;
                    bp1_cs_wild_q        <= 1'b0;
                    bp1_on_fetch_q       <= 1'b0;
                    exc_mask_q           <= 32'd0;
                    trace_wr_ptr_q       <= '0;
                    trace_rd_idx_q       <= '0;
                    trace_wrapped_q      <= 1'b0;
                    trace_delta_q        <= 8'd0;
                end else begin
                    // Phase-tracking pulse: high on the aclk edge immediately
                    // following a clk_cpu rising edge.
                    clk_cpu_ticked_q <= clk_cpu_ce_q;
                    run_prev_q       <= run;

                    // Indirect read-only state capture on always-running aclk.
                    dbg_data_q <= cpu_dbg_data;

                    // Record last delivered exception/fault vector.
                    if (run && clk_cpu_ticked_q && cpu_event_valid)
                        last_exc_vec_q <= cpu_event_vector;

                    // Trace pointer & delta maintenance: clear on explicit command or
                    // start of a new guest run (preserving trace post-mortem after stop).
                    if (cmd_trace_clear || (run && !run_prev_q)) begin
                        trace_wr_ptr_q  <= '0;
                        trace_wrapped_q <= 1'b0;
                        trace_delta_q   <= 8'd0;
                    end else if (trace_fire) begin
                        trace_wr_ptr_q <= trace_wr_ptr_q + {{(TRACE_LOG2_DEPTH-1){1'b0}}, 1'b1};
                        if (trace_wr_ptr_q == {TRACE_LOG2_DEPTH{1'b1}})
                            trace_wrapped_q <= 1'b1;
                        trace_delta_q <= 8'd0;
                    end else if (run && clk_cpu_ticked_q && (trace_delta_q != 8'hff)) begin
                        trace_delta_q <= trace_delta_q + 8'd1;
                    end

                    // Watchdog stall counter.
                    if (!run || (dbg_state_q == ST_HALTED) || (wd_limit_q == 32'd0) ||
                        cmd_resume || cmd_clr_reason || (clk_cpu_ticked_q && retire_any)) begin
                        wd_cnt_q <= 32'd0;
                    end else if (wd_counting) begin
                        wd_cnt_q <= wd_cnt_q + 32'd1;
                    end

                    // Configuration register writes.
                    if (cmd_cfg_write) begin
                        cfg_trace_en_q       <= reg_wdata[8];
                        cfg_trace_cycle_q    <= reg_wdata[9];
                        cfg_halt_on_triple_q <= reg_wdata[10];
                        cfg_halt_on_fault_q  <= reg_wdata[11];
                        cfg_wd_ignore_hlt_q  <= reg_wdata[12];
                    end
                    if (cmd_clr_reason)
                        halt_reason_q <= REASON_NONE;

                    if (reg_wr) begin
                        case (reg_waddr)
                            4'h2: dbg_sel_q  <= reg_wdata[4:0];
                            4'h4: step_cnt_q <= reg_wdata;
                            4'h5: begin
                                wd_limit_q <= reg_wdata;
                                wd_cnt_q   <= 32'd0;
                            end
                            4'h6: bp0_eip_q <= reg_wdata;
                            4'h7: begin
                                bp0_cs_q       <= reg_wdata[15:0];
                                bp0_en_q       <= reg_wdata[16];
                                bp0_cs_wild_q  <= reg_wdata[17];
                                bp0_on_fetch_q <= reg_wdata[18];
                            end
                            4'h8: bp1_eip_q <= reg_wdata;
                            4'h9: begin
                                bp1_cs_q       <= reg_wdata[15:0];
                                bp1_en_q       <= reg_wdata[16];
                                bp1_cs_wild_q  <= reg_wdata[17];
                                bp1_on_fetch_q <= reg_wdata[18];
                            end
                            4'ha: exc_mask_q     <= reg_wdata;
                            4'hc: trace_rd_idx_q <= reg_wdata[TRACE_LOG2_DEPTH-1:0];
                            default: ;
                        endcase
                    end

                    // Safety override: while !run, never freeze clk_cpu so cold reset,
                    // L1D/L2 flush, and z86-run stop_and_drain always complete.
                    if (!run) begin
                        dbg_state_q         <= ST_RUN;
                        clk_cpu_ce_q        <= 1'b1;
                        axi_gate_allow_q    <= 1'b1;
                        step_rem_q          <= 32'd0;
                        step_is_inst_q      <= 1'b0;
                        step_exact_no_axi_q <= 1'b0;
                        if (run_prev_q) begin
                            halt_reason_q    <= REASON_NONE;
                            pending_reason_q <= REASON_NONE;
                        end
                    end else begin
                        case (dbg_state_q)
                            ST_RUN: begin
                                clk_cpu_ce_q     <= 1'b1;
                                axi_gate_allow_q <= 1'b1;
                                if (cmd_halt) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_MANUAL;
                                end else if (clk_cpu_ticked_q && triple_hit) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_TRIPLE;
                                end else if (clk_cpu_ticked_q && exc_hit) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_FAULT;
                                end else if (clk_cpu_ticked_q && bp0_hit) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_BP0;
                                end else if (clk_cpu_ticked_q && bp1_hit) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_BP1;
                                end else if (wd_trip) begin
                                    dbg_state_q      <= ST_DRAIN;
                                    axi_gate_allow_q <= 1'b0;
                                    pending_reason_q <= REASON_WATCHDOG;
                                end
                            end

                            ST_STEP: begin
                                if (cmd_resume) begin
                                    dbg_state_q         <= ST_RUN;
                                    clk_cpu_ce_q        <= 1'b1;
                                    axi_gate_allow_q    <= 1'b1;
                                    step_rem_q          <= 32'd0;
                                    step_exact_no_axi_q <= 1'b0;
                                    halt_reason_q       <= REASON_NONE;
                                end else if (cmd_halt) begin
                                    dbg_state_q         <= ST_DRAIN;
                                    axi_gate_allow_q    <= 1'b0;
                                    step_exact_no_axi_q <= 1'b0;
                                    pending_reason_q    <= REASON_MANUAL;
                                end else if (!step_is_inst_q) begin
                                    // Cycle-step mode: exact N cycles when AXI is idle.
                                    if (step_rem_q <= 32'd1) begin
                                        step_rem_q          <= 32'd0;
                                        step_exact_no_axi_q <= 1'b0;
                                        if (step_exact_no_axi_q || (axi_quiesced && !mgmt_busy)) begin
                                            dbg_state_q      <= ST_HALTED;
                                            clk_cpu_ce_q     <= 1'b0;
                                            axi_gate_allow_q <= 1'b0;
                                            halt_reason_q    <= REASON_STEP_CYC;
                                        end else begin
                                            dbg_state_q      <= ST_DRAIN;
                                            axi_gate_allow_q <= 1'b0;
                                            pending_reason_q <= REASON_STEP_CYC;
                                        end
                                    end else begin
                                        step_rem_q <= step_rem_q - 32'd1;
                                        if (step_rem_q == 32'd2)
                                            axi_gate_allow_q <= 1'b0;
                                    end
                                end else begin
                                    // Instruction-step mode: stop on first new macro retirement
                                    // or safety cycle limit (deadlock protection).
                                    if (clk_cpu_ticked_q && retire_any) begin
                                        dbg_state_q      <= ST_DRAIN;
                                        axi_gate_allow_q <= 1'b0;
                                        pending_reason_q <= REASON_STEP_INST;
                                    end else if (clk_cpu_ticked_q && triple_hit) begin
                                        dbg_state_q      <= ST_DRAIN;
                                        axi_gate_allow_q <= 1'b0;
                                        pending_reason_q <= REASON_TRIPLE;
                                    end else if (clk_cpu_ticked_q && exc_hit) begin
                                        dbg_state_q      <= ST_DRAIN;
                                        axi_gate_allow_q <= 1'b0;
                                        pending_reason_q <= REASON_FAULT;
                                    end else if (step_rem_q <= 32'd1) begin
                                        dbg_state_q      <= ST_DRAIN;
                                        axi_gate_allow_q <= 1'b0;
                                        step_rem_q       <= 32'd0;
                                        pending_reason_q <= REASON_STEP_TIMEOUT;
                                    end else begin
                                        step_rem_q <= step_rem_q - 32'd1;
                                    end
                                end
                            end

                            ST_DRAIN: begin
                                axi_gate_allow_q <= 1'b0;
                                if (cmd_resume) begin
                                    dbg_state_q      <= ST_RUN;
                                    clk_cpu_ce_q     <= 1'b1;
                                    axi_gate_allow_q <= 1'b1;
                                    halt_reason_q    <= REASON_NONE;
                                end else if (axi_quiesced && !mgmt_busy) begin
                                    dbg_state_q   <= ST_HALTED;
                                    clk_cpu_ce_q  <= 1'b0;
                                    halt_reason_q <= pending_reason_q;
                                end else begin
                                    clk_cpu_ce_q <= 1'b1;
                                end
                            end

                            ST_HALTED: begin
                                if (cmd_resume) begin
                                    dbg_state_q         <= ST_RUN;
                                    clk_cpu_ce_q        <= 1'b1;
                                    axi_gate_allow_q    <= 1'b1;
                                    step_exact_no_axi_q <= 1'b0;
                                    halt_reason_q       <= REASON_NONE;
                                end else if (cmd_step_cycles) begin
                                    dbg_state_q    <= ST_STEP;
                                    clk_cpu_ce_q   <= 1'b1;
                                    step_rem_q     <= step_eff_cycles;
                                    step_is_inst_q <= 1'b0;
                                    halt_reason_q  <= REASON_NONE;
                                    if (step_eff_cycles == 32'd1 && no_axi_waiting && !mgmt_busy) begin
                                        axi_gate_allow_q    <= 1'b0;
                                        step_exact_no_axi_q <= 1'b1;
                                    end else begin
                                        axi_gate_allow_q    <= 1'b1;
                                        step_exact_no_axi_q <= 1'b0;
                                    end
                                end else if (cmd_step_inst) begin
                                    dbg_state_q         <= ST_STEP;
                                    clk_cpu_ce_q        <= 1'b1;
                                    axi_gate_allow_q    <= 1'b1;
                                    step_rem_q          <= (step_cnt_q == 32'd0) ? 32'd65536 : step_cnt_q;
                                    step_is_inst_q      <= 1'b1;
                                    step_exact_no_axi_q <= 1'b0;
                                    halt_reason_q       <= REASON_NONE;
                                end else begin
                                    clk_cpu_ce_q     <= 1'b0;
                                    axi_gate_allow_q <= 1'b0;
                                end
                            end

                            default: begin
                                dbg_state_q      <= ST_RUN;
                                clk_cpu_ce_q     <= 1'b1;
                                axi_gate_allow_q <= 1'b1;
                            end
                        endcase
                    end
                end
            end

            // -----------------------------------------------------------------
            // Register readback mux (registered into s_axi_rdata in z86_control)
            // -----------------------------------------------------------------
            always_comb begin : dbg_reg_read_mux
                case (reg_raddr)
                    4'h0: reg_rdata = {19'd0, cfg_wd_ignore_hlt_q, cfg_halt_on_fault_q,
                                       cfg_halt_on_triple_q, cfg_trace_cycle_q,
                                       cfg_trace_en_q, 8'd0};
                    4'h1: reg_rdata = {7'(TRACE_LOG2_DEPTH), 1'b1,
                                       wr_aw_inflight_q, rd_inflight_q,
                                       last_exc_vec_q, halt_reason_q,
                                       axi_idle_live,
                                       (dbg_state_q == ST_STEP),
                                       (dbg_state_q == ST_DRAIN),
                                       (dbg_state_q == ST_HALTED)};
                    4'h2: reg_rdata = {27'd0, dbg_sel_q};
                    4'h3: reg_rdata = dbg_data_q;
                    4'h4: reg_rdata = (dbg_state_q == ST_STEP) ? step_rem_q : step_cnt_q;
                    4'h5: reg_rdata = wd_limit_q;
                    4'h6: reg_rdata = bp0_eip_q;
                    4'h7: reg_rdata = {13'd0, bp0_on_fetch_q, bp0_cs_wild_q, bp0_en_q, bp0_cs_q};
                    4'h8: reg_rdata = bp1_eip_q;
                    4'h9: reg_rdata = {13'd0, bp1_on_fetch_q, bp1_cs_wild_q, bp1_en_q, bp1_cs_q};
                    4'ha: reg_rdata = exc_mask_q;
                    4'hb: reg_rdata = wd_cnt_q;
                    4'hc: reg_rdata = {trace_wrapped_q, 5'd0, 10'(trace_wr_ptr_q),
                                       6'd0, 10'(trace_rd_idx_q)};
                    4'hd: reg_rdata = trace_rdata_q[31:0];
                    4'he: reg_rdata = trace_rdata_q[63:32];
                    4'hf: reg_rdata = {24'd0, trace_rdata_q[71:64]};
                    default: reg_rdata = 32'd0;
                endcase
            end

            /* verilator lint_off UNUSEDSIGNAL */
            wire _unused_dbg = &{1'b0, cpu_faulted, cpu_ms_uip[15:14]};
            /* verilator lint_on UNUSEDSIGNAL */
        end
    endgenerate
endmodule
