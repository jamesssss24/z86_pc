#!/usr/bin/env python3
"""List Buildroot sources missing from a download directory.

Reads `make show-info` JSON on stdin and prints, for each source file not yet in
DL_DIR/<package>/, the target path and its candidate URLs, so the files can be
fetched by other means and dropped in place. Usage: show-info | br_downloads.py DL_DIR
"""

import json
import os
import sys


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    dl = sys.argv[1]
    info = json.load(sys.stdin)
    missing = []
    for name, pkg in sorted(info.items()):
        for d in pkg.get("downloads", []):
            src = d.get("source")
            if not src:
                continue
            sub = pkg.get("dl_dir") or name
            path = os.path.join(dl, sub, src)
            if not os.path.exists(path):
                uris = [u.split("|", 1)[-1] for u in d.get("uris", [])]
                uris = [u if u.endswith(src) else u.rstrip("/") + "/" + src for u in uris]
                missing.append((path, uris))
    for path, uris in missing:
        print(path)
        for u in uris:
            print("    " + u)
    print(f"{len(missing)} sources missing", file=sys.stderr)


if __name__ == "__main__":
    main()
