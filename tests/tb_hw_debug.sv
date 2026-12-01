`timescale 1ns/1ps

// Self-checking unit testbench for z86_control + z86_hw_debug + z86_cpu_clock_gate.
// Verifies AXI4-safe BUFGCE freeze/resume, exact 1/N-cycle stepping, macro
// instruction stepping (normal & deadlock timeout), BP0/BP1 (CS:EIP, wildcard,
// fetch), retirement watchdog, exception/triple-fault triggers, 512x72 BRAM
// trace ring buffer (retire & cycle modes + wrap), indirect DBG_SEL/DBG_DATA
// readout while frozen, and run=0 emergency unfreeze for stop_and_drain.
module tb_hw_debug;
    localparam logic [7:0] REG_MAGIC          = 8'h00;
    localparam logic [7:0] REG_ABI            = 8'h04;
    localparam logic [7:0] REG_CONTROL        = 8'h08;
    localparam logic [7:0] REG_DBG_TRACE_IDX  = 8'ha0;
    localparam logic [7:0] REG_DBG_TRACE_LO   = 8'ha4;
    localparam logic [7:0] REG_DBG_TRACE_HI   = 8'ha8;
    localparam logic [7:0] REG_DBG_TRACE_EX   = 8'hac;
    localparam logic [7:0] REG_DBG_CTRL       = 8'hd0;
    localparam logic [7:0] REG_DBG_STATUS     = 8'hd4;
    localparam logic [7:0] REG_DBG_SEL        = 8'hd8;
    localparam logic [7:0] REG_DBG_DATA       = 8'hdc;
    localparam logic [7:0] REG_DBG_STEP_CNT   = 8'he0;
    localparam logic [7:0] REG_DBG_WATCHDOG   = 8'he4;
    localparam logic [7:0] REG_DBG_BP0_EIP    = 8'he8;
    localparam logic [7:0] REG_DBG_BP0_CTRL   = 8'hec;
    localparam logic [7:0] REG_DBG_BP1_EIP    = 8'hf0;
    localparam logic [7:0] REG_DBG_BP1_CTRL   = 8'hf4;
    localparam logic [7:0] REG_DBG_EXC_MASK   = 8'hf8;
    localparam logic [7:0] REG_DBG_WD_COUNT   = 8'hfc;

    logic aclk = 1'b0;
    always #5 aclk = ~aclk;

    logic aresetn = 1'b0;

    // AXI-Lite master signals into z86_control
    logic  [7:0] s_axi_awaddr = 8'd0;
    logic        s_axi_awvalid = 1'b0;
    wire         s_axi_awready;
    logic [31:0] s_axi_wdata = 32'd0;
    logic  [3:0] s_axi_wstrb = 4'h0;
    logic        s_axi_wvalid = 1'b0;
    wire         s_axi_wready;
    wire   [1:0] s_axi_bresp;
    wire         s_axi_bvalid;
    logic        s_axi_bready = 1'b0;
    logic  [7:0] s_axi_araddr = 8'd0;
    logic        s_axi_arvalid = 1'b0;
    wire         s_axi_arready;
    wire  [31:0] s_axi_rdata;
    wire   [1:0] s_axi_rresp;
    wire         s_axi_rvalid;
    logic        s_axi_rready = 1'b0;

    wire         run;
    wire         mgmt_busy;
    wire         dbg_reg_wr;
    wire   [3:0] dbg_reg_waddr;
    wire  [31:0] dbg_reg_wdata;
    wire   [3:0] dbg_reg_raddr;
    wire  [31:0] dbg_reg_rdata;

    wire         clk_cpu_ce;
    wire         clk_cpu;
    wire         dbg_frozen;

    // Mock CPU state (clocked ONLY on clk_cpu!)
    logic [31:0] mock_cycles;
    logic [31:0] mock_retired;
    logic [15:0] mock_cs;
    logic [31:0] mock_eip;
    logic  [2:0] mock_retire_valid;
    logic [31:0] mock_retire_pc0;
    logic        mock_event_valid;
    logic  [7:0] mock_event_vector;
    logic        mock_triple_fault;
    logic [15:0] mock_ms_uip;
    logic        mock_fetch_valid;
    logic [31:0] mock_fetch_pc;
    logic  [4:0] cpu_dbg_sel;
    logic [31:0] cpu_dbg_data;

    // Testbench controls for mock CPU behavior
    logic        tb_deadlock = 1'b0;
    logic        tb_gen_axi = 1'b0;
    logic        tb_inject_exc = 1'b0;
    logic  [7:0] tb_inject_vec = 8'd0;
    logic        tb_inject_triple = 1'b0;
    logic [15:0] tb_force_cs = 16'h1234;
    logic [31:0] tb_force_pc_base = 32'h0000_1000;
    logic        tb_load_pc = 1'b0;

    // Mock AXI master (in clk_cpu domain) -> hw_debug shim -> mock AXI slave (in aclk domain)
    logic        z86_arvalid, z86_awvalid, z86_wvalid, z86_wlast, z86_rready, z86_bready;
    wire         z86_arready, z86_awready, z86_wready, z86_rvalid, z86_bvalid;
    wire         bus_arvalid, bus_awvalid, bus_wvalid, bus_rready, bus_bready;
    logic        bus_arready, bus_awready, bus_wready, bus_rvalid, bus_rlast, bus_bvalid;

    z86_control u_ctrl (
        .aclk(aclk), .aresetn(aresetn),
        .s_axi_awaddr(s_axi_awaddr), .s_axi_awvalid(s_axi_awvalid), .s_axi_awready(s_axi_awready),
        .s_axi_wdata(s_axi_wdata), .s_axi_wstrb(s_axi_wstrb), .s_axi_wvalid(s_axi_wvalid), .s_axi_wready(s_axi_wready),
        .s_axi_bresp(s_axi_bresp), .s_axi_bvalid(s_axi_bvalid), .s_axi_bready(s_axi_bready),
        .s_axi_araddr(s_axi_araddr), .s_axi_arvalid(s_axi_arvalid), .s_axi_arready(s_axi_arready),
        .s_axi_rdata(s_axi_rdata), .s_axi_rresp(s_axi_rresp), .s_axi_rvalid(s_axi_rvalid), .s_axi_rready(s_axi_rready),
        .run(run), .memory_base(), .memory_size_out(), .guest_ram_size(),
        .video_run(), .video_freeze(), .video_mode(), .audio_boost(), .clock_rate_hz(),
        .debug_led(8'd0), .boot_stage(3'd5), .bios_loaded(1'b1), .first_instruction(1'b1),
        .post_code(8'h00), .post_write(1'b0),
        .cpu_cs(mock_cs), .cpu_eip(mock_eip),
        .request_count(32'd0), .read_beat_count(32'd0), .stall_cycle_count(32'd0), .response_error_count(32'd0),
        .video_width(12'd0), .video_height(12'd0), .video_frames(32'd0),
        .video_read_bursts(32'd0), .video_write_bursts(32'd0),
        .video_read_beats(32'd0), .video_write_beats(32'd0),
        .video_stall_cycles(32'd0), .video_error_count(32'd0), .video_source(2'd0),
        .bus_status(32'h7), .l2_hits(32'd0), .l2_misses(32'd0), .l2_fill_beats(32'd0), .l2_status(32'h0200_0007),
        .video_line_requests(32'd0), .video_line_completions(32'd0),
        .video_native_frames(32'd0), .video_outstanding_high_water(8'd0),
        .fdd_request(2'd0), .ide0_request(3'd0), .ide1_request(3'd0),
        .mgmt_address(), .mgmt_read(), .mgmt_readdata(16'd0), .mgmt_write(), .mgmt_writedata(),
        .kbd_tx_empty(1'b1), .mouse_tx_empty(1'b1), .kbd_host_cmd(9'd0), .mouse_host_cmd(9'd0),
        .kbd_data(), .kbd_data_valid(), .mouse_data(), .mouse_data_valid(),
        .kbd_host_cmd_clear(), .mouse_host_cmd_clear(),
        .mgmt_busy(mgmt_busy),
        .dbg_reg_wr(dbg_reg_wr), .dbg_reg_waddr(dbg_reg_waddr), .dbg_reg_wdata(dbg_reg_wdata),
        .dbg_reg_raddr(dbg_reg_raddr), .dbg_reg_rdata(dbg_reg_rdata)
    );

    z86_cpu_clock_gate u_gate (
        .clk_in(aclk),
        .ce(clk_cpu_ce),
        .clk_out(clk_cpu)
    );

    z86_hw_debug #(
        .ENABLE_HW_DEBUG(1'b1),
        .TRACE_LOG2_DEPTH(9)
    ) u_dbg (
        .aclk(aclk), .aresetn(aresetn), .run(run), .mgmt_busy(mgmt_busy),
        .reg_wr(dbg_reg_wr), .reg_waddr(dbg_reg_waddr), .reg_wdata(dbg_reg_wdata),
        .reg_raddr(dbg_reg_raddr), .reg_rdata(dbg_reg_rdata),
        .clk_cpu_ce(clk_cpu_ce), .dbg_frozen(dbg_frozen),
        .z86_arvalid(z86_arvalid), .z86_arready(z86_arready),
        .bus_arvalid(bus_arvalid), .bus_arready(bus_arready),
        .z86_awvalid(z86_awvalid), .z86_awready(z86_awready),
        .bus_awvalid(bus_awvalid), .bus_awready(bus_awready),
        .z86_wvalid(z86_wvalid), .z86_wlast(z86_wlast), .z86_wready(z86_wready),
        .bus_wvalid(bus_wvalid), .bus_wready(bus_wready),
        .bus_rvalid(bus_rvalid), .bus_rlast(bus_rlast),
        .z86_rready(z86_rready), .bus_rready(bus_rready), .z86_rvalid(z86_rvalid),
        .bus_bvalid(bus_bvalid), .z86_bready(z86_bready),
        .bus_bready(bus_bready), .z86_bvalid(z86_bvalid),
        .cpu_dbg_sel(cpu_dbg_sel), .cpu_dbg_data(cpu_dbg_data),
        .cpu_cs(mock_cs), .cpu_eip(mock_eip),
        .cpu_retire_valid(mock_retire_valid),
        .cpu_retire_pc0(mock_retire_pc0), .cpu_retire_pc1(32'd0), .cpu_retire_pc2(32'd0),
        .cpu_event_valid(mock_event_valid), .cpu_event_vector(mock_event_vector),
        .cpu_halted(1'b0), .cpu_faulted(1'b0), .cpu_triple_fault(mock_triple_fault),
        .cpu_ms_uip(mock_ms_uip), .cpu_fetch_valid(mock_fetch_valid), .cpu_fetch_pc(mock_fetch_pc)
    );

    // -------------------------------------------------------------------------
    // Mock CPU + AXI4 master running on GATED clk_cpu
    // -------------------------------------------------------------------------
    logic [1:0] rd_state;
    logic [1:0] wr_state;
    logic [1:0] wr_beat;
    logic [1:0] ret_div;

    always_comb begin
        unique case (cpu_dbg_sel)
            5'h00: cpu_dbg_data = 32'h1122_3344;
            5'h01: cpu_dbg_data = 32'h5566_7788;
            5'h08: cpu_dbg_data = mock_eip;
            5'h0a: cpu_dbg_data = {mock_cs, 16'h0020};
            5'h10: cpu_dbg_data = 32'h0010_0000;
            5'h1c: cpu_dbg_data = mock_cycles;
            5'h1d: cpu_dbg_data = mock_retired;
            default: cpu_dbg_data = {27'd0, cpu_dbg_sel};
        endcase
    end

    always_ff @(posedge clk_cpu) begin
        if (!aresetn || !run) begin
            mock_cycles       <= 32'd0;
            mock_retired      <= 32'd0;
            mock_cs           <= 16'h1234;
            mock_eip          <= 32'h0000_1000;
            mock_retire_valid <= 3'd0;
            mock_retire_pc0   <= 32'd0;
            mock_event_valid  <= 1'b0;
            mock_event_vector <= 8'd0;
            mock_triple_fault <= 1'b0;
            mock_ms_uip       <= 16'h0042;
            mock_fetch_valid  <= 1'b0;
            mock_fetch_pc     <= 32'h0000_1000;
            ret_div           <= 2'd0;
            rd_state          <= 2'd0;
            wr_state          <= 2'd0;
            wr_beat           <= 2'd0;
            z86_arvalid       <= 1'b0;
            z86_rready        <= 1'b0;
            z86_awvalid       <= 1'b0;
            z86_wvalid        <= 1'b0;
            z86_wlast         <= 1'b0;
            z86_bready        <= 1'b0;
        end else begin
            mock_cycles       <= mock_cycles + 32'd1;
            mock_retire_valid <= 3'd0;
            mock_event_valid  <= tb_inject_exc;
            mock_event_vector <= tb_inject_vec;
            mock_triple_fault <= tb_inject_triple;
            mock_ms_uip       <= 16'h0100 + {8'd0, mock_cycles[7:0]};
            mock_fetch_valid  <= 1'b1;

            if (tb_load_pc) begin
                mock_cs       <= tb_force_cs;
                mock_eip      <= tb_force_pc_base;
                mock_fetch_pc <= tb_force_pc_base;
            end else if (!tb_deadlock) begin
                ret_div <= ret_div + 2'd1;
                mock_fetch_pc <= mock_eip + 32'h10;
                if (ret_div == 2'd3) begin
                    mock_retire_valid <= 3'b001;
                    mock_retire_pc0   <= mock_eip;
                    mock_eip          <= mock_eip + 32'd4;
                    mock_retired      <= mock_retired + 32'd1;
                end
            end

            // AXI read burst generator (4 beats)
            case (rd_state)
                2'd0: if (tb_gen_axi) begin
                    z86_arvalid <= 1'b1;
                    rd_state    <= 2'd1;
                end
                2'd1: if (z86_arvalid && z86_arready) begin
                    z86_arvalid <= 1'b0;
                    z86_rready  <= 1'b1;
                    rd_state    <= 2'd2;
                end
                2'd2: if (z86_rvalid && z86_rready && bus_rlast) begin
                    z86_rready <= 1'b0;
                    rd_state   <= 2'd0;
                end
                default: rd_state <= 2'd0;
            endcase

            // AXI write burst generator (4 beats)
            case (wr_state)
                2'd0: if (tb_gen_axi) begin
                    z86_awvalid <= 1'b1;
                    z86_wvalid  <= 1'b1;
                    z86_wlast   <= 1'b0;
                    wr_beat     <= 2'd0;
                    wr_state    <= 2'd1;
                end
                2'd1: begin
                    if (z86_awvalid && z86_awready)
                        z86_awvalid <= 1'b0;
                    if (z86_wvalid && z86_wready) begin
                        if (z86_wlast) begin
                            z86_wvalid <= 1'b0;
                            z86_wlast  <= 1'b0;
                        end else begin
                            wr_beat   <= wr_beat + 2'd1;
                            z86_wlast <= (wr_beat == 2'd2);
                        end
                    end
                    if ((!z86_awvalid || z86_awready) &&
                        (!z86_wvalid || (z86_wready && z86_wlast))) begin
                        z86_bready <= 1'b1;
                        wr_state   <= 2'd2;
                    end
                end
                2'd2: if (z86_bvalid && z86_bready) begin
                    z86_bready <= 1'b0;
                    wr_state   <= 2'd0;
                end
                default: wr_state <= 2'd0;
            endcase
        end
    end

    // -------------------------------------------------------------------------
    // Mock AXI4 slave on ALWAYS-RUNNING aclk with backpressure & protocol checks
    // -------------------------------------------------------------------------
    logic [2:0] slv_rd_cnt;
    logic [2:0] slv_rd_delay;
    logic       slv_wr_aw_seen, slv_wr_w_seen;
    logic [2:0] slv_wr_delay;
    logic       prev_arvalid, prev_awvalid, prev_wvalid;

    always_ff @(posedge aclk) begin
        if (!aresetn) begin
            bus_arready    <= 1'b0;
            bus_awready    <= 1'b0;
            bus_wready     <= 1'b0;
            bus_rvalid     <= 1'b0;
            bus_rlast      <= 1'b0;
            bus_bvalid     <= 1'b0;
            slv_rd_cnt     <= 3'd0;
            slv_rd_delay   <= 3'd0;
            slv_wr_aw_seen <= 1'b0;
            slv_wr_w_seen  <= 1'b0;
            slv_wr_delay   <= 3'd0;
            prev_arvalid   <= 1'b0;
            prev_awvalid   <= 1'b0;
            prev_wvalid    <= 1'b0;
        end else begin
            // AXI4 stability assertions: VALID must NEVER drop without READY!
            if (prev_arvalid) assert (bus_arvalid) else $fatal(1, "AXI4 violation: ARVALID dropped before ARREADY");
            if (prev_awvalid) assert (bus_awvalid) else $fatal(1, "AXI4 violation: AWVALID dropped before AWREADY");
            if (prev_wvalid)  assert (bus_wvalid)  else $fatal(1, "AXI4 violation: WVALID dropped before WREADY");
            // Never present AXI requests while clk_cpu is gated!
            if (!clk_cpu_ce) begin
                assert (!bus_arvalid && !bus_awvalid && !bus_wvalid)
                    else $fatal(1, "AXI4 violation: active valid while clk_cpu is frozen");
            end

            prev_arvalid <= bus_arvalid && !bus_arready;
            prev_awvalid <= bus_awvalid && !bus_awready;
            prev_wvalid  <= bus_wvalid  && !bus_wready;

            // Periodic backpressure to exercise exposed-valid latches
            bus_arready <= (slv_rd_cnt == 3'd0) && (slv_rd_delay == 3'd0) && !bus_arready;
            bus_awready <= !slv_wr_aw_seen && !bus_awready;
            bus_wready  <= !slv_wr_w_seen;

            if (bus_arvalid && bus_arready) begin
                slv_rd_cnt   <= 3'd4;
                slv_rd_delay <= 3'd3;
            end else if (slv_rd_delay != 3'd0) begin
                slv_rd_delay <= slv_rd_delay - 3'd1;
            end else if (slv_rd_cnt != 3'd0) begin
                if (!bus_rvalid) begin
                    bus_rvalid <= 1'b1;
                    bus_rlast  <= (slv_rd_cnt == 3'd1);
                end else if (bus_rvalid && bus_rready) begin
                    slv_rd_cnt <= slv_rd_cnt - 3'd1;
                    if (slv_rd_cnt == 3'd1) begin
                        bus_rvalid <= 1'b0;
                        bus_rlast  <= 1'b0;
                    end else begin
                        bus_rlast  <= (slv_rd_cnt == 3'd2);
                    end
                end
            end

            if (bus_awvalid && bus_awready) slv_wr_aw_seen <= 1'b1;
            if (bus_wvalid && bus_wready && z86_wlast) slv_wr_w_seen <= 1'b1;
            if (slv_wr_aw_seen && slv_wr_w_seen && !bus_bvalid) begin
                if (slv_wr_delay < 3'd2) begin
                    slv_wr_delay <= slv_wr_delay + 3'd1;
                end else begin
                    bus_bvalid   <= 1'b1;
                    slv_wr_delay <= 3'd0;
                end
            end else if (bus_bvalid && bus_bready) begin
                bus_bvalid     <= 1'b0;
                slv_wr_aw_seen <= 1'b0;
                slv_wr_w_seen  <= 1'b0;
            end
        end
    end

    // -------------------------------------------------------------------------
    // AXI-Lite helper tasks
    // -------------------------------------------------------------------------
    task automatic axi_write(input logic [7:0] addr, input logic [31:0] data);
        @(negedge aclk);
        s_axi_awaddr  = addr;
        s_axi_awvalid = 1'b1;
        s_axi_wdata   = data;
        s_axi_wstrb   = 4'hf;
        s_axi_wvalid  = 1'b1;
        s_axi_bready  = 1'b1;
        fork
            begin
                do @(posedge aclk); while (!s_axi_awready);
                @(negedge aclk);
                s_axi_awvalid = 1'b0;
            end
            begin
                do @(posedge aclk); while (!s_axi_wready);
                @(negedge aclk);
                s_axi_wvalid = 1'b0;
            end
        join
        do @(posedge aclk); while (!s_axi_bvalid);
        @(negedge aclk);
        s_axi_bready = 1'b0;
    endtask

    task automatic axi_read(input logic [7:0] addr, output logic [31:0] data);
        @(negedge aclk);
        s_axi_araddr  = addr;
        s_axi_arvalid = 1'b1;
        s_axi_rready  = 1'b1;
        do @(posedge aclk); while (!s_axi_arready);
        @(negedge aclk);
        s_axi_arvalid = 1'b0;
        do @(posedge aclk); while (!s_axi_rvalid);
        data = s_axi_rdata;
        @(negedge aclk);
        s_axi_rready = 1'b0;
    endtask

    task automatic wait_halted(input int max_wait, output logic [31:0] st);
        int i;
        st = 32'd0;
        for (i = 0; i < max_wait; i++) begin
            axi_read(REG_DBG_STATUS, st);
            if (st[0]) return;
        end
        $fatal(1, "Timed out waiting for HALTED (status=%08x)", st);
    endtask

    task automatic dbg_read_sel(input logic [4:0] sel, output logic [31:0] val);
        logic [31:0] dummy;
        axi_write(REG_DBG_SEL, {27'd0, sel});
        axi_read(REG_DBG_SEL, dummy);
        axi_read(REG_DBG_DATA, val);
    endtask

    // -------------------------------------------------------------------------
    // Test sequence
    // -------------------------------------------------------------------------
    initial begin
        logic [31:0] v, st, c0, r0, lo, hi, ex;

        aresetn = 1'b0;
        repeat (5) @(posedge aclk);
        aresetn = 1'b1;
        repeat (2) @(posedge aclk);

        // 1. Magic, ABI 1.11, and HW_DEBUG_PRESENT
        axi_read(REG_MAGIC, v);
        assert (v == 32'h5a38_3630) else $fatal(1, "Bad magic %08x", v);
        axi_read(REG_ABI, v);
        assert (v == 32'h0001_000b) else $fatal(1, "Bad ABI %08x", v);
        axi_read(REG_DBG_STATUS, st);
        assert (st[24] == 1'b1 && st[31:25] == 7'd9) else $fatal(1, "Bad DBG_STATUS %08x", st);

        // Release CPU from reset (run = 1) with active AXI traffic
        tb_gen_axi = 1'b1;
        axi_write(REG_CONTROL, 32'd1);
        repeat (30) @(posedge aclk);

        // 2. Halt mid-AXI traffic and verify AXI drains cleanly before freeze
        axi_write(REG_DBG_CTRL, 32'h1); // CMD_HALT
        wait_halted(200, st);
        assert (st[3] == 1'b1 && st[7:4] == 4'd1 && st[19:16] == 4'd0 && st[23:20] == 4'd0)
            else $fatal(1, "Bad post-halt status %08x", st);
        c0 = mock_cycles;
        repeat (10) @(posedge aclk);
        assert (mock_cycles == c0) else $fatal(1, "CPU clock ticked while frozen!");

        // 3. Indirect DBG_SEL/DBG_DATA readout while frozen
        dbg_read_sel(5'h00, v);
        assert (v == 32'h1122_3344) else $fatal(1, "DBG_SEL EAX mismatch: %08x", v);
        dbg_read_sel(5'h10, v);
        assert (v == 32'h0010_0000) else $fatal(1, "DBG_SEL CR3 mismatch: %08x", v);
        dbg_read_sel(5'h1c, v);
        assert (v == c0) else $fatal(1, "DBG_SEL cycles mismatch: %08x vs %08x", v, c0);

        // 4. Exact 1-cycle and 5-cycle stepping (disable AXI traffic first for exact cycle check)
        tb_gen_axi = 1'b0;
        // Drain any held mock request by stepping 1 cycle if z86_arvalid/awvalid was waiting
        if (z86_arvalid || z86_awvalid || z86_wvalid) begin
            axi_write(REG_DBG_STEP_CNT, 32'd20);
            axi_write(REG_DBG_CTRL, 32'h4);
            wait_halted(200, st);
        end
        c0 = mock_cycles;
        axi_write(REG_DBG_STEP_CNT, 32'd1);
        axi_write(REG_DBG_CTRL, 32'h4); // CMD_STEP_CYCLES
        wait_halted(50, st);
        assert (st[7:4] == 4'd2) else $fatal(1, "STEP 1 wrong reason %0d", st[7:4]);
        assert (mock_cycles == c0 + 32'd1)
            else $fatal(1, "STEP 1 advanced by %0d cycles (expected 1)", mock_cycles - c0);

        c0 = mock_cycles;
        axi_write(REG_DBG_STEP_CNT, 32'd5);
        axi_write(REG_DBG_CTRL, 32'h4);
        wait_halted(50, st);
        assert (mock_cycles == c0 + 32'd5)
            else $fatal(1, "STEP 5 advanced by %0d cycles (expected 5)", mock_cycles - c0);

        // 5. STEP_INST: normal retirement AND deadlock safety timeout
        r0 = mock_retired;
        axi_write(REG_DBG_STEP_CNT, 32'd100);
        axi_write(REG_DBG_CTRL, 32'h8); // CMD_STEP_INST
        wait_halted(100, st);
        assert (st[7:4] == 4'd3 && mock_retired > r0)
            else $fatal(1, "STEP_INST normal failed: st=%08x r0=%0d r1=%0d", st, r0, mock_retired);

        tb_deadlock = 1'b1;
        r0 = mock_retired;
        axi_write(REG_DBG_STEP_CNT, 32'd12);
        axi_write(REG_DBG_CTRL, 32'h8); // CMD_STEP_INST under deadlock
        wait_halted(100, st);
        assert (st[7:4] == 4'd4 && mock_retired == r0)
            else $fatal(1, "STEP_INST timeout failed: st=%08x", st);
        tb_deadlock = 1'b0;

        // 6. Breakpoint 0 (CS:EIP retire match) and Breakpoint 1 (CS wildcard + ON_FETCH)
        axi_write(REG_DBG_BP0_EIP, mock_eip + 32'd24);
        axi_write(REG_DBG_BP0_CTRL, {13'd0, 1'b0, 1'b0, 1'b1, 16'h1234}); // en=1, cs=1234
        axi_write(REG_DBG_CTRL, 32'h2); // CMD_RESUME
        wait_halted(200, st);
        assert (st[7:4] == 4'd5) else $fatal(1, "BP0 failed: st=%08x", st);
        axi_write(REG_DBG_BP0_CTRL, 32'd0); // disable BP0

        axi_write(REG_DBG_BP1_EIP, mock_eip + 32'h20);
        axi_write(REG_DBG_BP1_CTRL, {13'd0, 1'b1, 1'b1, 1'b1, 16'h9999}); // en=1, wild=1, fetch=1
        axi_write(REG_DBG_CTRL, 32'h2); // CMD_RESUME
        wait_halted(200, st);
        assert (st[7:4] == 4'd6) else $fatal(1, "BP1 fetch/wildcard failed: st=%08x", st);
        axi_write(REG_DBG_BP1_CTRL, 32'd0); // disable BP1

        // 7. Retirement watchdog auto-freeze
        axi_write(REG_DBG_WATCHDOG, 32'd25);
        tb_deadlock = 1'b1;
        axi_write(REG_DBG_CTRL, 32'h2); // CMD_RESUME
        wait_halted(200, st);
        assert (st[7:4] == 4'd7) else $fatal(1, "Watchdog failed: st=%08x", st);
        tb_deadlock = 1'b0;
        axi_write(REG_DBG_WATCHDOG, 32'd0);

        // 8. Exception mask (#PF = 14) and triple-fault trigger
        axi_write(REG_DBG_EXC_MASK, 32'h0000_4000);
        axi_write(REG_DBG_CTRL, 32'h8000_0d00); // CFG_WRITE | TRACE_EN | HALT_TRIPLE | HALT_FAULT
        axi_write(REG_DBG_CTRL, 32'h2); // CMD_RESUME
        repeat (5) @(posedge aclk);
        tb_inject_vec = 8'd14;
        tb_inject_exc = 1'b1;
        @(posedge aclk);
        @(posedge aclk);
        tb_inject_exc = 1'b0;
        wait_halted(100, st);
        assert (st[7:4] == 4'd8 && st[15:8] == 8'd14)
            else $fatal(1, "Exception trigger failed: st=%08x", st);

        axi_write(REG_DBG_CTRL, 32'h2); // CMD_RESUME
        repeat (5) @(posedge aclk);
        tb_inject_triple = 1'b1;
        @(posedge aclk);
        @(posedge aclk);
        tb_inject_triple = 1'b0;
        wait_halted(100, st);
        assert (st[7:4] == 4'd9) else $fatal(1, "Triple-fault trigger failed: st=%08x", st);

        // Disable exc/triple triggers for trace wrap test
        axi_write(REG_DBG_CTRL, 32'h8000_0100); // CFG_WRITE | TRACE_EN

        // 9. 512-entry trace ring buffer wrap & readout + cycle-trace mode
        axi_write(REG_DBG_CTRL, 32'h10); // CMD_TRACE_CLEAR
        axi_write(REG_DBG_CTRL, 32'h2);  // CMD_RESUME
        // Run ~2200 cycles -> >550 retirements -> buffer wraps
        repeat (2300) @(posedge aclk);
        axi_write(REG_DBG_CTRL, 32'h1);  // CMD_HALT
        wait_halted(100, st);
        axi_read(REG_DBG_TRACE_IDX, v);
        assert (v[31] == 1'b1) else $fatal(1, "Trace ring buffer did not wrap: %08x", v);
        begin
            logic [8:0] last_slot;
            last_slot = v[24:16] - 9'd1;
            axi_write(REG_DBG_TRACE_IDX, {23'd0, last_slot});
            axi_read(REG_DBG_TRACE_IDX, v);
            axi_read(REG_DBG_TRACE_LO, lo);
            axi_read(REG_DBG_TRACE_HI, hi);
            axi_read(REG_DBG_TRACE_EX, ex);
            assert (hi[15:0] == 16'h1234 && hi[31] == 1'b0)
                else $fatal(1, "Bad retire trace entry: lo=%08x hi=%08x ex=%08x", lo, hi, ex);
        end

        // Cycle-trace mode check
        axi_write(REG_DBG_CTRL, 32'h8000_0300); // CFG_WRITE | TRACE_EN | TRACE_CYCLE
        axi_write(REG_DBG_CTRL, 32'h10);        // CMD_TRACE_CLEAR
        axi_write(REG_DBG_STEP_CNT, 32'd4);
        axi_write(REG_DBG_CTRL, 32'h4);         // STEP 4 cycles
        wait_halted(100, st);
        axi_read(REG_DBG_TRACE_IDX, v);
        assert (v[24:16] == 9'd4) else $fatal(1, "Cycle-trace expected 4 entries, got %0d", v[24:16]);
        axi_write(REG_DBG_TRACE_IDX, 32'd0);
        axi_read(REG_DBG_TRACE_IDX, v);
        axi_read(REG_DBG_TRACE_HI, hi);
        assert (hi[31] == 1'b1) else $fatal(1, "Cycle-trace entry missing cyc_flag: hi=%08x", hi);

        // 10. Emergency unfreeze on run=0 (stop_and_drain safety)
        assert (st[0] == 1'b1 && clk_cpu_ce == 1'b0);
        axi_write(REG_CONTROL, 32'd0);
        repeat (4) @(posedge aclk);
        axi_read(REG_DBG_STATUS, st);
        assert (st[0] == 1'b0 && clk_cpu_ce == 1'b1)
            else $fatal(1, "run=0 did not unfreeze clk_cpu: st=%08x ce=%0b", st, clk_cpu_ce);

        $display("PASS tb_hw_debug (all 10 BUFGCE hardware debugger checks passed)");
        $finish;
    end
endmodule
