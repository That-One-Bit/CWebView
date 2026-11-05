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
    assert (root / "restored.wav").read_bytes() == original
PY
echo "CWA TEST PASSED (container validation and byte-exact pack/unpack)"
