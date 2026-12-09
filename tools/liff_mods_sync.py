#!/usr/bin/env python3
"""Copy the LIFF mod sources into the page folder and write mods/index.json.

The mods live as ordinary files in the game project directory
(`experimental/liff-port/mods/<name>/`) so they can be edited in place.  The
engine can only read files under the page root, so this script mirrors them
into `web/mods/` and writes the index the ModKit reads at boot.

    python3 tools/liff_mods_sync.py            # sync
    python3 tools/liff_mods_sync.py --check    # exit 1 when the mirror is stale

Run it after editing any mod.  `web/mods/` is generated; edit the sources.
"""
import json
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROJECT = ROOT / "experimental" / "liff-port"
SOURCE = PROJECT / "mods"
TARGET = PROJECT / "web" / "mods"
INDEX = "index.json"


def mod_folders():
    if not SOURCE.is_dir():
        return []
    return sorted(p for p in SOURCE.iterdir()
                  if p.is_dir() and (p / "package.jsonc").is_file())


def build_plan():
    plan = {}
    for folder in mod_folders():
        for path in sorted(folder.rglob("*")):
            if path.is_file():
                plan[path.relative_to(SOURCE)] = path.read_bytes()
    plan[Path(INDEX)] = (json.dumps(
        {"mods": [f.name for f in mod_folders()]}, indent=2) + "\n").encode()
    return plan


def main():
    check = "--check" in sys.argv[1:]
    plan = build_plan()
    stale = []
    for rel, data in plan.items():
        target = TARGET / rel
        if not target.is_file() or target.read_bytes() != data:
            stale.append(rel)
    extra = []
    if TARGET.is_dir():
        for path in TARGET.rglob("*"):
            if path.is_file() and path.relative_to(TARGET) not in plan:
                extra.append(path.relative_to(TARGET))
    if check:
        for rel in stale:
            print("stale: web/mods/%s" % rel)
        for rel in extra:
            print("extra: web/mods/%s" % rel)
        return 1 if stale or extra else 0
    for rel in extra:
        (TARGET / rel).unlink()
        print("removed web/mods/%s" % rel)
    for rel in stale:
        (TARGET / rel).parent.mkdir(parents=True, exist_ok=True)
        (TARGET / rel).write_bytes(plan[rel])
        print("wrote web/mods/%s" % rel)
    if not stale and not extra:
        print("web/mods is up to date (%d mod(s))" % len(mod_folders()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
