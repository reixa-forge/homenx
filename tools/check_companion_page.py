#!/usr/bin/env python3
"""The companion page must not talk to any host outside the LAN.

Scans every text file under the page directory for (https?|wss?)://host and
prints `file:line host` for each one except www.w3.org (an XML namespace
string, never fetched). Exit 1 if any, else print a line and exit 0.
Usage: check_companion_page.py [dir]   (default projects/companion/web)
"""
import pathlib
import re
import sys

ALLOWED = {"www.w3.org"}
URL = re.compile(r"(?:https?|wss?)://([A-Za-z0-9._-]+)", re.I)
TEXT = {".html", ".js", ".css", ".webmanifest", ".json", ".svg", ".txt"}


def main() -> int:
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "projects/companion/web")
    if not root.is_dir():
        print(f"no such directory: {root}", file=sys.stderr)
        return 2
    bad = []
    for f in sorted(root.rglob("*")):
        if not f.is_file() or f.suffix.lower() not in TEXT:
            continue
        for n, line in enumerate(f.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            for m in URL.finditer(line):
                if m.group(1).lower() not in ALLOWED:
                    bad.append(f"{f}:{n} {m.group(1)}")
    if bad:
        print("\n".join(bad))
        return 1
    print("companion page: no external hosts")
    return 0


if __name__ == "__main__":
    sys.exit(main())
