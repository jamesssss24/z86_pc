`timescale 1ns/1ps

// Glitch-free CPU/PC clock gate for the z86 hardware debugger.
// Uses UltraScale+ BUFGCE (CE_TYPE="SYNC") in synthesis and an equivalent
// low-phase latch ICG model in simulation so Verilator/xsim match hardware.
module z86_cpu_clock_gate (
    input  wire clk_in,
    input  wire ce,
    output wire clk_out
);
`ifdef SYNTHESIS
    BUFGCE #(
        .CE_TYPE("SYNC"),
        .IS_CE_INVERTED(1'b0),
        .IS_I_INVERTED(1'b0)
    ) cpu_clk_bufgce (
        .I(clk_in),
        .CE(ce),
        .O(clk_out)
    );
`else
    /* verilator lint_off LATCH */
    reg ce_latched;
    initial ce_latched = 1'b1;
    always @(clk_in or ce) begin
        if (!clk_in)
            ce_latched = ce;
    end
    /* verilator lint_on LATCH */
    assign clk_out = clk_in & ce_latched;
`endif
endmodule
