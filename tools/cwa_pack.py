#!/usr/bin/env python3
"""Pack, unpack, and validate native CWA audio assets.

CWA v2 stores a compact native PCM representation for the runtime and a
compressed exact copy of the imported source for byte-identical unpacking.
WAV PCM/IEEE-float is decoded internally. Other formats can be imported via
an installed FFmpeg executable, without adding codec libraries to console builds.
"""
from __future__ import annotations
import argparse
import math
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from cwa_codec import (MAGIC, HEADER, CHUNK, VERSION, FMT_SIGNED, FMT_FLOAT32,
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



# ---------------------------------------------------------------------------
# (87) Source MIME, multi-channel downmix and per-platform quality profiles.
#
# ORIG keeps the exact imported file, so the container also records what that
# file WAS: the MIME chunk names the original type (audio/wav, audio/mpeg,
# ...), independent of CWA being the transport.
# ---------------------------------------------------------------------------

MIME_BY_EXT = {
    "wav": "audio/wav", "mp3": "audio/mpeg", "m4a": "audio/mp4",
    "mp4": "audio/mp4", "aac": "audio/aac", "ogg": "audio/ogg",
    "oga": "audio/ogg", "opus": "audio/ogg", "flac": "audio/flac",
    "mid": "audio/midi", "midi": "audio/midi",
}

# Quality/performance ladder (user direction, 87). Depth never increases: a
# profile can only reduce what the source provides.
#   windows - keep 24-bit sources, up to 96 kHz (plenty of CPU and memory)
#   wiiu    - S16, up to 48 kHz (memory-rich console, hardware mixer is S16)
#   vita    - S16, up to 48 kHz (hardware output is S16; card space is tight)
#   wii     - S16, up to 32 kHz (88 MB RAM, slow CPU, small card)
PROFILES = {
    "native": {"bits": None, "max_rate": 384000},
    "windows": {"bits": 24, "max_rate": 96000},
    "wiiu": {"bits": 16, "max_rate": 48000},
    "vita": {"bits": 16, "max_rate": 48000},
    "wii": {"bits": 16, "max_rate": 32000},
}


def guess_mime(path, blob):
    if len(blob) >= 12 and blob[:4] == b"RIFF" and blob[8:12] == b"WAVE":
        return "audio/wav"
    if blob[:4] == b"fLaC":
        return "audio/flac"
    if blob[:4] == b"OggS":
        return "audio/ogg"
    if blob[:3] == b"ID3" or (len(blob) > 1 and blob[0] == 0xFF and (blob[1] & 0xE0) == 0xE0):
        return "audio/mpeg"
    if len(blob) >= 8 and blob[4:8] == b"ftyp":
        return "audio/mp4"
    return MIME_BY_EXT.get(path.suffix.lower().lstrip("."), "application/octet-stream")


def _read_sample(pcm, index, bits, fmt):
    if fmt == 2:
        return struct.unpack_from("<f", pcm, index * 4)[0]
    width = bits // 8
    raw = int.from_bytes(pcm[index * width:(index + 1) * width], "little", signed=True)
    return raw / float(1 << (bits - 1))


def _write_sample(out, index, value, bits, fmt):
    if fmt == 2:
        struct.pack_into("<f", out, index * 4, value)
        return
    width = bits // 8
    scale = 1 << (bits - 1)
    limit = scale - 1
    v = int(round(value * scale))
    if v > limit:
        v = limit
    elif v < -scale:
        v = -scale
    out[index * width:(index + 1) * width] = v.to_bytes(width, "little", signed=True)


def downmix_to_stereo(pcm, channels, bits, frames, fmt):
    """ITU-R BS.775 downmix: L/R + 0.707*C + 0.707*surround, LFE dropped.

    The runtime only plays mono/stereo, so packing anything wider produced a
    file that was valid but undecodable at playback time. Mixing here keeps the
    stereo image correct and ORIG still holds the untouched multichannel source.
    """
    if channels <= 2:
        return pcm, channels
    width = 4 if fmt == 2 else bits // 8
    out = bytearray(frames * 2 * width)
    surround = {5: (2, 3), 6: (4, 5), 7: (4, 5), 8: (6, 7)}
    back = surround.get(channels, (channels - 2, channels - 1))
    k = 0.70710678
    for f in range(frames):
        base = f * channels
        left = _read_sample(pcm, base + 0, bits, fmt)
        right = _read_sample(pcm, base + 1, bits, fmt)
        if channels >= 3:
            centre = _read_sample(pcm, base + 2, bits, fmt)
            left += k * centre
            right += k * centre
        left += k * _read_sample(pcm, base + back[0], bits, fmt)
        right += k * _read_sample(pcm, base + back[1], bits, fmt)
        _write_sample(out, f * 2 + 0, max(-1.0, min(1.0, left)), bits, fmt)
        _write_sample(out, f * 2 + 1, max(-1.0, min(1.0, right)), bits, fmt)
    return bytes(out), 2


def convert_depth(pcm, bits_in, bits_out, frames, channels, fmt):
    if bits_in == bits_out and fmt != 2:
        return pcm
    width_in = 4 if fmt == 2 else bits_in // 8
    width_out = 4 if fmt == 2 else bits_out // 8
    out = bytearray(frames * channels * width_out)
    shift = bits_in - bits_out
    for i in range(frames * channels):
        if fmt == 2:
            value = struct.unpack_from("<f", pcm, i * 4)[0]
            _write_sample(out, i, value, bits_out, 1)
            continue
        raw = int.from_bytes(pcm[i * width_in:(i + 1) * width_in], "little", signed=True)
        if shift > 0:
            half = 1 << (shift - 1)
            raw = (raw + half) >> shift if raw >= 0 else -(((-raw) + half) >> shift)
            limit = (1 << (bits_out - 1)) - 1
            raw = max(-limit - 1, min(limit, raw))
        else:
            raw <<= (-shift)
        out[i * width_out:(i + 1) * width_out] = raw.to_bytes(width_out, "little", signed=True)
    return bytes(out)


def resample(pcm, channels, bits, fmt, rate_in, rate_out):
    """Lanczos-3 resample at build time; anti-aliases when downsampling."""
    width = 4 if fmt == 2 else bits // 8
    frames_in = len(pcm) // (width * channels)
    if rate_in == rate_out or frames_in == 0:
        return pcm, rate_in, frames_in
    frames_out = int(round(frames_in * rate_out / float(rate_in)))
    if frames_out <= 0:
        return b"", rate_out, 0
    ratio = rate_in / float(rate_out)
    cutoff = min(1.0, rate_out / float(rate_in))
    taps = 3
    span = taps / cutoff
    out = bytearray(frames_out * channels * width)
    for ch in range(channels):
        source = [_read_sample(pcm, ch + f * channels, bits, fmt) for f in range(frames_in)]
        for i in range(frames_out):
            centre = i * ratio
            lo = max(0, int(centre - span) - 1)
            hi = min(frames_in - 1, int(centre + span) + 1)
            total = 0.0
            weight_sum = 0.0
            for j in range(lo, hi + 1):
                x = (centre - j) * cutoff
                if abs(x) < 1e-9:
                    w = 1.0
                elif abs(x) >= taps:
                    continue
                else:
                    px = math.pi * x
                    w = (math.sin(px) / px) * (math.sin(px / taps) / (px / taps))
                total += source[j] * w
                weight_sum += w
            value = total / weight_sum if weight_sum else 0.0
            _write_sample(out, ch + i * channels, max(-1.0, min(1.0, value)), bits, fmt)
    return bytes(out), rate_out, frames_out


def pack(source: pathlib.Path, target: pathlib.Path, verify_samples: bool = False,
         decode_bits: str = "auto", profile: str = "native"):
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
    if profile not in PROFILES:
        raise ValueError("unknown profile: " + profile)
    spec = PROFILES[profile]
    mime = guess_mime(source, original)
    notes = []
    if channels > 2:
        pcm, channels = downmix_to_stereo(pcm, channels, bits, frames, sample_format)
        notes.append("downmixed %d->2 channels (ITU-R BS.775)" % decoded[2])
    if spec["bits"] is not None and bits > spec["bits"] and sample_format != 2:
        pcm = convert_depth(pcm, bits, spec["bits"], frames, channels, sample_format)
        notes.append("%d->%d bit" % (bits, spec["bits"]))
        bits = spec["bits"]
    if rate > spec["max_rate"]:
        pcm, rate, frames = resample(pcm, channels, bits, sample_format, rate,
                                     spec["max_rate"])
        notes.append("resampled to %d Hz" % rate)
    if notes:
        print("cwa_pack: " + source.name + ": " + ", ".join(notes), file=sys.stderr)
    result = build_cwa(original, source.name, pcm, rate, channels, bits,
                       frames, sample_format, media, source_mime=mime)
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



def info(source: pathlib.Path):
    blob = source.read_bytes()
    if blob.startswith(MAGIC):
        parsed = parse_cwa_v2(blob, decode=False)
        print("format      CWA v2 (native)")
        print("source      %s (%s)" % (cwv_media_name(parsed["media"]), parsed["mime"] or "unrecorded"))
        print("audio       %d Hz, %d ch, %d bit, %d frames (%.2f s)" % (
            parsed["sample_rate"], parsed["channels"], parsed["bits"],
            parsed["frames"], parsed["frames"] / float(parsed["sample_rate"])))
        sizes = _chunk_sizes(blob)
        print("samp        %d bytes" % sizes.get(b"SAMP", 0))
        print("orig        %d bytes (%s)" % (sizes.get(b"ORIG", 0), original_method_name(blob)))
        if b"META" in sizes:
            print("meta        %d bytes" % sizes[b"META"])
        print("total       %d bytes" % len(blob))
        return
    raise ValueError("not a CWA file")


def _chunk_sizes(blob):
    header_size = struct.unpack_from("<I", blob, 12)[0]
    sizes = {}
    pos = header_size
    while pos + CHUNK.size <= len(blob):
        tag, size = CHUNK.unpack_from(blob, pos)
        sizes[tag] = size
        pos += CHUNK.size + size
    return sizes


def original_method_name(blob):
    header_size = struct.unpack_from("<I", blob, 12)[0]
    pos = header_size
    while pos + CHUNK.size <= len(blob):
        tag, size = CHUNK.unpack_from(blob, pos)
        if tag == b"ORIG" and size >= 1:
            return "raw" if blob[pos + CHUNK.size] == 0 else "deflate"
        pos += CHUNK.size + size
    return "unknown"


def cwv_media_name(media):
    return {1: "WAV", 2: "MP3", 3: "MP4 audio", 4: "AAC", 5: "Ogg",
            6: "FLAC", 7: "MIDI"}.get(media, "unknown")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("pack", help="convert source audio to native CWA")
    p.add_argument("input", type=pathlib.Path); p.add_argument("output", type=pathlib.Path)
    p.add_argument("--verify-samples", action="store_true",
                    help="decode the newly encoded PCM and compare every sample (slower)")
    p.add_argument("--decode-bits", choices=("auto", "16", "24", "32"), default="auto",
                    help="build-time conversion depth for compressed sources (default: auto)")
    p.add_argument("--profile", choices=tuple(PROFILES), default="native",
                    help="native quality profile: native (keep source), windows, wiiu, vita, wii")
    i = sub.add_parser("info", help="print container properties without decoding samples")
    i.add_argument("input", type=pathlib.Path)
    u = sub.add_parser("unpack", help="restore the exact original source file")
    u.add_argument("input", type=pathlib.Path); u.add_argument("output", type=pathlib.Path)
    v = sub.add_parser("validate", help="validate a CWA asset")
    v.add_argument("input", type=pathlib.Path)
    v.add_argument("--deep", action="store_true",
                    help="decode every native sample block (slower for long tracks)")
    args = parser.parse_args()
    try:
        if args.command == "pack":
            pack(args.input, args.output, args.verify_samples, args.decode_bits, args.profile)
        elif args.command == "unpack": unpack(args.input, args.output)
        elif args.command == "info": info(args.input)
        else: validate(args.input, args.deep)
    except (OSError, ValueError, struct.error) as exc:
        print("cwa_pack: " + str(exc), file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
