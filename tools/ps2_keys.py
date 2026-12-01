#!/usr/bin/env python3
"""Print simulator --keys-at-cycle arguments that type text at a DOS prompt.

Each character is a PS/2 set-2 make code followed by F0 and the code; "\\n" is
Enter. Text is split into chunks of at most CHUNK keys, CYCLES apart, so the
BIOS keyboard buffer (15 keys) cannot overflow while DOS echoes them.

    tools/ps2_keys.py 70000000 'cd \\dosbench\\marks\\topbench\\ntopbench -l\\n'
"""
import argparse

CODES = dict(zip('abcdefghijklmnopqrstuvwxyz',
                 [0x1C, 0x32, 0x21, 0x23, 0x24, 0x2B, 0x34, 0x33, 0x43, 0x3B, 0x42, 0x4B, 0x3A,
                  0x31, 0x44, 0x4D, 0x15, 0x2D, 0x1B, 0x2C, 0x3C, 0x2A, 0x1D, 0x22, 0x35, 0x1A]))
CODES.update(zip('0123456789', [0x45, 0x16, 0x1E, 0x26, 0x25, 0x2E, 0x36, 0x3D, 0x3E, 0x46]))
CODES.update({' ': 0x29, '\n': 0x5A, '\\': 0x5D, '-': 0x4E, '.': 0x49, '/': 0x4A})


def arguments(start, text, chunk=8, cycles=2_000_000):
    keys = text.replace('\\n', '\n').lower()
    out = []
    for index in range(0, len(keys), chunk):
        data = ''.join(f'{CODES[k]:02x}f0{CODES[k]:02x}' for k in keys[index:index + chunk])
        out += ['--keys-at-cycle', f'{start + index // chunk * cycles}:{data}']
    return out


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('start', type=int, help='first cycle')
    parser.add_argument('text', help='text with \\n for Enter')
    parser.add_argument('--chunk', type=int, default=8)
    parser.add_argument('--cycles', type=int, default=2_000_000)
    args = parser.parse_args()
    print(' '.join(arguments(args.start, args.text, args.chunk, args.cycles)))
