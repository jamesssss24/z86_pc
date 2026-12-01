// Simulation-only ownership check across the reused byte-sequencing adapter.
// Each accepted CPU I/O word must cause exactly the selected device strobes.
module z86_pc_io_check (
    input logic clk, reset_n,
    input logic [31:2] cpu_addr,
    input logic [3:0] cpu_be,
    input logic [31:0] cpu_din,
    input logic cpu_io_rd, cpu_io_wr, cpu_io_ready,
    input logic [15:0] io_address,
    input logic io_read, io_write,
    input logic [7:0] io_writedata,
    input logic ide_read, ide_write, ide_32,
    input logic [31:0] ide_writedata
);
    logic [3:0] seen = 0;
    always @(posedge clk) begin : check_strobes
        int lane;
        if (!reset_n) seen = 0;
        else begin
            if (io_read || io_write) begin
                lane = int'(io_address) - int'({cpu_addr[15:2], 2'b0});
                assert (lane >= 0 && lane < 4 && cpu_be[lane] && !seen[lane])
                else $fatal(1, "Duplicated or unowned peripheral byte strobe");
                assert (io_read == cpu_io_rd && io_write == cpu_io_wr);
                if (io_write) assert (io_writedata == cpu_din[lane*8+:8]);
                seen[lane] = 1;
            end
            if (ide_read || ide_write) begin
                assert (seen == 0 && (cpu_be == 4'b0011 || cpu_be == 4'b1111 || cpu_be == 4'b0001));
                assert (ide_read == cpu_io_rd && ide_write == cpu_io_wr);
                assert (ide_32 == (cpu_be == 4'b1111));
                if (ide_write) assert (ide_writedata == cpu_din);
                seen = cpu_be;
            end
            if (cpu_io_ready) begin
                assert (seen == cpu_be) else $fatal(1, "Missing peripheral I/O strobes");
                seen = 0;
            end
        end
    end
endmodule

bind iobus_adapter z86_pc_io_check pc_io_check (.*);
