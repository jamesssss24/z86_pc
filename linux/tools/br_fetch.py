#!/usr/bin/env python3
"""Fetch Buildroot sources in parallel.

Reads tools/br_downloads.py's listing on stdin (a target path, then
its candidate URLs indented) and downloads each missing file, several at a
time: on slow links the limit is per connection. With aria2c, each file is
also split into ranged connections and a partial `<file>.part` is resumed;
otherwise curl tries the URLs in order. Buildroot's `make source` then checks
every hash as usual.
Usage: show-info | br_downloads.py DL_DIR | br_fetch.py [JOBS]
"""
from concurrent.futures import ThreadPoolExecutor
import os
import shutil
import subprocess
import sys


def plain(uri):
    """Drop Buildroot's download-method prefix: urlencode+https://, https+https://."""
    method, _, rest = uri.partition('+')
    return rest if '://' not in method and rest else uri


def aria2(path, uris):
    """Try each URL in turn, 16 ranged connections each, resuming <path>.part."""
    if os.path.exists(path + '.part'):
        os.replace(path + '.part', path)
    for uri in uris:
        result = subprocess.run(['aria2c', '-q', '-c', '-x', '16', '-s', '16', '-k', '1M',
                                 '--connect-timeout=20', '--max-tries=5', '--retry-wait=5',
                                 '-d', os.path.dirname(path), '-o', os.path.basename(path), uri],
                                capture_output=True, text=True)
        if result.returncode == 0:
            return f'ok   {os.path.basename(path)}'
    # Keep what arrived for the next attempt, out of Buildroot's way.
    if os.path.exists(path):
        os.replace(path, path + '.part')
    return f'FAIL {os.path.basename(path)}'


def fetch(item):
    path, uris = item
    os.makedirs(os.path.dirname(path), exist_ok=True)
    uris = [plain(u) for u in uris if plain(u).startswith(('http://', 'https://', 'ftp://'))]
    if not uris:
        return f'skip {os.path.basename(path)} (not a download)'
    if shutil.which('aria2c'):
        return aria2(path, uris)
    for uri in uris:
        tmp = path + '.part'
        result = subprocess.run(['curl', '-fsSL', '--retry', '3', '--connect-timeout', '20',
                                 '-C', '-', '-o', tmp, uri], capture_output=True, text=True)
        if result.returncode == 0 and os.path.getsize(tmp) > 0:
            os.replace(tmp, path)
            return f'ok   {os.path.basename(path)}'
        if os.path.exists(tmp) and result.returncode != 18:
            os.remove(tmp)
    return f'FAIL {os.path.basename(path)}'


def main():
    jobs = int(sys.argv[1]) if len(sys.argv) > 1 else 8
    items, current = [], None
    for line in sys.stdin:
        if line.startswith('    '):
            current[1].append(line.strip())
        elif line.strip():
            current = (line.strip(), [])
            items.append(current)
    with ThreadPoolExecutor(jobs) as pool:
        for message in pool.map(fetch, items):  # in submission order
            print(message, flush=True)


if __name__ == '__main__':
    main()
