#!/usr/bin/env python3
"""CWA v2 profiles, MIME recording and channel policy (build 87).

Checks, on generated fixtures:
  1. the MIME chunk records the ORIGINAL source type (audio/wav) while the
     container itself is CWA;
  2. a 6-channel source is packed as stereo on every profile (the runtime
     only plays mono/stereo, so a wider file used to pack fine and then fail);
  3. the platform ladder applies: wii = 16-bit/32 kHz, vita = 16-bit/48 kHz,
     wiiu = 16-bit/48 kHz, windows keeps 24-bit, native keeps the source;
  4. ORIG still round-trips the source bytes exactly;
  5. validate --deep decodes every sample of the converted stream;
  6. the native C parser accepts the MIME chunk and reports it.
"""
from __future__ import annotations

import math
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import cwa_pack  # noqa: E402
from cwa_codec import parse_cwa_v2  # noqa: E402

FAILURES = []


def check(cond, message):
    if not cond:
        FAILURES.append(message)
        print("FAIL " + message)
    else:
        print("ok   " + message)


def write_wav(path, frames, channels, rate, bits, fmt=1):
    width = bits // 8
    data = bytearray()
    for f in range(frames):
        for c in range(channels):
            value = math.sin(2 * math.pi * (220 + 60 * c) * f / rate) * 0.6
            if fmt == 1:
                limit = (1 << (bits - 1)) - 1
                data += int(max(-1.0, min(1.0, value)) * limit).to_bytes(width, "little", signed=True)
            else:
                data += struct.pack("<f", value)
    block = channels * width
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack(
        "<IHHIIHH", 16, fmt, channels, rate, rate * block, block, bits)
    path.write_bytes(header + b"data" + struct.pack("<I", len(data)) + bytes(data))


def pack(tmp, source, profile):
    target = tmp / ("%s_%s.cwa" % (source.stem, profile))
    cwa_pack.pack(source, target, profile=profile)
    return target, parse_cwa_v2(target.read_bytes(), decode=False)


def main():
    with tempfile.TemporaryDirectory() as scratch:
        tmp = pathlib.Path(scratch)

        surround = tmp / "surround.wav"
        write_wav(surround, 4000, 6, 48000, 16)
        hires = tmp / "hires.wav"
        write_wav(hires, 4000, 2, 96000, 24)

        # 1 + 2 + 3: every profile, multichannel source
        for profile, want in (("native", (48000, 16, 2)),
                              ("windows", (48000, 16, 2)),  # depth never increases
                              ("vita", (48000, 16, 2)),
                              ("wiiu", (48000, 16, 2)),
                              ("wii", (32000, 16, 2))):
            target, parsed = pack(tmp, surround, profile)
            got = (parsed["sample_rate"], parsed["bits"], parsed["channels"])
            check(got == want, "%s profile produced %s, expected %s" % (profile, got, want))
            check(parsed["mime"] == "audio/wav",
                  "%s records the original MIME type (got %r)" % (profile, parsed["mime"]))
            check(parsed["original"] == surround.read_bytes(),
                  "%s ORIG still restores the source bytes exactly" % profile)
            rc = subprocess.run([sys.executable, str(HERE / "cwa_pack.py"), "validate",
                                 "--deep", str(target)], capture_output=True)
            check(rc.returncode == 0, "%s validate --deep accepts the converted stream" % profile)

        # 3: a 96 kHz / 24-bit source exercises depth and rate separately
        target, parsed = pack(tmp, hires, "windows")
        check((parsed["sample_rate"], parsed["bits"]) == (96000, 24),
              "windows keeps 24-bit at 96 kHz (got %d/%d)" % (parsed["sample_rate"], parsed["bits"]))
        target, parsed = pack(tmp, hires, "wii")
        check((parsed["sample_rate"], parsed["bits"]) == (32000, 16),
              "wii downsamples to 32 kHz/16-bit (got %d/%d)" % (parsed["sample_rate"], parsed["bits"]))
        target, parsed = pack(tmp, hires, "vita")
        check((parsed["sample_rate"], parsed["bits"]) == (48000, 16),
              "vita caps at 48 kHz/16-bit (got %d/%d)" % (parsed["sample_rate"], parsed["bits"]))

        # 6: the native runtime parser sees the MIME chunk
        probe = tmp / "mime_probe.c"
        probe.write_text(
            '#include <stdio.h>\n#include <stdlib.h>\n'
            '#include "core/cwv_cwa.h"\n'
            'int main(int argc, char **argv) {\n'
            '    FILE *f = fopen(argv[1], "rb"); CwvCwaInfo info; char mime[64];\n'
            '    long n; unsigned char *buf;\n'
            '    if (!f) return 2;\n'
            '    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);\n'
            '    buf = (unsigned char *)malloc((size_t)n);\n'
            '    if (fread(buf, 1, (size_t)n, f) != (size_t)n) return 3;\n'
            '    fclose(f);\n'
            '    if (!cwv_cwa_parse(buf, (size_t)n, &info)) return 4;\n'
            '    if (!cwv_cwa_mime_text(&info, mime, sizeof(mime))) return 5;\n'
            '    printf("%s\\n", mime);\n'
            '    return 0;\n'
            '}\n')
        binary = tmp / "mime_probe"
        build = subprocess.run(["gcc", "-std=c11", "-I", str(HERE.parent / "sources/shared/sources"),
                                str(probe), str(HERE.parent / "sources/shared/sources/core/cwv_cwa.c"),
                                "-o", str(binary)], capture_output=True)
        if build.returncode != 0:
            check(False, "runtime MIME probe failed to build:\n" + build.stderr.decode())
        else:
            target, _ = pack(tmp, surround, "vita")
            run = subprocess.run([str(binary), str(target)], capture_output=True)
            check(run.returncode == 0 and run.stdout.decode().strip() == "audio/wav",
                  "native parser reports the MIME chunk (rc=%d, out=%r)"
                  % (run.returncode, run.stdout.decode().strip()))

    if FAILURES:
        print("\n%d FAILURE(S)" % len(FAILURES))
        return 1
    print("\nALL CWA PROFILE CASES PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
