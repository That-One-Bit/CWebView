#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
python3 - <<'PY'
import pathlib, struct, math
root = pathlib.Path('/tmp/cwv_cwa_v2')
root.mkdir(exist_ok=True)
def wav(name, encoding, bits, values):
    width = bits // 8
    if encoding == 1 and bits == 8:
        pcm = bytes(values)
    elif encoding == 3:
        pcm = b''.join(struct.pack('<f', v) for v in values)
    else:
        pcm = b''.join((int(v) & ((1 << bits) - 1)).to_bytes(width, 'little') for v in values)
    channels, rate = 1, 44100
    align = channels * width
    body = (b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, encoding, channels, rate,
            rate * align, align, bits) + b'data' + struct.pack('<I', len(pcm)) + pcm + (b'\x00' if len(pcm) & 1 else b''))
    (root / name).write_bytes(b'RIFF' + struct.pack('<I', len(body)) + body)
wav('source.wav', 1, 16, [0, 1200, 2400, 3600, 2400, 1200, 0, -1200])
wav('source8.wav', 1, 8, [0, 128, 255, 64, 192])
wav('source24.wav', 1, 24, [-8388608, -256, -1, 256, 8388607])
wav('source32.wav', 1, 32, [-2147483648, -65536, -1, 0, 65536, 2147483647])
wav('sourcef.wav', 3, 32, [-1.0, -0.5, 0.0, 0.5, 1.0, float('nan')])
wav('sine.wav', 1, 16, [int(math.sin(2 * math.pi * 440 * i / 44100) * 20000) for i in range(44100)])
PY
for name in source source8 source24 source32 sourcef; do
  python3 ../tools/cwa_pack.py pack "/tmp/cwv_cwa_v2/$name.wav" "/tmp/cwv_cwa_v2/$name.cwa"
done
gcc -std=gnu11 -Wall -Wextra -I../sources/shared/sources cwa_v2_test.c ../sources/shared/sources/core/cwv_cwa.c -o /tmp/cwv_cwa_v2_test
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/source.cwa s16
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/source8.cwa u8
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/source24.cwa s24
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/source32.cwa s32
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/sourcef.cwa f32
python3 ../tools/cwa_pack.py pack /tmp/cwv_cwa_v2/sine.wav /tmp/cwv_cwa_v2/sine.cwa
/tmp/cwv_cwa_v2_test /tmp/cwv_cwa_v2/sine.cwa sine
rm -f /tmp/cwv_cwa_v2_test
gcc -std=gnu11 -Wall -Wextra -I stubs -I ../sources/shared/sources \
  audio_v2_test.c ../sources/shared/sources/core/cwv_audio.c \
  ../sources/shared/sources/core/cwv_cwa.c ../sources/shared/sources/core/cwv_wav.c \
  -o /tmp/cwv_audio_v2_test
/tmp/cwv_audio_v2_test /tmp/cwv_cwa_v2/source.cwa
rm -f /tmp/cwv_audio_v2_test
