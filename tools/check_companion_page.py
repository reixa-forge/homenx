#!/usr/bin/env python3
"""The companion page must not talk to any host outside the LAN, and every file
must fit the Switch's server (lan_server.hpp kMaxFileBytes, 512 KB).

Scans every text file under the page directory for (https?|wss?)://host and
prints `file:line host` for each one except www.w3.org (an XML namespace
string, never fetched), and prints `file: N bytes > 524288` for any file of
any type over 512 KB (the server would answer it with an error).
Exit 1 if any, else print a line and exit 0.
Usage: check_companion_page.py [dir]   (default projects/companion/web)
"""
import pathlib
import re
import sys

ALLOWED = {"www.w3.org"}
URL = re.compile(r"(?:https?|wss?)://([A-Za-z0-9._-]+)", re.I)
MAX_FILE_BYTES = 512 * 1024  # = kMaxFileBytes in projects/daemon/src/lan_server.hpp
TEXT = {".html", ".js", ".css", ".webmanifest", ".json", ".svg", ".txt"}


def main() -> int:
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "projects/companion/web")
    if not root.is_dir():
        print(f"no such directory: {root}", file=sys.stderr)
        return 2
    bad = []
    for f in sorted(root.rglob("*")):
        if not f.is_file():
            continue
        size = f.stat().st_size
        if size > MAX_FILE_BYTES:
            bad.append(f"{f}: {size} bytes > {MAX_FILE_BYTES}")
        if f.suffix.lower() not in TEXT:
            continue
        for n, line in enumerate(f.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            for m in URL.finditer(line):
                if m.group(1).lower() not in ALLOWED:
                    bad.append(f"{f}:{n} {m.group(1)}")
    if bad:
        print("\n".join(bad))
        return 1
    print(f"companion page: no external hosts, no file over {MAX_FILE_BYTES} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
