#!/usr/bin/env python3
"""Re-bundle experimental/liff-port/mods/* into web/mods_bundled.js.

The ModKit reads mod packages from window.__MODKIT_BUNDLED: base64 zips holding
package.jsonc + init.js.  This keeps the mod SOURCES in version control and the
bundle reproducible, instead of editing the generated file by hand.

Only the array itself is rewritten; the sprite-layout blobs that follow it in
mods_bundled.js are preserved byte for byte.
"""
import base64
import io
import json
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODS_DIR = ROOT / "experimental" / "liff-port" / "mods"
BUNDLE = ROOT / "experimental" / "liff-port" / "web" / "mods_bundled.js"


def pack(mod_dir: Path) -> str:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name in ("package.jsonc", "init.js"):
            path = mod_dir / name
            if not path.is_file():
                raise SystemExit(f"{mod_dir.name}: missing {name}")
            z.writestr(name, path.read_text())
    return base64.b64encode(buf.getvalue()).decode()


def main() -> int:
    if not BUNDLE.is_file():
        print(f"missing bundle: {BUNDLE}", file=sys.stderr)
        return 1
    mods = sorted(d for d in MODS_DIR.iterdir() if d.is_dir() and (d / "init.js").is_file())
    if not mods:
        print("no mods to bundle", file=sys.stderr)
        return 1

    entries = []
    for mod_dir in mods:
        manifest = json.loads((mod_dir / "package.jsonc").read_text())
        entries.append((manifest["name"], pack(mod_dir)))

    src = BUNDLE.read_text()
    start = src.find("window.__MODKIT_BUNDLED = [")
    # the array closes with a line that is just "]" (build.py writes "];",
    # earlier rewrites left a bare "]"), so anchor on the line, not the pair
    end = src.find("\n]", start)
    if end < 0:
        end = src.find("];", start)
    close = src.find("]", end) if end >= 0 else -1
    if start < 0 or end < 0:
        print("cannot find the bundled array", file=sys.stderr)
        return 1

    # Keep every entry this script does not own (mods that ship pre-bundled,
    # like the ModKit example) in their original order; only the mods/ tree is
    # rebuilt from source.
    import re
    existing = re.findall(r'\{ name: "([^"]+)", b64: "([A-Za-z0-9+/=]*)" \}', src[start:end])
    rebuilt = dict(entries)
    ordered = []
    for name, b64 in existing:
        ordered.append((name, rebuilt.pop(name, b64)))
    ordered.extend(rebuilt.items())

    body = "window.__MODKIT_BUNDLED = [\n"
    for name, b64 in ordered:
        body += '  { name: "%s", b64: "%s" },\n' % (name, b64)
    body += "]"
    rest = src[close + 1:] if close >= 0 else ""
    if rest.startswith(";"):
        rest = rest[1:]
    BUNDLE.write_text(src[:start] + body + rest)
    print("bundled:", ", ".join(n for n, _ in entries))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
