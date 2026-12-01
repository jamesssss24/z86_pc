#!/usr/bin/env python3
"""Snapshot the native z86_pc platform and z86 CPU RTL for a Vivado run.

Supports `--board kv260` (XCK26-2LV) and `--board zcu104` (XCZU7EV-2) with
selectable PL0 clock frequency, CPU profile define, and implementation strategy.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

BOARD = Path(__file__).resolve().parents[1]
PC = BOARD.parents[1]
REPO = PC.parent
APP = 'z86-pc'
BIT = 'z86_pc.bit.bin'

BOARDS = {
    'kv260': {
        'part': 'xck26-sfvc784-2LV-c',
        'board_part': 'xilinx.com:kv260_som:part0:1.4',
        'clocks': {
            '150': {'request_mhz': '150', 'bd_hz': 142855713, 'board_hz': 149998500,
                    'period_ns': '6.666', 'audio_mhz': '23.406', 'audio_hz': 24576000},
            '136': {'request_mhz': '142.857', 'bd_hz': 142855713, 'board_hz': 136362273,
                    'period_ns': '7.333', 'audio_mhz': '25.746', 'audio_hz': 24576000},
            '133': {'request_mhz': '133.333', 'bd_hz': 124998749, 'board_hz': 133332000,
                    'period_ns': '7.500', 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '125': {'request_mhz': '125', 'bd_hz': 124998749, 'board_hz': 124998750,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '120': {'request_mhz': '120', 'bd_hz': 119998800, 'board_hz': 119998800,
                    'period_ns': '8.333', 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '115': {'request_mhz': '115.385', 'bd_hz': 111110001, 'board_hz': 115383462,
                    'period_ns': '8.666', 'audio_mhz': '23.666', 'audio_hz': 24576000},
            '100': {'request_mhz': '100', 'bd_hz': 99999001, 'board_hz': 99999000,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576025},
            '83':  {'request_mhz': '83.333', 'bd_hz': 83332497, 'board_hz': 83332500,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576025},
            '79':  {'request_mhz': '78.947', 'bd_hz': 76922310, 'board_hz': 78946579,
                    'period_ns': '12.666', 'audio_mhz': '23.946', 'audio_hz': 24575081},
            '75':  {'request_mhz': '75', 'bd_hz': 74999250, 'board_hz': 74999250,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
        },
    },
    'zcu104': {
        'part': 'xczu7ev-ffvc1156-2-e',
        'board_part': 'xilinx.com:zcu104:part0:1.1',
        'clocks': {
            '150': {'request_mhz': '150', 'bd_hz': 150000000, 'board_hz': 149998500,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '136': {'request_mhz': '136.364', 'bd_hz': 136363632, 'board_hz': 136362273,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '133': {'request_mhz': '133.333', 'bd_hz': 136363632, 'board_hz': 133332000,
                    'period_ns': '7.500', 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '125': {'request_mhz': '125', 'bd_hz': 125000000, 'board_hz': 124998750,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '120': {'request_mhz': '120', 'bd_hz': 115384613, 'board_hz': 119998800,
                    'period_ns': '8.333', 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '115': {'request_mhz': '115.385', 'bd_hz': 115384613, 'board_hz': 115383462,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '100': {'request_mhz': '100', 'bd_hz': 100000000, 'board_hz': 99999000,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '83':  {'request_mhz': '83.334', 'bd_hz': 83333336, 'board_hz': 83332500,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '79':  {'request_mhz': '78.948', 'bd_hz': 78947365, 'board_hz': 78946579,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
            '75':  {'request_mhz': '75', 'bd_hz': 75000000, 'board_hz': 74999250,
                    'period_ns': None, 'audio_mhz': '24.576', 'audio_hz': 24576000},
        },
    },
}

PL0_OVERLAY = '''/dts-v1/;
/plugin/;

/ {
    fragment@0 {
        target-path = "/";

        __overlay__ {
            z86_pl0_clock {
                compatible = "xlnx,fclk";
                #clock-cells = <0>;
                clocks = <&zynqmp_clk 71>;
                assigned-clocks = <&zynqmp_clk 71>;
                assigned-clock-rates = <%d>;
                clock-output-names = "z86_pl0";
            };
        };
    };
};
'''


def git(*args, cwd):
    try:
        return subprocess.check_output(['git', '-C', str(cwd), *args],
                                       stderr=subprocess.DEVNULL, text=True).strip()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return ''


def default_z86_dir():
    for candidate in (PC / 'z86', REPO / '04.z86', REPO / 'z86'):
        if (candidate / 'rtl/files.f').is_file():
            return candidate
    return PC / 'z86'


def board_constraints(clock):
    text = '# Generated by boards/kv260/scripts/prepare.py; read LATE.\n'
    if clock['period_ns']:
        text += (f"# Real PL0 period on the board (Vivado's PS model differs).\n"
                 f"create_clock -name clk_pl_0 -period {clock['period_ns']} \\\n"
                 '    [get_pins -hierarchical -filter {NAME =~ */ps/inst/PS8_i/PLCLK[0]}]\n')
    text += ('# The DRM driver sets the pixel-clock enables from this GPIO before video\n'
             '# runs, and Linux reprograms the video MMCM for each mode.\n'
             'set_max_delay -datapath_only 5.000 \\\n'
             '    -from [get_cells -hierarchical -filter {NAME =~ */clk_enable_gpio/U0/gpio_core_1/Not_Dual.gpio_Data_Out_reg[*]}] \\\n'
             '    -to [get_pins -hierarchical -filter {NAME =~ */clock_gate/inst/pixel_clock_buffer/CE}]\n'
             '# Hardware debugger indirect readout mux (clk_cpu -> always-running aclk);\n'
             '# software reads take >= 5 AXI-Lite cycles, so keep this off clk_cpu critical paths.\n'
             'set dbg_data_regs [get_cells -quiet -hierarchical -filter {NAME =~ */hw_debug/*dbg_data_q_reg[*]}]\n'
             'if {[llength $dbg_data_regs] > 0} {\n'
             '    set_max_delay -datapath_only 15.000 -to $dbg_data_regs\n'
             '}\n')
    return text


def main():
    all_clocks = sorted({c for b in BOARDS.values() for c in b['clocks']})
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True, help='run directory')
    parser.add_argument('--synth-strategy', default='', help='Vivado synthesis strategy override')
    parser.add_argument('--impl-strategy', default='Vivado Implementation Defaults')
    parser.add_argument('--board', choices=sorted(BOARDS), default='kv260')
    parser.add_argument('--clock', choices=all_clocks, default='79', help='PL0 clock (MHz)')
    parser.add_argument('--define', action='append', default=[], help='extra Verilog define(s)')
    parser.add_argument('--z86-dir', type=Path, default=None, help='path to z86 CPU repo (defaults to ./z86 submodule, ../04.z86, or ../z86)')
    args = parser.parse_args()

    board_cfg = BOARDS[args.board]
    if args.clock not in board_cfg['clocks']:
        sys.exit(f'{args.board} has no {args.clock} MHz clock setting')
    clock = board_cfg['clocks'][args.clock]

    out = args.out.resolve()
    if out.exists():
        sys.exit(f'{out} exists; choose a new RUN label')

    snap = out / 'platform'
    shutil.copytree(PC / 'rtl/pc', snap / 'pc_rtl')
    shutil.copytree(BOARD / 'rtl', snap / 'rtl')
    shutil.copyfile(PC / 'rtl/pc_memory.sv', snap / 'rtl/pc_memory.sv')
    shutil.copytree(BOARD / 'constraints', snap / 'constraints')
    shutil.copytree(BOARD / 'overlay', snap / 'overlay')
    (snap / 'scripts').mkdir(parents=True, exist_ok=True)
    for script in ('build.tcl', 'rom_check.tcl', 'sources.tcl'):
        shutil.copyfile(BOARD / 'scripts' / script, snap / 'scripts' / script)

    # Apply clock frequency into snapshotted board RTL & overlay.
    hz = clock['bd_hz']
    bd_mhz = f'{hz / 1e6:.6f}'
    core_sv = snap / 'rtl/z86_platform_core.sv'
    core_text = core_sv.read_text()
    core_text = core_text.replace('FREQ_HZ 99999001', f'FREQ_HZ {hz}')
    core_text = core_text.replace('.SYS_FREQ(100_000_000),', f".SYS_FREQ({clock['board_hz']}),")
    core_sv.write_text(core_text)

    ctrl_sv = snap / 'rtl/z86_control.sv'
    ctrl_text = ctrl_sv.read_text()
    ctrl_text = ctrl_text.replace('FREQ_HZ 99999001', f'FREQ_HZ {hz}')
    ctrl_text = ctrl_text.replace("clock_rate_hz <= 28'd100_000_000;", f"clock_rate_hz <= 28'd{clock['board_hz']};")
    ctrl_sv.write_text(ctrl_text)

    dtso = snap / 'overlay/z86_pc.dtso'
    dtso_text = dtso.read_text().replace(
        'clock-frequency = <24576025>;',
        f"clock-frequency = <{clock['audio_hz']}>;"
    )
    dtso.write_text(dtso_text)

    (snap / 'constraints/z86.xdc').write_text(board_constraints(clock))

    synth_strategy = args.synth_strategy or (
        'Flow_AreaOptimized_high' if args.board == 'kv260' else 'Vivado Synthesis Defaults'
    )
    defines = ['Z86_XILINX=1', 'Z86_HARDWARE', 'Z86_L2', *args.define]
    z86_cpu = args.z86_dir.resolve() if args.z86_dir is not None else default_z86_dir()
    (snap / 'scripts/z86.tcl').write_text(
        '# Generated by boards/kv260/scripts/prepare.py.\n'
        f'set z86_board {{{args.board}}}\n'
        f'set z86_part {{{board_cfg["part"]}}}\n'
        f'set z86_board_part {{{board_cfg["board_part"]}}}\n'
        f'set z86_pl0_req_mhz {{{clock["request_mhz"]}}}\n'
        f'set z86_bd_mhz {{{bd_mhz}}}\n'
        f'set z86_audio_mhz {{{clock["audio_mhz"]}}}\n'
        f'set z86_synth_strategy {{{synth_strategy}}}\n'
        f'set z86_impl_strategy {{{args.impl_strategy}}}\n'
        f'set z86_defines {{{" ".join(defines)}}}\n'
        f'source [file join $script_dir sources.tcl]\n'
        f'source [file join $script_dir rom_check.tcl]\n'
        f'proc z86_add_cpu_rtl {{}} {{\n'
        f'    snapshot_rtl {{{z86_cpu}}} {{{out / "z86"}}}\n'
        f'}}\n'
    )

    (out / 'package').mkdir(parents=True, exist_ok=True)
    sweep_rates = {c['board_hz'] for c in board_cfg['clocks'].values()}
    for rate in sorted(sweep_rates | {clock['board_hz'], 99999000}):
        (out / 'package' / f'pl0-{rate}.dtso').write_text(PL0_OVERLAY % rate)

    (out / 'z86').mkdir()
    (out / 'manifest.json').write_text(json.dumps({
        'pc_revision': git('rev-parse', 'HEAD', cwd=PC),
        'pc_dirty': bool(git('status', '--porcelain', '--', '.', cwd=PC)),
        'z86_revision': git('rev-parse', 'HEAD', cwd=z86_cpu),
        'z86_dirty': bool(git('status', '--porcelain', '--', 'rtl', cwd=z86_cpu)),
        'board': args.board,
        'part': board_cfg['part'],
        'synth_strategy': synth_strategy,
        'impl_strategy': args.impl_strategy,
        'clock': clock,
        'defines': defines,
        'app': APP,
    }, indent=2) + '\n')
    print(snap / 'scripts/build.tcl')


if __name__ == '__main__':
    main()
