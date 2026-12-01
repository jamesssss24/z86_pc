#!/usr/bin/env python3
"""32-bit paged Ring-0 / Ring-3 preemptive microkernel integration test on z86_pc."""
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools')]
from run import run


def main() -> int:
    build = ROOT / '.build'
    build.mkdir(parents=True, exist_ok=True)
    rom = build / 'paged_os.rom'

    subprocess.run(
        ['nasm', '-f', 'bin', str(ROOT / 'tests/paged_os.asm'), '-o', str(rom)],
        check=True,
    )
    assert len(rom.read_bytes()) == 65536

    results = []
    for fast in (True, False):
        mode = 'fast' if fast else 'timed'
        out = run(
            rom,
            name=f'paged-os-{mode}',
            cycles=5_000_000,
            stop_post=0xa9,
            settle_cycles=1024,
            fast=fast,
            extended_kb=15360,
            timeout=120,
        )
        report = json.loads((out / 'run.json').read_text())
        console = (out / 'console.txt').read_text()
        log_lines = (out / 'run.log').read_text().splitlines()
        last_retire = next(
            (json.loads(line) for line in reversed(log_lines) if line.startswith('{"type":"retire"')),
            {},
        )
        assert report['exit_code'] == 0, f'paged-os-{mode} non-zero exit: {report}'
        assert 'Z86_PAGED_OS_PASS' in console, (
            f'paged-os-{mode} missing Z86_PAGED_OS_PASS in console:\n{console}'
        )
        assert 'Z86_PAGED_OS_FAIL' not in console, f'paged-os-{mode} panicked:\n{console}'
        summary = {
            'name': f'paged-os-{mode}',
            'cycles': last_retire.get('cycle'),
            'fast_memory': fast,
            'marker': 'Z86_PAGED_OS_PASS',
        }
        results.append(summary)
        print('PASS', summary, flush=True)

    (build / 'paged_os_results.json').write_text(json.dumps(results, indent=2) + '\n')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
