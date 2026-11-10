#!/usr/bin/env python3
"""Pack, unpack, and validate native CWA audio assets.

CWA v2 stores a compact native PCM representation for the runtime and a
compressed exact copy of the imported source for byte-identical unpacking.
WAV PCM/IEEE-float is decoded internally. Other formats can be imported via
an installed FFmpeg executable, without adding codec libraries to console builds.
"""
from __future__ import annotations
import argparse
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from cwa_codec import (MAGIC, HEADER, VERSION, FMT_SIGNED, FMT_FLOAT32,
                       build_cwa, parse_cwa_v2)

MEDIA = {"wav": 1, "mp3": 2, "m4a": 3, "mp4": 3, "aac": 4,
         "ogg": 5, "oga": 5, "opus": 5, "flac": 6}


def _parse_wav(blob: bytes):
    if len(blob) < 12 or blob[:4] != b"RIFF" or blob[8:12] != b"WAVE":
        raise ValueError("not a RIFF/WAVE file")
    riff_end = struct.unpack_from("<I", blob, 4)[0] + 8
    if riff_end > len(blob) or riff_end < 12:
        raise ValueError("invalid RIFF size")
    pos = 12
    fmt = None
    pcm = None
    while pos < riff_end:
        if riff_end - pos < 8:
            raise ValueError("truncated WAV chunk header")
        tag = blob[pos:pos + 4]
        size = struct.unpack_from("<I", blob, pos + 4)[0]
        start = pos + 8
        end = start + size
        if end > riff_end:
            raise ValueError("WAV chunk exceeds RIFF bounds")
        if tag == b"fmt ":
            if fmt is not None or size < 16:
                raise ValueError("invalid or duplicate WAV fmt chunk")
            encoding, channels, rate, byte_rate, align, bits = struct.unpack_from("<HHIIHH", blob, start)
            if encoding == 0xFFFE and size >= 40:
                valid_bits = struct.unpack_from("<H", blob, start + 18)[0]
                guid = blob[start + 24:start + 40]
                if guid == bytes.fromhex("0100000000001000800000aa00389b71"):
                    encoding = 1
                elif guid == bytes.fromhex("0300000000001000800000aa00389b71"):
                    encoding = 3
                else:
                    raise ValueError("unsupported WAVEFORMATEXTENSIBLE subformat")
                if valid_bits != bits:
                    raise ValueError("WAVEFORMATEXTENSIBLE valid bits must match sample depth")
            fmt = (encoding, channels, rate, byte_rate, align, bits)
        elif tag == b"data":
            if pcm is not None:
                raise ValueError("multiple WAV data chunks are not supported")
            pcm = blob[start:end]
        pos = end + (size & 1)
        if pos > riff_end:
            raise ValueError("missing WAV chunk padding byte")
    if fmt is None or pcm is None:
        raise ValueError("WAV is missing fmt or data chunk")
    encoding, channels, rate, byte_rate, align, bits = fmt
    if encoding not in (1, 3):
        raise ValueError("compressed WAV requires FFmpeg conversion")
    if channels < 1 or channels > 8 or not 8000 <= rate <= 384000:
        raise ValueError("unsupported WAV channel count or sample rate")
    if encoding == 1 and bits not in (8, 16, 24, 32):
        raise ValueError("unsupported integer WAV sample depth")
    if encoding == 3 and bits != 32:
        raise ValueError("only IEEE float32 WAV is supported")
    if align != channels * (bits // 8) or byte_rate != rate * align or not pcm or len(pcm) % align:
        raise ValueError("invalid WAV sample layout")
    if encoding == 1:
        # Canonical internal integer samples are signed; WAV 8-bit PCM is biased.
        if bits == 8:
            pcm = bytes((value ^ 0x80) for value in pcm)
        return pcm, rate, channels, bits, len(pcm) // align, FMT_SIGNED
    return pcm, rate, channels, bits, len(pcm) // align, FMT_FLOAT32


def _decode_with_ffmpeg(source: pathlib.Path, bits: int):
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise ValueError("this source format needs FFmpeg installed (WAV PCM/float is built in)")
    codec = {16: "pcm_s16le", 24: "pcm_s24le", 32: "pcm_s32le"}[bits]
    with tempfile.TemporaryDirectory(prefix="cwa_") as temp:
        decoded = pathlib.Path(temp) / "decoded.wav"
        command = [ffmpeg, "-v", "error", "-y", "-i", str(source),
                   "-map", "0:a:0", "-vn", "-c:a", codec, str(decoded)]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if result.returncode:
            message = result.stderr.decode("utf-8", "replace").strip()
            raise ValueError("FFmpeg decode failed: " + (message or "unknown error"))
        return _parse_wav(decoded.read_bytes())


def pack(source: pathlib.Path, target: pathlib.Path, verify_samples: bool = False,
         decode_bits: str = "auto"):
    original = source.read_bytes()
    if original.startswith(MAGIC):
        # Validate both supported versions before preserving an existing CWA.
        if len(original) < HEADER.size:
            raise ValueError("truncated CWA file")
        version = struct.unpack_from("<H", original, 4)[0]
        if version == 2:
            parse_cwa_v2(original, decode=False)
        elif version == 1:
            _validate_v1(original)
        else:
            raise ValueError("unsupported existing CWA version")
        if source.resolve() != target.resolve():
            target.write_bytes(original)
        return
    ext = source.suffix.lower().lstrip(".")
    media = MEDIA.get(ext)
    if media is None:
        raise ValueError("unsupported source extension: ." + ext)
    try:
        decoded = _parse_wav(original)
    except ValueError as wav_error:
        if ext == "wav" and "compressed WAV" not in str(wav_error):
            raise wav_error
        if decode_bits == "auto":
            # Lossy codecs are decoded to the S16 format used by all current
            # platform output backends. FLAC remains at 32-bit so its PCM
            # precision is not silently reduced; ORIG always preserves source.
            ffmpeg_bits = 32 if ext == "flac" else 16
        else:
            ffmpeg_bits = int(decode_bits)
        decoded = _decode_with_ffmpeg(source, ffmpeg_bits)
    pcm, rate, channels, bits, frames, sample_format = decoded
    result = build_cwa(original, source.name, pcm, rate, channels, bits,
                       frames, sample_format, media)
    # Verify the exact ORIG round-trip before committing. Optional full sample
    # verification is available for development and codec regression tests.
    parsed = parse_cwa_v2(result, decode=verify_samples)
    if parsed["original"] != original:
        raise ValueError("CWA source self-check failed; output was not written")
    if verify_samples and parsed["samples"] != pcm:
        raise ValueError("CWA sample self-check failed; output was not written")
    target.write_bytes(result)


def _validate_v1(blob: bytes):
    from cwa_v1 import validate_blob
    validate_blob(blob)


def unpack(source: pathlib.Path, target: pathlib.Path):
    blob = source.read_bytes()
    if len(blob) < HEADER.size or blob[:4] != MAGIC:
        raise ValueError("not a CWA file")
    version = struct.unpack_from("<H", blob, 4)[0]
    if version == 2:
        original = parse_cwa_v2(blob, decode=False)["original"]
    elif version == 1:
        original = _unpack_v1(blob)
    else:
        raise ValueError("unsupported CWA version")
    target.write_bytes(original)


def _unpack_v1(blob: bytes) -> bytes:
    _validate_v1(blob)
    pos = struct.unpack_from("<I", blob, 12)[0]
    data_size = struct.unpack_from("<Q", blob, 16)[0]
    found = None
    while pos < len(blob):
        if len(blob) - pos < 8:
            raise ValueError("truncated CWA v1 chunk")
        tag, size = struct.unpack_from("<4sI", blob, pos)
        pos += 8
        if size > len(blob) - pos:
            raise ValueError("truncated CWA v1 chunk payload")
        if tag == b"DATA":
            if found is not None or size != data_size:
                raise ValueError("invalid CWA v1 DATA chunk")
            found = blob[pos:pos + size]
        pos += size
    if found is None:
        raise ValueError("missing CWA v1 DATA chunk")
    return found


def validate(source: pathlib.Path, deep: bool = False):
    blob = source.read_bytes()
    if len(blob) < HEADER.size or blob[:4] != MAGIC:
        raise ValueError("not a CWA file")
    version = struct.unpack_from("<H", blob, 4)[0]
    if version == 2:
        item = parse_cwa_v2(blob, decode=deep)
        status = "deep-valid" if deep else "container-valid"
        print("%s CWA v2: %s (%d Hz, %d ch, %d-bit, %d frames; source=%d bytes)" %
              (status, source, item["sample_rate"], item["channels"], item["bits"],
               item["frames"], len(item["original"])))
    elif version == 1:
        _validate_v1(blob)
        print("valid legacy CWA v1: %s" % source)
    else:
        raise ValueError("unsupported CWA version")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("pack", help="convert source audio to native CWA")
    p.add_argument("input", type=pathlib.Path); p.add_argument("output", type=pathlib.Path)
    p.add_argument("--verify-samples", action="store_true",
                    help="decode the newly encoded PCM and compare every sample (slower)")
    p.add_argument("--decode-bits", choices=("auto", "16", "24", "32"), default="auto",
                    help="build-time conversion depth for compressed sources (default: auto)")
    u = sub.add_parser("unpack", help="restore the exact original source file")
    u.add_argument("input", type=pathlib.Path); u.add_argument("output", type=pathlib.Path)
    v = sub.add_parser("validate", help="validate a CWA asset")
    v.add_argument("input", type=pathlib.Path)
    v.add_argument("--deep", action="store_true",
                    help="decode every native sample block (slower for long tracks)")
    args = parser.parse_args()
    try:
        if args.command == "pack": pack(args.input, args.output, args.verify_samples, args.decode_bits)
        elif args.command == "unpack": unpack(args.input, args.output)
        else: validate(args.input, args.deep)
    except (OSError, ValueError, struct.error) as exc:
        print("cwa_pack: " + str(exc), file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
