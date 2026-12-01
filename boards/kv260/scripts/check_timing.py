#!/usr/bin/env python3
"""Reject a routed design whose design timing summary has negative slack.

With --allow-fail, report the failure and succeed, for explicitly accepted
board experiments; the package's TIMING.txt records the slack either way.
"""
import argparse
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('report')
parser.add_argument('--allow-fail', action='store_true')
args = parser.parse_args()
lines = open(args.report).read().splitlines()
index = next(i for i, line in enumerate(lines) if line.strip().startswith('WNS(ns)'))
values = lines[index + 2].split()
wns, whs = float(values[0]), float(values[4])
failed = wns < 0 or whs < 0
print(f'WNS {wns:+.3f} ns, TNS {float(values[1]):+.3f} ns, {values[2]} failing setup endpoints, '
      f'WHS {whs:+.3f} ns: {"FAILED" if failed else "met"}')
if failed and not args.allow_fail:
    sys.exit('Timing failed; not packaging this bitstream (ALLOW_TIMING_FAIL=1 overrides)')
