#!/usr/bin/env python3
"""Emit the native z86_pc Verilator RTL manifest."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PC_FILES = [
    'rtl/z86_pc_sim.sv',
    'rtl/pc/system.sv',
    'rtl/pc/iobus_adapter.sv',
    'rtl/pc/pic_inta_bridge.sv',
    'rtl/pc/memory/main_memory.sv',
    'rtl/pc/memory/split_sdram_backend.sv',
    'rtl/pc/memory/sdram_sim.v',
    'rtl/pc/soc/dma.v',
    'rtl/pc/soc/floppy.v',
    'rtl/pc/soc/ide.v',
    'rtl/pc/soc/pic.v',
    'rtl/pc/soc/pit_counter.v',
    'rtl/pc/soc/joystick.v',
    'rtl/pc/soc/pit.v',
    'rtl/pc/soc/ps2.v',
    'rtl/pc/soc/rtc.v',
    'rtl/pc/soc/vga.v',
    'rtl/pc/common/dpram.v',
    'rtl/pc/common/simple_ram.v',
    'rtl/pc/common/simple_fifo.v',
    'rtl/pc/common/ps2_device.v',
    'rtl/pc/common/uart_tx_V2.v',
    'rtl/pc/common/synchronizer.sv',
    'rtl/pc/common/cdc_vector_handshake_continuous.sv',
    'rtl/pc/soc/sound/sound.v',
    'rtl/pc/soc/sound/sound_dsp.v',
    'rtl/pc/soc/sound/opl3/afifo.v',
    'rtl/pc/soc/sound/opl3/opl3_pkg.sv',
    'rtl/pc/soc/sound/opl3/phase_generator.sv',
    'rtl/pc/soc/sound/opl3/mem_simple_dual_port.sv',
    'rtl/pc/soc/sound/opl3/calc_envelope_shift.sv',
    'rtl/pc/soc/sound/opl3/operator.sv',
    'rtl/pc/soc/sound/opl3/calc_phase_inc.sv',
    'rtl/pc/soc/sound/opl3/opl3_exp_lut.sv',
    'rtl/pc/soc/sound/opl3/calc_rhythm_phase.sv',
    'rtl/pc/soc/sound/opl3/opl3_log_sine_lut.sv',
    'rtl/pc/soc/sound/opl3/channels.sv',
    'rtl/pc/soc/sound/opl3/clk_div.sv',
    'rtl/pc/soc/sound/opl3/control_operators.sv',
    'rtl/pc/soc/sound/opl3/dac_prep.sv',
    'rtl/pc/soc/sound/opl3/edge_detector.sv',
    'rtl/pc/soc/sound/opl3/envelope_generator.sv',
    'rtl/pc/soc/sound/opl3/host_if.sv',
    'rtl/pc/soc/sound/opl3/ksl_add_rom.sv',
    'rtl/pc/soc/sound/opl3/leds.sv',
    'rtl/pc/soc/sound/opl3/mem_multi_bank_reset.sv',
    'rtl/pc/soc/sound/opl3/mem_multi_bank.sv',
    'rtl/pc/soc/sound/opl3/mem_simple_dual_port_async_read.sv',
    'rtl/pc/soc/sound/opl3/pipeline_sr.sv',
    'rtl/pc/soc/sound/opl3/reset_sync.sv',
    'rtl/pc/soc/sound/opl3/timer.sv',
    'rtl/pc/soc/sound/opl3/timers.sv',
    'rtl/pc/soc/sound/opl3/tremolo.sv',
    'rtl/pc/soc/sound/opl3/trick_sw_detection.sv',
    'rtl/pc/soc/sound/opl3/vibrato.sv',
    'rtl/pc/soc/sound/opl3/opl3.sv',
]


def main():
    for rel in PC_FILES:
        path = ROOT / rel
        assert path.is_file(), path
        print(path)


if __name__ == '__main__':
    main()
