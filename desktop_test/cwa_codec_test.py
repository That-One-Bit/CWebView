#!/usr/bin/env python3
"""Lossless native CWA sample-codec tests across supported sample layouts."""
import random
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from cwa_codec import (FMT_FLOAT32, FMT_SIGNED, build_cwa, decode_samples,
                       encode_samples, parse_cwa_v2, _encode_samples_python)


def pack_int(values, bits):
    width = bits // 8
    return b"".join((int(v) & ((1 << bits) - 1)).to_bytes(width, "little") for v in values)


def main():
    rng = random.Random(31767)
    for bits in (8, 16, 24, 32):
        low, high = -(1 << (bits - 1)), (1 << (bits - 1)) - 1
        values = [low, high, 0, -1, 1] + [rng.randint(low, high) for _ in range(600)]
        # Exercise multi-channel interleaving and a block boundary.
        values = values[:]
        channels = 2
        if len(values) % channels:
            values.append(0)
        raw = pack_int(values, bits)
        frames = len(values) // channels
        encoded = encode_samples(raw, frames, channels, bits, FMT_SIGNED)
        reference = _encode_samples_python(raw, frames, channels, bits, FMT_SIGNED)
        assert encoded == reference, "native/Python encoder mismatch at %d bits" % bits
        decoded = decode_samples(encoded, frames, channels, bits, FMT_SIGNED)
        assert decoded == raw, "integer PCM mismatch at %d bits" % bits

    float_values = [0.0, -1.0, 1.0, 0.25, -0.5, float("inf"), float("nan")]
    float_raw = struct.pack("<7f", *float_values)
    encoded = encode_samples(float_raw, 7, 1, 32, FMT_FLOAT32)
    assert encoded == _encode_samples_python(float_raw, 7, 1, 32, FMT_FLOAT32)
    assert decode_samples(encoded, 7, 1, 32, FMT_FLOAT32) == float_raw

    # Full container self-check: exact source restoration and native samples.
    pcm = pack_int([0, 120, 240, 360, 240, 120, 0, -120], 16)
    source = b"test-source-bytes\x00\xff"
    cwa = build_cwa(source, "source.bin", pcm, 48000, 1, 16, 8, FMT_SIGNED, 1)
    parsed = parse_cwa_v2(cwa)
    assert parsed["samples"] == pcm and parsed["original"] == source
    assert parse_cwa_v2(cwa, decode=False)["samples"] is None
    print("CWA CODEC TEST PASSED (8/16/24/32-bit PCM, float32, exact ORIG)")

if __name__ == "__main__":
    main()
