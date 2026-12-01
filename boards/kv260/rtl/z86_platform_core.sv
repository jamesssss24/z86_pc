module z86_platform_core (
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 aclk CLK" *)
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME aclk, ASSOCIATED_BUSIF m_axi:scanout_axi, ASSOCIATED_RESET aresetn, FREQ_HZ 99999001" *)
    input  wire         aclk,
    (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 aresetn RST" *)
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME aresetn, POLARITY ACTIVE_LOW" *)
    input  wire         aresetn,
    input  wire         run,
    input  wire [39:0]  memory_base,
    input  wire [31:0]  memory_size,
    input  wire  [1:0]  guest_ram_size,
    input  wire         video_run,
    input  wire         video_freeze,
    input  wire  [4:0]  video_mode,
    input  wire  [1:0]  audio_boost,
    input  wire [27:0]  clock_rate_hz,
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 video_clk CLK" *)
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME video_clk, FREQ_HZ 150000000" *)
    input  wire         video_clk,
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 audio_clk CLK" *)
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME audio_clk, ASSOCIATED_BUSIF audio_axis, ASSOCIATED_RESET audio_aresetn" *)
    input  wire         audio_clk,
    (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 audio_aresetn RST" *)
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME audio_aresetn, POLARITY ACTIVE_LOW" *)
    input  wire         audio_aresetn,
    output wire  [7:0]  debug_led,
    output wire  [2:0]  boot_stage,
    output wire         bios_loaded,
    output wire         first_instruction,
    output wire  [7:0]  post_code,
    output wire         post_write,
    output wire [15:0]  cpu_cs,
    output wire [31:0]  cpu_eip,
    output wire [31:0]  request_count,
    output wire [31:0]  read_beat_count,
    output wire [31:0]  stall_cycle_count,
    output wire [31:0]  response_error_count,
    output wire [11:0]  video_width,
    output wire [11:0]  video_height,
    output wire [31:0]  video_frames,
    output wire [31:0]  video_read_bursts,
    output wire [31:0]  video_write_bursts,
    output wire [31:0]  video_read_beats,
    output wire [31:0]  video_write_beats,
    output wire [31:0]  video_stall_cycles,
    output wire [31:0]  video_error_count,
    output wire  [1:0]  video_source,
    output wire [31:0] bus_status,
    output wire [31:0] l2_hits, l2_misses, l2_fill_beats, l2_status,
    output wire [31:0]  video_line_requests,
    output wire [31:0]  video_line_completions,
    output wire [31:0]  video_native_frames,
    output wire  [7:0]  video_outstanding_high_water,
    output wire  [1:0]  fdd_request,
    output wire  [2:0]  ide0_request,
    output wire  [2:0]  ide1_request,
    input  wire [15:0]  mgmt_address,
    input  wire         mgmt_read,
    output wire [15:0]  mgmt_readdata,
    input  wire         mgmt_write,
    input  wire [15:0]  mgmt_writedata,
    input  wire  [7:0]  kbd_data,
    input  wire         kbd_data_valid,
    input  wire  [7:0]  mouse_data,
    input  wire         mouse_data_valid,
    output wire         kbd_tx_empty,
    output wire         mouse_tx_empty,
    output wire  [8:0]  kbd_host_cmd,
    output wire  [8:0]  mouse_host_cmd,
    input  wire         kbd_host_cmd_clear,
    input  wire         mouse_host_cmd_clear,
    input  wire         mgmt_busy,
    input  wire         dbg_reg_wr,
    input  wire  [3:0]  dbg_reg_waddr,
    input  wire [31:0]  dbg_reg_wdata,
    input  wire  [3:0]  dbg_reg_raddr,
    output wire [31:0]  dbg_reg_rdata,

    output wire [7:0]   video_r,
    output wire [7:0]   video_g,
    output wire [7:0]   video_b,
    output wire         video_hs,
    output wire         video_vs,
    output wire         video_de,

    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 audio_axis TDATA" *)
    output wire [31:0]  audio_axis_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 audio_axis TID" *)
    output wire  [7:0]  audio_axis_tid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 audio_axis TVALID" *)
    output wire         audio_axis_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 audio_axis TREADY" *)
    input  wire         audio_axis_tready,

    output wire [5:0]   scanout_axi_arid,
    output wire [48:0]  scanout_axi_araddr,
    output wire         scanout_axi_aruser,
    output wire  [7:0]  scanout_axi_arlen,
    output wire  [2:0]  scanout_axi_arsize,
    output wire  [1:0]  scanout_axi_arburst,
    output wire         scanout_axi_arlock,
    output wire  [3:0]  scanout_axi_arcache,
    output wire  [2:0]  scanout_axi_arprot,
    output wire  [3:0]  scanout_axi_arqos,
    output wire         scanout_axi_arvalid,
    input  wire         scanout_axi_arready,
    input  wire [5:0]   scanout_axi_rid,
    input  wire [127:0] scanout_axi_rdata,
    input  wire  [1:0]  scanout_axi_rresp,
    input  wire         scanout_axi_rlast,
    input  wire         scanout_axi_rvalid,
    output wire         scanout_axi_rready,

    output wire [0:0]   m_axi_awid,
    output wire [39:0]  m_axi_awaddr,
    output wire  [7:0]  m_axi_awlen,
    output wire  [2:0]  m_axi_awsize,
    output wire  [1:0]  m_axi_awburst,
    output wire         m_axi_awlock,
    output wire  [3:0]  m_axi_awcache,
    output wire  [2:0]  m_axi_awprot,
    output wire  [3:0]  m_axi_awqos,
    output wire         m_axi_awvalid,
    input  wire         m_axi_awready,
    output wire [127:0] m_axi_wdata,
    output wire [15:0]  m_axi_wstrb,
    output wire         m_axi_wlast,
    output wire         m_axi_wvalid,
    input  wire         m_axi_wready,
    input  wire [0:0]   m_axi_bid,
    input  wire  [1:0]  m_axi_bresp,
    input  wire         m_axi_bvalid,
    output wire         m_axi_bready,
    output wire [0:0]   m_axi_arid,
    output wire [39:0]  m_axi_araddr,
    output wire  [7:0]  m_axi_arlen,
    output wire  [2:0]  m_axi_arsize,
    output wire  [1:0]  m_axi_arburst,
    output wire         m_axi_arlock,
    output wire  [3:0]  m_axi_arcache,
    output wire  [2:0]  m_axi_arprot,
    output wire  [3:0]  m_axi_arqos,
    output wire         m_axi_arvalid,
    input  wire         m_axi_arready,
    input  wire [0:0]   m_axi_rid,
    input  wire [127:0] m_axi_rdata,
    input  wire  [1:0]  m_axi_rresp,
    input  wire         m_axi_rlast,
    input  wire         m_axi_rvalid,
    output wire         m_axi_rready
);

wire core_reset;
wire scanout_memory_idle, cpu_memory_idle;
wire clk_cpu;
wire clk_cpu_ce;
wire dbg_frozen;
wire  [1:0] pc_fdd_request;
wire  [2:0] pc_ide0_request;
wire  [2:0] pc_ide1_request;
wire        ps2_kbd_tx_empty;
wire        ps2_mouse_tx_empty;
wire  [4:0] cpu_dbg_sel;
wire [31:0] cpu_dbg_data;
wire  [2:0] cpu_dbg_retire_valid;
wire [31:0] cpu_dbg_retire_pc0;
wire [31:0] cpu_dbg_retire_pc1;
wire [31:0] cpu_dbg_retire_pc2;
wire        cpu_dbg_event_valid;
wire  [7:0] cpu_dbg_event_vector;
wire        cpu_dbg_halted;
wire        cpu_dbg_faulted;
wire        cpu_dbg_triple_fault;
wire [15:0] cpu_dbg_ms_uip;
wire        cpu_dbg_fetch_valid;
wire [31:0] cpu_dbg_fetch_pc;

assign core_reset = !aresetn || !run;
assign bus_status = {5'd0, z86_bus_debug, scanout_memory_idle, 1'b1, cpu_memory_idle};
assign fdd_request    = dbg_frozen ? 2'd0 : pc_fdd_request;
assign ide0_request   = dbg_frozen ? 3'd0 : pc_ide0_request;
assign ide1_request   = dbg_frozen ? 3'd0 : pc_ide1_request;
assign kbd_tx_empty   = dbg_frozen ? 1'b0 : ps2_kbd_tx_empty;
assign mouse_tx_empty = dbg_frozen ? 1'b0 : ps2_mouse_tx_empty;

z86_cpu_clock_gate cpu_clk_gate (
    .clk_in(aclk),
    .ce(clk_cpu_ce),
    .clk_out(clk_cpu)
);

wire [31:0] mem0_addr, mem0_din, mem0_dout;
wire  [3:0] mem0_be;
wire        mem0_line_read;
wire mem0_valid, mem0_write, mem0_ready, mem0_resp_valid;
wire [127:0] mem0_line_dout;
wire mem0_line_resp_valid;
wire [31:0] mem1_addr, mem1_din, mem1_dout;
wire  [3:0] mem1_be;
wire mem1_valid, mem1_write, mem1_ready, mem1_resp_valid;
wire [28:0] aux_addr;
wire [63:0] aux_din, aux_dout;
wire  [7:0] aux_be;
wire aux_rd, aux_we, aux_busy, aux_dout_ready;
wire pc_video_ce, pc_video_de, pc_video_hs, pc_video_vs;
wire [7:0] pc_video_r, pc_video_g, pc_video_b;
wire pc_scanline_req, pc_scanline_ready, pc_scanline_frame_start;
wire [10:0] pc_scanline_y;
wire [10:0] pc_scanline_width, pc_scanline_height;
wire [31:0] pc_native_frames;
wire pc_scanline_done;
wire [19:0] pc_fb_start_addr;
wire [8:0] pc_fb_width, pc_fb_stride;
wire [10:0] pc_fb_height;
wire [3:0] pc_fb_flags;
wire pc_fb_off;
wire [7:0] pc_fb_pal_addr;
wire [17:0] pc_fb_pal_data;
wire pc_fb_pal_write;
wire scanout_v_retrace;
wire [11:0] scanout_v_retrace_count;
wire [31:0] scanout_underflow_count;
wire [31:0] scanout_line_requests, scanout_line_completions;
wire [7:0] scanout_outstanding_high_water;
wire [1:0] scanout_source;
wire scanout_underflow, scanout_axi_error;

// The ZynqMP HP port uses 49-bit addresses and a 1-bit address user field.
assign scanout_axi_aruser = 1'b0;
wire ps2_kbd_clk, ps2_kbd_dat, ps2_kbd_clk_fb, ps2_kbd_dat_fb;
wire ps2_mouse_clk, ps2_mouse_dat, ps2_mouse_clk_fb, ps2_mouse_dat_fb;
wire [8:0] sample_cms_l, sample_cms_r;
wire [15:0] sample_sb_l, sample_sb_r, sample_opl_l, sample_opl_r;
wire speaker_out, sound_sbp;
wire [4:0] vol_master_l, vol_master_r, vol_voice_l, vol_voice_r;
wire [4:0] vol_midi_l, vol_midi_r;
wire [1:0] vol_spk;
wire [15:0] mixed_audio_l, mixed_audio_r;
wire [35:0] audio_controls;
wire audio_run, audio_sbp;
wire [1:0] audio_boost_sync, audio_vol_spk;
wire [4:0] audio_vol_master_l, audio_vol_master_r;
wire [4:0] audio_vol_voice_l, audio_vol_voice_r;
wire [4:0] audio_vol_midi_l, audio_vol_midi_r;
reg [11:0] ps2_divider;
reg ps2_clock;

wire pc_packed_enable = !pc_fb_flags[2] && |pc_fb_flags[1:0] &&
    !pc_fb_off;
// The packed ET4000 aperture owns the final 8 MiB of the CMA allocation.
// Expressing it relative to memory_size keeps this Vivado block-design
// reference module in Verilog syntax while matching z86_memory_map.h.
wire [39:0] pc_packed_base = memory_base + {8'd0, memory_size} -
    40'h0000800000 +
    {18'd0, pc_fb_start_addr, 2'b00};
wire [11:0] pc_packed_width_full = pc_fb_flags[1:0] == 2'd3 ? 12'd640 :
    {pc_fb_width, 3'b000};
wire [10:0] pc_packed_width = pc_packed_width_full > 12'd1024 ?
    11'd1024 : pc_packed_width_full[10:0];
wire [10:0] pc_packed_height_half = pc_fb_height >> 1;
wire [10:0] pc_packed_height_full = pc_fb_flags[3] ?
    pc_packed_height_half : pc_fb_height;
wire [10:0] pc_packed_height = pc_packed_height_full > 11'd1024 ?
    11'd1024 : pc_packed_height_full;
wire [15:0] pc_packed_stride = {4'd0, pc_fb_stride, 3'b000};
wire [1:0] pc_packed_format = pc_fb_flags[1:0] == 2'd3 ? 2'd2 :
    pc_fb_flags[1:0] == 2'd2 ? 2'd0 : 2'd1;

always @(posedge clk_cpu) begin
    if (core_reset) begin
        ps2_divider <= 12'd0;
        ps2_clock <= 1'b0;
    end else if (ps2_divider == 12'd3999) begin
        ps2_divider <= 12'd0;
        ps2_clock <= ~ps2_clock;
    end else begin
        ps2_divider <= ps2_divider + 1'b1;
    end
end

z86_ps2_device ps2_keyboard (
    .clk_sys(clk_cpu), .reset(core_reset), .wdata(kbd_data),
    .we(kbd_data_valid), .ps2_clk(ps2_clock),
    .ps2_clk_out(ps2_kbd_clk), .ps2_dat_out(ps2_kbd_dat),
    .tx_empty(ps2_kbd_tx_empty), .ps2_clk_in(ps2_kbd_clk_fb),
    .ps2_dat_in(ps2_kbd_dat_fb), .rdata(kbd_host_cmd),
    .rd(kbd_host_cmd_clear)
);

z86_ps2_device ps2_mouse (
    .clk_sys(clk_cpu), .reset(core_reset), .wdata(mouse_data),
    .we(mouse_data_valid), .ps2_clk(ps2_clock),
    .ps2_clk_out(ps2_mouse_clk), .ps2_dat_out(ps2_mouse_dat),
    .tx_empty(ps2_mouse_tx_empty), .ps2_clk_in(ps2_mouse_clk_fb),
    .ps2_dat_in(ps2_mouse_dat_fb), .rdata(mouse_host_cmd),
    .rd(mouse_host_cmd_clear)
);

wire         z86_memory_reset_n;
wire [39:0]  z86_memory_base;
wire         z86_cache_invalidate;
wire         z86_cache_ready;
wire         z86_memory_idle;
wire         z86_coherent_available;
wire         z86_coherent_valid;
wire         z86_coherent_ready;
wire         z86_coherent_write;
wire [31:0]  z86_coherent_address;
wire [2:0]   z86_coherent_size;
wire [127:0] z86_coherent_data;
wire [15:0]  z86_coherent_mask;
wire         z86_coherent_response_valid;
wire [127:0] z86_coherent_response_data;
wire [31:0]  z86_l2_hits;
wire [31:0]  z86_l2_misses;
wire [31:0]  z86_l2_fill_beats;
wire [31:0]  z86_l2_read_beats;
wire [31:0]  z86_l2_errors;
wire [23:0]  z86_bus_debug;
wire [0:0]   z86_m_axi_awid;
wire [39:0]  z86_m_axi_awaddr;
wire [7:0]   z86_m_axi_awlen;
wire [2:0]   z86_m_axi_awsize;
wire [1:0]   z86_m_axi_awburst;
wire         z86_m_axi_awlock;
wire [3:0]   z86_m_axi_awcache;
wire [2:0]   z86_m_axi_awprot;
wire [3:0]   z86_m_axi_awqos;
wire         z86_m_axi_awvalid;
wire         z86_m_axi_awready;
wire [127:0] z86_m_axi_wdata;
wire [15:0]  z86_m_axi_wstrb;
wire         z86_m_axi_wlast;
wire         z86_m_axi_wvalid;
wire         z86_m_axi_wready;
wire [0:0]   z86_m_axi_bid;
wire [1:0]   z86_m_axi_bresp;
wire         z86_m_axi_bvalid;
wire         z86_m_axi_bready;
wire [0:0]   z86_m_axi_arid;
wire [39:0]  z86_m_axi_araddr;
wire [7:0]   z86_m_axi_arlen;
wire [2:0]   z86_m_axi_arsize;
wire [1:0]   z86_m_axi_arburst;
wire         z86_m_axi_arlock;
wire [3:0]   z86_m_axi_arcache;
wire [2:0]   z86_m_axi_arprot;
wire [3:0]   z86_m_axi_arqos;
wire         z86_m_axi_arvalid;
wire         z86_m_axi_arready;
wire [0:0]   z86_m_axi_rid;
wire [127:0] z86_m_axi_rdata;
wire [1:0]   z86_m_axi_rresp;
wire         z86_m_axi_rlast;
wire         z86_m_axi_rvalid;
wire         z86_m_axi_rready;
system #(
    .SYS_FREQ(100_000_000),
    .DCACHE_SET_BITS(7),
    .ICACHE_SET_BITS(7),
    .ENABLE_X87(1'b1),
    .ENABLE_CMS(1'b0),
    .VGA_USE_URAM(1'b1),
    .VGA_ONDEMAND_SCANOUT(1'b1)
) pc (
    .clk_sys(clk_cpu),
    .reset(core_reset),
    .hps_apply_reset(1'b0),
    .clock_rate(clock_rate_hz),
    .floppy_wp(2'b00),
    .joystick_dis(2'b11),
    .joystick_dig_1(14'd0),
    .joystick_dig_2(14'd0),
    .joystick_ana_1(16'd0),
    .joystick_ana_2(16'd0),
    .joystick_mode(2'd0),
    .joystick_timed(2'd0),
    .fdd_request(pc_fdd_request),
    .ide0_request(pc_ide0_request),
    .ide1_request(pc_ide1_request),
    .mgmt_address(mgmt_address),
    .mgmt_read(mgmt_read),
    .mgmt_readdata(mgmt_readdata),
    .mgmt_write(mgmt_write),
    .mgmt_writedata(mgmt_writedata),

    .z86_memory_reset_n(z86_memory_reset_n),
    .z86_memory_base(z86_memory_base),
    .z86_cache_invalidate(z86_cache_invalidate),
    .z86_cache_ready(z86_cache_ready),
    .z86_memory_idle(z86_memory_idle),
    .z86_coherent_available(z86_coherent_available),
    .z86_coherent_valid(z86_coherent_valid),
    .z86_coherent_ready(z86_coherent_ready),
    .z86_coherent_write(z86_coherent_write),
    .z86_coherent_address(z86_coherent_address),
    .z86_coherent_size(z86_coherent_size),
    .z86_coherent_data(z86_coherent_data),
    .z86_coherent_mask(z86_coherent_mask),
    .z86_coherent_response_valid(z86_coherent_response_valid),
    .z86_coherent_response_data(z86_coherent_response_data),
    .z86_l2_hits(z86_l2_hits),
    .z86_l2_misses(z86_l2_misses),
    .z86_l2_fill_beats(z86_l2_fill_beats),
    .z86_l2_read_beats(z86_l2_read_beats),
    .z86_l2_errors(z86_l2_errors),
    .z86_bus_debug(z86_bus_debug),
    .z86_m_axi_awid(z86_m_axi_awid),
    .z86_m_axi_awaddr(z86_m_axi_awaddr),
    .z86_m_axi_awlen(z86_m_axi_awlen),
    .z86_m_axi_awsize(z86_m_axi_awsize),
    .z86_m_axi_awburst(z86_m_axi_awburst),
    .z86_m_axi_awlock(z86_m_axi_awlock),
    .z86_m_axi_awcache(z86_m_axi_awcache),
    .z86_m_axi_awprot(z86_m_axi_awprot),
    .z86_m_axi_awqos(z86_m_axi_awqos),
    .z86_m_axi_awvalid(z86_m_axi_awvalid),
    .z86_m_axi_awready(z86_m_axi_awready),
    .z86_m_axi_wdata(z86_m_axi_wdata),
    .z86_m_axi_wstrb(z86_m_axi_wstrb),
    .z86_m_axi_wlast(z86_m_axi_wlast),
    .z86_m_axi_wvalid(z86_m_axi_wvalid),
    .z86_m_axi_wready(z86_m_axi_wready),
    .z86_m_axi_bid(z86_m_axi_bid),
    .z86_m_axi_bresp(z86_m_axi_bresp),
    .z86_m_axi_bvalid(z86_m_axi_bvalid),
    .z86_m_axi_bready(z86_m_axi_bready),
    .z86_m_axi_arid(z86_m_axi_arid),
    .z86_m_axi_araddr(z86_m_axi_araddr),
    .z86_m_axi_arlen(z86_m_axi_arlen),
    .z86_m_axi_arsize(z86_m_axi_arsize),
    .z86_m_axi_arburst(z86_m_axi_arburst),
    .z86_m_axi_arlock(z86_m_axi_arlock),
    .z86_m_axi_arcache(z86_m_axi_arcache),
    .z86_m_axi_arprot(z86_m_axi_arprot),
    .z86_m_axi_arqos(z86_m_axi_arqos),
    .z86_m_axi_arvalid(z86_m_axi_arvalid),
    .z86_m_axi_arready(z86_m_axi_arready),
    .z86_m_axi_rid(z86_m_axi_rid),
    .z86_m_axi_rdata(z86_m_axi_rdata),
    .z86_m_axi_rresp(z86_m_axi_rresp),
    .z86_m_axi_rlast(z86_m_axi_rlast),
    .z86_m_axi_rvalid(z86_m_axi_rvalid),
    .z86_m_axi_rready(z86_m_axi_rready),
    .ext_mem_busy(1'b0),
    .ext_mem0_addr(mem0_addr),
    .ext_mem0_din(mem0_din),
    .ext_mem0_dout(mem0_dout),
    .ext_mem0_resp_valid(mem0_resp_valid),
    .ext_mem0_line_dout(mem0_line_dout),
    .ext_mem0_line_resp_valid(mem0_line_resp_valid),
    .ext_mem0_be(mem0_be),
    .ext_mem0_burstcount(),
    .ext_mem0_line_read(mem0_line_read),
    .ext_mem0_ready(mem0_ready),
    .ext_mem0_valid(mem0_valid),
    .ext_mem0_write(mem0_write),
    .ext_mem1_addr(mem1_addr),
    .ext_mem1_din(mem1_din),
    .ext_mem1_dout(mem1_dout),
    .ext_mem1_resp_valid(mem1_resp_valid),
    .ext_mem1_be(mem1_be),
    .ext_mem1_burstcount(),
    .ext_mem1_ready(mem1_ready),
    .ext_mem1_valid(mem1_valid),
    .ext_mem1_write(mem1_write),

    .ddram_busy(aux_busy),
    .ddram_burstcnt(),
    .ddram_addr(aux_addr),
    .ddram_dout(aux_dout),
    .ddram_dout_ready(aux_dout_ready),
    .ddram_rd(aux_rd),
    .ddram_din(aux_din),
    .ddram_be(aux_be),
    .ddram_we(aux_we),

    .ioctl_download(1'b0),
    .ioctl_index(16'd0),
    .ioctl_wr(1'b0),
    .ioctl_addr(27'd0),
    .ioctl_dout(16'd0),
    .img_mounted(1'b0),
    .img_readonly(1'b0),
    .img_size(64'd0),
    .img_ack(1'b0),
    .img_buff_din(16'd0),
    .ps2_mouseclk_in(ps2_mouse_clk),
    .ps2_mousedat_in(ps2_mouse_dat),
    .ps2_mouseclk_out(ps2_mouse_clk_fb),
    .ps2_mousedat_out(ps2_mouse_dat_fb),
    .ps2_kbclk_in(ps2_kbd_clk),
    .ps2_kbdat_in(ps2_kbd_dat),
    .ps2_kbclk_out(ps2_kbd_clk_fb),
    .ps2_kbdat_out(ps2_kbd_dat_fb),
    .mouse_data(8'd0),
    .mouse_data_valid(1'b0),
    .mouse_host_cmd_clear(1'b0),
    .bootcfg(6'd0),
    .ram_size(guest_ram_size),
    .uma_ram(1'b0),
    .cpu_speed_osd(2'd0),
    // Preserve native VGA timing (notably 70 Hz DOS modes). The shared
    // DisplayPort scanout independently emits fixed 1080p60 and permits tearing.
    .video_f60(1'b0),
    .video_border(1'b0),
    .video_scanline_req(pc_scanline_req),
    .video_scanline_ready(pc_scanline_ready),
    .video_scanline_frame_start(pc_scanline_frame_start),
    .video_scanline_y(pc_scanline_y),
    .video_scanline_width(pc_scanline_width),
    .video_scanline_height(pc_scanline_height),
    .video_native_frames(pc_native_frames),
    .video_scanline_done(pc_scanline_done),
    .video_ce(pc_video_ce),
    .video_blank_n(pc_video_de),
    .video_hsync(pc_video_hs),
    .video_vsync(pc_video_vs),
    .video_r(pc_video_r),
    .video_g(pc_video_g),
    .video_b(pc_video_b),
    .video_start_addr(pc_fb_start_addr),
    .video_width(pc_fb_width),
    .video_height(pc_fb_height),
    .video_stride(pc_fb_stride),
    .video_flags(pc_fb_flags),
    .video_off(pc_fb_off),
    .video_pal_a(pc_fb_pal_addr),
    .video_pal_d(pc_fb_pal_data),
    .video_pal_we(pc_fb_pal_write),
    .clk_audio(audio_clk),
    .sound_fm_mode(1'b1),
    .sound_cms_en(1'b0),
    .sample_cms_l(sample_cms_l),
    .sample_cms_r(sample_cms_r),
    .sample_sb_l(sample_sb_l),
    .sample_sb_r(sample_sb_r),
    .sample_opl_l(sample_opl_l),
    .sample_opl_r(sample_opl_r),
    .speaker_out(speaker_out),
    .sbp(sound_sbp),
    .vol_master_l(vol_master_l),
    .vol_master_r(vol_master_r),
    .vol_voice_l(vol_voice_l),
    .vol_voice_r(vol_voice_r),
    .vol_midi_l(vol_midi_l),
    .vol_midi_r(vol_midi_r),
    .vol_spk(vol_spk),

    .debug_boot_stage(boot_stage),
    .debug_bios_loaded(bios_loaded),
    .debug_first_instruction(first_instruction),
    .debug_post_code(post_code),
    .debug_post_write(post_write),
    .cpu_cs(cpu_cs),
    .cpu_eip(cpu_eip),
    .dbg_sel(cpu_dbg_sel),
    .dbg_data(cpu_dbg_data),
    .dbg_retire_valid(cpu_dbg_retire_valid),
    .dbg_retire_pc0(cpu_dbg_retire_pc0),
    .dbg_retire_pc1(cpu_dbg_retire_pc1),
    .dbg_retire_pc2(cpu_dbg_retire_pc2),
    .dbg_event_valid(cpu_dbg_event_valid),
    .dbg_event_vector(cpu_dbg_event_vector),
    .dbg_halted(cpu_dbg_halted),
    .dbg_faulted(cpu_dbg_faulted),
    .dbg_triple_fault(cpu_dbg_triple_fault),
    .dbg_ms_uip(cpu_dbg_ms_uip),
    .dbg_fetch_valid(cpu_dbg_fetch_valid),
    .dbg_fetch_pc(cpu_dbg_fetch_pc)
);

// These controls change only on reset or mixer/control writes.  Synchronize
// them into the audio domain rather than allowing timing paths directly from
// the 100 MHz system domain into the audio datapath.
synchronizer #(.DATA_WIDTH(36)) audio_control_sync (
    .clk(audio_clk),
    .in({run, audio_boost, sound_sbp, vol_spk,
         vol_master_l, vol_master_r, vol_voice_l, vol_voice_r,
         vol_midi_l, vol_midi_r}),
    .out(audio_controls)
);
assign {audio_run, audio_boost_sync, audio_sbp, audio_vol_spk,
        audio_vol_master_l, audio_vol_master_r,
        audio_vol_voice_l, audio_vol_voice_r,
        audio_vol_midi_l, audio_vol_midi_r} = audio_controls;

z86_audio_mixer audio_mixer (
    .clk(audio_clk), .reset(!audio_aresetn || !audio_run),
    .speaker_out(speaker_out), .sbp(audio_sbp), .vol_spk(audio_vol_spk),
    .vol_master_l(audio_vol_master_l), .vol_master_r(audio_vol_master_r),
    .vol_voice_l(audio_vol_voice_l), .vol_voice_r(audio_vol_voice_r),
    .vol_midi_l(audio_vol_midi_l), .vol_midi_r(audio_vol_midi_r),
    .sample_cms_l(sample_cms_l), .sample_cms_r(sample_cms_r),
    .sample_sb_l(sample_sb_l), .sample_sb_r(sample_sb_r),
    .sample_opl_l(sample_opl_l), .sample_opl_r(sample_opl_r),
    .sample_l(mixed_audio_l), .sample_r(mixed_audio_r)
);

z86_dp_audio dp_audio (
    .clk(audio_clk), .resetn(audio_aresetn && audio_run),
    .sample_l(mixed_audio_l), .sample_r(mixed_audio_r), .boost(audio_boost_sync),
    .m_axis_tdata(audio_axis_tdata), .m_axis_tid(audio_axis_tid),
    .m_axis_tvalid(audio_axis_tvalid), .m_axis_tready(audio_axis_tready)
);

z86_shared_scanout scanout (
    .aclk(aclk), .aresetn(aresetn), .video_clk(video_clk),
    .memory_idle(scanout_memory_idle),
    .enable(run && video_run && !video_freeze && !dbg_frozen && memory_base != 0),
    .memory_base(memory_base), .memory_size(memory_size),
    .vga_ce(pc_video_ce && clk_cpu_ce), .vga_de(pc_video_de),
    .vga_r(pc_video_r), .vga_g(pc_video_g), .vga_b(pc_video_b),
    .vga_width(pc_scanline_width), .vga_height(pc_scanline_height),
    .vga_scanline_req(pc_scanline_req),
    .vga_scanline_ready(pc_scanline_ready && clk_cpu_ce),
    .vga_scanline_frame_start(pc_scanline_frame_start),
    .vga_scanline_y(pc_scanline_y),
    .vga_scanline_done(pc_scanline_done && clk_cpu_ce),
    .packed_enable(pc_packed_enable), .packed_base(pc_packed_base),
    .packed_stride(pc_packed_stride), .packed_width(pc_packed_width),
    .packed_height(pc_packed_height), .packed_format(pc_packed_format),
    .packed_palette_address(pc_fb_pal_addr),
    .packed_palette_data(pc_fb_pal_data),
    .packed_palette_write(pc_fb_pal_write && clk_cpu_ce),
    .v_retrace(scanout_v_retrace),
    .v_retrace_count(scanout_v_retrace_count),
    .detected_width(video_width), .detected_height(video_height),
    .frame_count(video_frames), .read_requests(video_read_bursts),
    .read_beats(video_read_beats),
    .current_source(scanout_source),
    .line_request_count(scanout_line_requests),
    .line_completion_count(scanout_line_completions),
    .outstanding_high_water(scanout_outstanding_high_water),
    .underflow_count(scanout_underflow_count),
    .sticky_underflow(scanout_underflow),
    .sticky_axi_error(scanout_axi_error),
    .video_r(video_r), .video_g(video_g), .video_b(video_b),
    .video_hs(video_hs), .video_vs(video_vs), .video_de(video_de),
    .m_axi_arid(scanout_axi_arid), .m_axi_araddr(scanout_axi_araddr),
    .m_axi_arlen(scanout_axi_arlen), .m_axi_arsize(scanout_axi_arsize),
    .m_axi_arburst(scanout_axi_arburst), .m_axi_arlock(scanout_axi_arlock),
    .m_axi_arcache(scanout_axi_arcache), .m_axi_arprot(scanout_axi_arprot),
    .m_axi_arqos(scanout_axi_arqos), .m_axi_arvalid(scanout_axi_arvalid),
    .m_axi_arready(scanout_axi_arready), .m_axi_rid(scanout_axi_rid),
    .m_axi_rdata(scanout_axi_rdata), .m_axi_rresp(scanout_axi_rresp),
    .m_axi_rlast(scanout_axi_rlast), .m_axi_rvalid(scanout_axi_rvalid),
    .m_axi_rready(scanout_axi_rready)
);

assign video_write_bursts = 32'd0;
assign video_write_beats = 32'd0;
assign video_stall_cycles = scanout_underflow_count;
assign video_error_count = {30'd0, scanout_axi_error, scanout_underflow};
assign video_source = scanout_source;
assign video_line_requests = scanout_line_requests;
assign video_line_completions = scanout_line_completions;
assign video_native_frames = pc_native_frames;
assign video_outstanding_high_water = scanout_outstanding_high_water;

// z86 owns the L2 cache inside the CPU (z86/rtl/bus/bbl.sv), whose AXI4
// master is this core's m_axi port. The PC's memory clients reach the CPU's
// coherent port through pc_memory (rtl/pc_memory.sv).
`ifdef Z86_PROFILE_LITE
localparam integer L2_SIZE_KIB = 256;
`else
localparam integer L2_SIZE_KIB = 512;
`endif
assign l2_status = (L2_SIZE_KIB << 16) | {29'd0, 1'b1, 1'b1, z86_cache_ready};
assign z86_memory_reset_n = aresetn;
assign z86_memory_base = memory_base;
assign z86_cache_invalidate = core_reset;
assign cpu_memory_idle = z86_memory_idle;
assign l2_hits = z86_l2_hits;
assign l2_misses = z86_l2_misses;
assign l2_fill_beats = z86_l2_fill_beats;
assign read_beat_count = z86_l2_read_beats;
assign response_error_count = z86_l2_errors;
assign m_axi_awid = z86_m_axi_awid;
assign m_axi_awaddr = z86_m_axi_awaddr;
assign m_axi_awlen = z86_m_axi_awlen;
assign m_axi_awsize = z86_m_axi_awsize;
assign m_axi_awburst = z86_m_axi_awburst;
assign m_axi_awlock = z86_m_axi_awlock;
assign m_axi_awcache = z86_m_axi_awcache;
assign m_axi_awprot = z86_m_axi_awprot;
assign m_axi_awqos = z86_m_axi_awqos;
assign m_axi_wdata = z86_m_axi_wdata;
assign m_axi_wstrb = z86_m_axi_wstrb;
assign m_axi_wlast = z86_m_axi_wlast;
assign z86_m_axi_bid = m_axi_bid;
assign z86_m_axi_bresp = m_axi_bresp;
assign m_axi_arid = z86_m_axi_arid;
assign m_axi_araddr = z86_m_axi_araddr;
assign m_axi_arlen = z86_m_axi_arlen;
assign m_axi_arsize = z86_m_axi_arsize;
assign m_axi_arburst = z86_m_axi_arburst;
assign m_axi_arlock = z86_m_axi_arlock;
assign m_axi_arcache = z86_m_axi_arcache;
assign m_axi_arprot = z86_m_axi_arprot;
assign m_axi_arqos = z86_m_axi_arqos;
assign z86_m_axi_rid = m_axi_rid;
assign z86_m_axi_rdata = m_axi_rdata;
assign z86_m_axi_rresp = m_axi_rresp;
assign z86_m_axi_rlast = m_axi_rlast;

`ifdef Z86_DISABLE_HW_DEBUG
localparam integer HW_DEBUG_ENABLE = 0;
`else
localparam integer HW_DEBUG_ENABLE = 1;
`endif

z86_hw_debug #(
    .ENABLE_HW_DEBUG(HW_DEBUG_ENABLE),
    .TRACE_LOG2_DEPTH(9)
) hw_debug (
    .aclk(aclk),
    .aresetn(aresetn),
    .run(run),
    .mgmt_busy(mgmt_busy),
    .reg_wr(dbg_reg_wr),
    .reg_waddr(dbg_reg_waddr),
    .reg_wdata(dbg_reg_wdata),
    .reg_raddr(dbg_reg_raddr),
    .reg_rdata(dbg_reg_rdata),
    .clk_cpu_ce(clk_cpu_ce),
    .dbg_frozen(dbg_frozen),
    .z86_arvalid(z86_m_axi_arvalid),
    .z86_arready(z86_m_axi_arready),
    .bus_arvalid(m_axi_arvalid),
    .bus_arready(m_axi_arready),
    .z86_awvalid(z86_m_axi_awvalid),
    .z86_awready(z86_m_axi_awready),
    .bus_awvalid(m_axi_awvalid),
    .bus_awready(m_axi_awready),
    .z86_wvalid(z86_m_axi_wvalid),
    .z86_wlast(z86_m_axi_wlast),
    .z86_wready(z86_m_axi_wready),
    .bus_wvalid(m_axi_wvalid),
    .bus_wready(m_axi_wready),
    .bus_rvalid(m_axi_rvalid),
    .bus_rlast(m_axi_rlast),
    .z86_rready(z86_m_axi_rready),
    .bus_rready(m_axi_rready),
    .z86_rvalid(z86_m_axi_rvalid),
    .bus_bvalid(m_axi_bvalid),
    .z86_bready(z86_m_axi_bready),
    .bus_bready(m_axi_bready),
    .z86_bvalid(z86_m_axi_bvalid),
    .cpu_dbg_sel(cpu_dbg_sel),
    .cpu_dbg_data(cpu_dbg_data),
    .cpu_cs(cpu_cs),
    .cpu_eip(cpu_eip),
    .cpu_retire_valid(cpu_dbg_retire_valid),
    .cpu_retire_pc0(cpu_dbg_retire_pc0),
    .cpu_retire_pc1(cpu_dbg_retire_pc1),
    .cpu_retire_pc2(cpu_dbg_retire_pc2),
    .cpu_event_valid(cpu_dbg_event_valid),
    .cpu_event_vector(cpu_dbg_event_vector),
    .cpu_halted(cpu_dbg_halted),
    .cpu_faulted(cpu_dbg_faulted),
    .cpu_triple_fault(cpu_dbg_triple_fault),
    .cpu_ms_uip(cpu_dbg_ms_uip),
    .cpu_fetch_valid(cpu_dbg_fetch_valid),
    .cpu_fetch_pc(cpu_dbg_fetch_pc)
);

pc_memory memory (
    .aclk(clk_cpu), .aresetn(aresetn),
    .mem0_valid(mem0_valid), .mem0_write(mem0_write),
    .mem0_addr(mem0_addr), .mem0_din(mem0_din), .mem0_be(mem0_be),
    .mem0_line_read(mem0_line_read), .mem0_ready(mem0_ready),
    .mem0_dout(mem0_dout), .mem0_resp_valid(mem0_resp_valid),
    .mem0_line_dout(mem0_line_dout), .mem0_line_resp_valid(mem0_line_resp_valid),
    .mem1_valid(mem1_valid), .mem1_write(mem1_write),
    .mem1_addr(mem1_addr), .mem1_din(mem1_din), .mem1_be(mem1_be),
    .mem1_ready(mem1_ready), .mem1_dout(mem1_dout), .mem1_resp_valid(mem1_resp_valid),
    .aux_rd(aux_rd), .aux_we(aux_we), .aux_addr(aux_addr),
    .aux_din(aux_din), .aux_be(aux_be),
    .aux_busy(aux_busy), .aux_dout(aux_dout), .aux_dout_ready(aux_dout_ready),
    .request_count(request_count), .stall_cycle_count(stall_cycle_count),
    .coherent_available(z86_coherent_available), .coherent_valid(z86_coherent_valid),
    .coherent_ready(z86_coherent_ready), .coherent_write(z86_coherent_write),
    .coherent_address(z86_coherent_address), .coherent_size(z86_coherent_size),
    .coherent_data(z86_coherent_data), .coherent_mask(z86_coherent_mask),
    .coherent_response_valid(z86_coherent_response_valid),
    .coherent_response_data(z86_coherent_response_data),
    .memory_idle(z86_memory_idle)
);

assign debug_led = {response_error_count != 0, first_instruction, bios_loaded,
                    boot_stage, post_write, run};

endmodule
