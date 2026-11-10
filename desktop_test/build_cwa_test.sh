#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
gcc -std=gnu11 -Wall -Wextra -I../sources/shared/sources \
    cwa_test.c ../sources/shared/sources/core/cwv_cwa.c -o /tmp/cwv_cwa_test
/tmp/cwv_cwa_test
rm -f /tmp/cwv_cwa_test
python3 - <<'PY'
import pathlib, subprocess, tempfile
with tempfile.TemporaryDirectory() as d:
    root = pathlib.Path(d)
    original = bytes(range(256)) + b"\x00CWA\xff"
    (root / "source.wav").write_bytes(original)
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "source.wav"), str(root / "source.cwa")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "unpack", str(root / "source.cwa"), str(root / "restored.wav")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(root / "source.cwa")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "source.cwa"), str(root / "already_packed.cwa")], check=True)
    damaged = root / "damaged.cwa"
    damaged.write_bytes((root / "source.cwa").read_bytes()[:-1])
    rejected = subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(damaged)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert rejected.returncode != 0
    assert (root / "restored.wav").read_bytes() == original
    assert (root / "already_packed.cwa").read_bytes() == (root / "source.cwa").read_bytes()
    # The shared optimization stage used by all four platform builds must
    # preserve pre-packed CWA bytes while validating the staged container.
    websrc = root / "websrc"
    webstage = root / "webstage"
    websrc.mkdir()
    (websrc / "audio.cwa").write_bytes((root / "source.cwa").read_bytes())
    subprocess.run(["bash", "../tools/optimize_web.sh", str(websrc), str(webstage), "cwa-test"], check=True)
    assert (webstage / "audio.cwa").read_bytes() == (websrc / "audio.cwa").read_bytes()
PY
echo "CWA TEST PASSED (validation, byte-exact unpack, idempotent pack, staged preservation)"
