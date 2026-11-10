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
    import struct
    pcm = struct.pack("<hhhhhhhh", 0, 1200, 2400, 3600, 2400, 1200, 0, -1200)
    body = (b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 44100, 88200, 2, 16)
            + b"data" + struct.pack("<I", len(pcm)) + pcm)
    original = b"RIFF" + struct.pack("<I", len(body)) + body
    (root / "source.wav").write_bytes(original)
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "source.wav"), str(root / "source.cwa")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "unpack", str(root / "source.cwa"), str(root / "restored.wav")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(root / "source.cwa")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(root / "source.cwa"), "--deep"], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "source.cwa"), str(root / "already_packed.cwa")], check=True)
    damaged = root / "damaged.cwa"
    damaged.write_bytes((root / "source.cwa").read_bytes()[:-1])
    rejected = subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(damaged)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    assert rejected.returncode != 0
    assert (root / "restored.wav").read_bytes() == original
    assert (root / "already_packed.cwa").read_bytes() == (root / "source.cwa").read_bytes()
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "source.wav"),
                    str(root / "verified.cwa"), "--verify-samples"], check=True)
    # Legacy v1 assets remain valid, unpack byte-exactly, and are not rewritten.
    header = struct.pack("<4sHHHHIQ", b"CWAF", 1, 0, 1, 2, 24, len(original))
    data_chunk = struct.pack("<4sI", b"DATA", len(original)) + original
    meta_chunk = struct.pack("<4sI", b"META", 4) + b"test"
    legacy = header + data_chunk + meta_chunk
    (root / "legacy.cwa").write_bytes(legacy)
    subprocess.run(["python3", "../tools/cwa_pack.py", "validate", str(root / "legacy.cwa")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "unpack", str(root / "legacy.cwa"),
                    str(root / "legacy.wav")], check=True)
    subprocess.run(["python3", "../tools/cwa_pack.py", "pack", str(root / "legacy.cwa"),
                    str(root / "legacy-copy.cwa")], check=True)
    assert (root / "legacy.wav").read_bytes() == original
    assert (root / "legacy-copy.cwa").read_bytes() == legacy
    # The shared optimization stage used by all four platform builds must
    # preserve pre-packed CWA bytes while validating the staged container.
    websrc = root / "websrc"
    webstage = root / "webstage"
    websrc.mkdir()
    (websrc / "audio.cwa").write_bytes((root / "source.cwa").read_bytes())
    subprocess.run(["bash", "../tools/optimize_web.sh", str(websrc), str(webstage), "cwa-test"], check=True)
    assert (webstage / "audio.cwa").read_bytes() == (websrc / "audio.cwa").read_bytes()
PY
python3 cwa_codec_test.py
echo "CWA TEST PASSED (native codec, byte-exact unpack, legacy compatibility, staged preservation)"
./build_cwa_v2_test.sh
