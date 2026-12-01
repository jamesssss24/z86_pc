#!/usr/bin/env python3
"""Run the z86 PC simulation.

Interactive (default): `run.py --disk image.img` opens an SDL window showing the
VGA output and takes keyboard input until the window is closed. The disk image
is used as is; guest writes stay in memory and never reach the file.

Bounded (`--bios`): a headless run with pinned firmware identification and
reproducible artifacts, as used by the tests and investigations.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
_z86_env = os.environ.get('Z86_DIR')
CPU = Path(_z86_env).resolve() if _z86_env else next(
    (p for p in (ROOT / 'z86', ROOT.parent / '04.z86', ROOT.parent / 'z86') if (p / 'rtl/files.f').is_file()),
    ROOT / 'z86',
)


def run(rom, *, name='bios', disk=None, cycles=5000000, stop_post=None, trace=False, trace_start=0, fast=False,
        timeout=180, keys_at_post=(), settle_cycles=256, firmware=False, extended_kb=15360,
        console_period=1000000, checkpoint=None, checkpoint_at=None, restore=None,
        pipeline_debug=False, sdl=False, screenshot=None):
    out = ROOT / '.build' / name
    out.mkdir(parents=True, exist_ok=True)
    sim_override = os.environ.get('Z86_PC_SIM')
    if sim_override and not sdl:
        sim = Path(sim_override)
    else:
        sim = ROOT / ('.build/sdl-obj/z86_pc' if sdl else '.build/obj/z86_pc')
    args = [str(sim), '--bios', str(rom.resolve()), '--cycles', str(cycles),
            '+pc_console=' + str(out / 'console.txt'), '--extended-kb', str(extended_kb),
            '+pc_extended_kb=' + str(extended_kb),
            '--console-period', str(console_period)]
    inputs = {'bios': hashlib.sha256(rom.read_bytes()).hexdigest(),
              'simulator': hashlib.sha256(sim.read_bytes()).hexdigest()}
    if name == 'bios' or firmware:
        vga = ROOT / 'firmware/boot1.rom'
        for record in json.loads((ROOT / 'firmware/manifest.json').read_text()):
            path = rom if record['name'] == 'boot0.rom' else vga
            assert hashlib.sha256(path.read_bytes()).hexdigest() == record['sha256'], 'Firmware differs from pinned identity'
        args += ['--vgabios', str(vga)]
        inputs['vgabios'] = hashlib.sha256(vga.read_bytes()).hexdigest()
    if disk:
        args += ['--disk', str(disk.resolve())]
        inputs['disk'] = hashlib.sha256(disk.read_bytes()).hexdigest()
    if stop_post is not None:
        args += ['--stop-post', str(stop_post), '--settle-cycles', str(settle_cycles)]
    for event in keys_at_post:
        args += ['--keys-at-post', event]
    if trace:
        args += ['+pc_trace=' + str(out / 'trace.jsonl')]
        if trace_start:
            args += ['+pc_trace_start=' + str(trace_start)]
    if pipeline_debug:
        args += ['+pc_pipeline']
    if fast:
        args += ['+fast_mem']
    if sdl:
        args += ['--sdl']
        if screenshot:
            args += ['--screenshot', str(Path(screenshot).resolve())]
    microcode = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                 for p in sorted((CPU / '.build/microcode-rtl').glob('*.mem'))}
    identity = {'inputs': inputs, 'microcode': microcode, 'fast_memory': fast,
                'extended_kb': extended_kb, 'keys_at_post': list(keys_at_post),
                'stop_post': stop_post, 'settle_cycles': settle_cycles}
    if restore:
        saved_identity = json.loads((restore / 'identity.json').read_text())
        # Like the absolute cycle limit, post-marker observation duration is a
        # host stop policy, not machine state. Preserve the POST selection and
        # restored elapsed counter, but permit extending the observation window.
        saved_settle = saved_identity.pop('settle_cycles')
        resume_identity = {key: value for key, value in identity.items() if key != 'settle_cycles'}
        assert settle_cycles >= saved_settle, 'Resume may only extend the POST observation window'
        assert saved_identity == resume_identity, \
            'Checkpoint requires the same executable, ROMs, disk and machine configuration'
        assert (restore / 'model.vlt').is_file() and (restore / 'host.bin').is_file()
        args += ['--restore', str(restore.resolve())]
    if checkpoint:
        assert checkpoint_at and 0 < checkpoint_at < cycles
        assert not checkpoint.exists(), 'Choose a new checkpoint directory'
        identity_path = out / 'checkpoint-inputs.json'
        identity_path.write_text(json.dumps(identity, indent=2)+'\n')
        args += ['--checkpoint', str(checkpoint.resolve()), '--checkpoint-at', str(checkpoint_at),
                 '--checkpoint-identity', str(identity_path)]
    timed_out = False
    with (out / 'run.log').open('w') as log:
        try:
            result = subprocess.run(args, cwd=CPU, stdout=log, stderr=subprocess.STDOUT,
                                    timeout=timeout or None)
            exit_code = result.returncode
        except subprocess.TimeoutExpired:
            timed_out = True
            exit_code = 124
            log.write(f'\nPC wall-time limit exceeded ({timeout} seconds)\n')
    report = {'inputs': inputs, 'clock_hz': 100000000, 'cycle_limit': cycles,
              'fast_memory': fast, 'extended_kb': extended_kb,
              'exit_code': exit_code, 'wall_timeout': timed_out,
              'keys_at_post': list(keys_at_post), 'stop_post': stop_post, 'settle_cycles': settle_cycles,
              'console_period': console_period, 'checkpoint_at': checkpoint_at,
              'trace_start': trace_start,
              'restored': restore is not None, 'microcode': microcode}
    (out / 'run.json').write_text(json.dumps(report, indent=2) + '\n')
    if disk:
        assert hashlib.sha256(disk.read_bytes()).hexdigest() == inputs['disk'], 'Input disk was modified'
    assert exit_code == 0, f'PC run failed; see {out.relative_to(ROOT)}/run.log'
    return out


def fast_boot_copy(disk):
    """Cached copy of disk with SWITCHES=/F in the active FAT partition's CONFIG.SYS.

    MS-DOS otherwise waits about two guest seconds on "Starting MS-DOS...",
    roughly 200M clocks or half an hour of simulation. Other lines are kept.
    The copy is keyed by the source image's hash and reused by later runs.
    """
    with disk.open('rb') as stream:
        mbr = stream.read(512)
    active = [mbr[446+n*16:462+n*16] for n in range(4) if mbr[446+n*16] == 0x80]
    if mbr[510:] != b'\x55\xaa' or len(active) != 1 or active[0][4] not in (1, 4, 6, 11, 12, 14):
        print('No single active FAT partition; using the image as is')
        return disk
    drive_offset = int.from_bytes(active[0][8:12], 'little') * 512
    cache = ROOT / '.build/interactive-disk'
    copy = cache / f'{sha256_file(disk)[:16]}.img'
    if copy.exists():
        print(f'Using fast-boot copy {copy.relative_to(ROOT)}; --as-is boots the original')
        return copy
    cache.mkdir(parents=True, exist_ok=True)
    partial = copy.with_suffix('.partial')
    shutil.copyfile(disk, partial)
    drive = f'{partial}@@{drive_offset}'
    found = subprocess.run(['mtype', '-i', drive, '::CONFIG.SYS'], capture_output=True)
    config = found.stdout if found.returncode == 0 else b''
    if b'SWITCHES' not in config.upper():
        staged = cache / 'CONFIG.SYS'
        staged.write_bytes(b'SWITCHES=/F\r\n' + config)
        subprocess.run(['mcopy', '-o', '-i', drive, str(staged), '::CONFIG.SYS'], check=True)
        staged.unlink()
    partial.rename(copy)
    print(f'Made fast-boot copy {copy.relative_to(ROOT)} (SWITCHES=/F); --as-is boots the original')
    return copy


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--bios', action='store_true',
                        help='Bounded headless run (defaults: 5M cycles, 180 s, 15,360 KiB extended RAM)')
    parser.add_argument('--name', help='Output directory under .build (default bios, or interactive-<date>-<time>)')
    parser.add_argument('--disk', type=Path)
    parser.add_argument('--cycles', type=int, help='Absolute cycle limit (default 5M with --bios, else none)')
    parser.add_argument('--trace', action='store_true')
    parser.add_argument('--trace-start', type=int, default=0,
                        help='Start writing the architectural trace at this CPU clock')
    parser.add_argument('--pipeline-debug', action='store_true', help='Log pipeline state after retirement stalls')
    parser.add_argument('--fast', action='store_true', help='Fast memory model (always on when interactive)')
    parser.add_argument('--timeout', type=int, default=None,
                        help='Wall-time limit in seconds; 0 means none (default 180, or none with --sdl)')
    parser.add_argument('--sdl', action='store_true',
                        help='With --bios, also show the SDL window (interactive runs always do)')
    parser.add_argument('--extended-kb', type=int,
                        help='Extended memory advertised in CMOS (default 15,360 KiB)')
    parser.add_argument('--console-period', type=int, default=1000000,
                        help='Refresh console every N clocks; 0 means final snapshot only')
    parser.add_argument('--checkpoint', type=Path, help='Save into a new checkpoint directory')
    parser.add_argument('--checkpoint-at', type=int, help='Absolute cycle at which to save and continue')
    parser.add_argument('--restore', type=Path, help='Resume a checkpoint; --cycles is still an absolute limit')
    parser.add_argument('--keys-at-post', action='append', default=[], metavar='POST:HEXBYTES',
                        help='Queue PS/2 set-2 bytes when POST matches (for scripted tests)')
    parser.add_argument('--stop-post', type=lambda value: int(value, 0))
    parser.add_argument('--settle-cycles', type=int, default=256)
    parser.add_argument('--screenshot', type=Path,
                        help='With the SDL window, save the last frame as PPM when the run ends')
    parser.add_argument('--as-is', action='store_true',
                        help='Interactive: boot the disk unchanged (no SWITCHES=/F copy)')
    args = parser.parse_args()
    interactive = not args.bios
    if interactive:
        args.sdl = args.fast = True
    if args.name is None:
        args.name = time.strftime('interactive-%Y%m%d-%H%M%S') if interactive else 'bios'
    if args.cycles is None:
        args.cycles = 1 << 62 if interactive else 5000000
    if args.extended_kb is None:
        args.extended_kb = 15360
    if args.timeout is None:
        args.timeout = 0 if args.sdl else 180
    if args.sdl and not (ROOT / '.build/sdl-obj/z86_pc').exists():
        subprocess.run(['make', '-C', str(ROOT), 'sdl'], check=True)
    if interactive and args.disk and not args.as_is:
        args.disk = fast_boot_copy(args.disk)
    if interactive:
        print(f'Interactive run; close the window to stop. Log: {(ROOT / ".build" / args.name).relative_to(ROOT)}/run.log')
    out = run(ROOT / 'firmware/boot0.rom', name=args.name, firmware=True, disk=args.disk,
              cycles=args.cycles, trace=args.trace, trace_start=args.trace_start,
              fast=args.fast, timeout=args.timeout,
              extended_kb=args.extended_kb, console_period=args.console_period,
              checkpoint=args.checkpoint, checkpoint_at=args.checkpoint_at, restore=args.restore,
              keys_at_post=args.keys_at_post, stop_post=args.stop_post, settle_cycles=args.settle_cycles,
              pipeline_debug=args.pipeline_debug, sdl=args.sdl, screenshot=args.screenshot)
    if args.bios:
        print(f'Bounded BIOS run finished: {out.relative_to(ROOT)}/run.log (not a boot-success claim)')


if __name__ == '__main__':
    main()
