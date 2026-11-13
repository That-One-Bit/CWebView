"""Native CWA v2 PCM codec and container helpers.

The runtime representation is independent of the imported media format.
Source bytes are retained in ORIG (raw or zlib-compressed) for exact unpacking.
"""
from __future__ import annotations
import struct
import zlib

MAGIC = b"CWAF"
VERSION = 2
HEADER = struct.Struct("<4sHHHHIQ")
CHUNK = struct.Struct("<4sI")
AUDIO = struct.Struct("<IHHQHH")
ORIG = struct.Struct("<BQ")
SAMP = b"SAMP"
AUDI = b"AUDI"
ORIG_CHUNK = b"ORIG"
META = b"META"
MIME = b"MIME"  # original source MIME type (UTF-8, not NUL-terminated)
CODEC_RICE = 32
FMT_SIGNED = 1
FMT_FLOAT32 = 2
BLOCK_FRAMES = 4096


def _chunk(tag: bytes, payload: bytes) -> bytes:
    return CHUNK.pack(tag, len(payload)) + payload


def _signed_sample(raw: bytes, bits: int) -> int:
    value = int.from_bytes(raw, "little", signed=False)
    if value & (1 << (bits - 1)):
        value -= 1 << bits
    return value


def _sample_bytes(value: int, bits: int) -> bytes:
    return (int(value) & ((1 << bits) - 1)).to_bytes(bits // 8, "little", signed=False)


def _zigzag(value: int) -> int:
    return value * 2 if value >= 0 else (-value * 2) - 1


def _unzigzag(value: int) -> int:
    return value >> 1 if not (value & 1) else -((value >> 1) + 1)


class _BitReader:
    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def bit(self) -> int:
        if self.pos >= len(self.data) * 8:
            raise ValueError("truncated CWA Rice bitstream")
        result = (self.data[self.pos >> 3] >> (7 - (self.pos & 7))) & 1
        self.pos += 1
        return result

    def bits(self, count: int) -> int:
        value = 0
        for _ in range(count):
            value = (value << 1) | self.bit()
        return value


def _rice_encode(values: list[int], k: int) -> bytes:
    # Pack a whole unary/remainder code into an integer accumulator instead
    # of appending one Python operation per bit. This matters for long tracks.
    output = bytearray()
    accumulator = 0
    used = 0
    mask = (1 << k) - 1 if k else 0
    for value in values:
        code = _zigzag(value)
        quotient = code >> k
        if quotient > 0x100000:
            raise ValueError("Rice quotient too large")
        accumulator <<= quotient
        accumulator = (accumulator << 1) | 1
        used += quotient + 1
        if k:
            accumulator = (accumulator << k) | (code & mask)
            used += k
        while used >= 8:
            shift = used - 8
            output.append((accumulator >> shift) & 0xFF)
            used -= 8
            accumulator &= (1 << used) - 1 if used else 0
    if used:
        output.append((accumulator << (8 - used)) & 0xFF)
    return bytes(output)


def _rice_decode(data: bytes, count: int, k: int) -> list[int]:
    reader = _BitReader(data)
    values = []
    for _ in range(count):
        quotient = 0
        while reader.bit() == 0:
            quotient += 1
            if quotient > 0x100000:
                raise ValueError("invalid CWA Rice quotient")
        code = (quotient << k) | (reader.bits(k) if k else 0)
        values.append(_unzigzag(code))
    # Only zero padding in the final byte is permitted.
    if (reader.pos + 7) // 8 != len(data):
        raise ValueError("extra bytes in CWA Rice stream")
    if reader.pos & 7:
        unused = 8 - (reader.pos & 7)
        if data[-1] & ((1 << unused) - 1):
            raise ValueError("nonzero CWA Rice padding bits")
    return values


def _best_rice(deltas: list[int]) -> tuple[int, bytes]:
    # Estimate the optimal Rice parameter from exact code lengths, then encode
    # once. The predictor order is selected by the caller.
    if not deltas:
        return 0, b""
    average = sum(_zigzag(value) for value in deltas) // len(deltas)
    center = max(0, min(31, average.bit_length() - 1))
    candidates = range(max(0, center - 1), min(31, center + 1) + 1)
    best_k = min(candidates, key=lambda k: sum((_zigzag(v) >> k) + 1 + k for v in deltas))
    return best_k, _rice_encode(deltas, best_k)


def _encode_samples_python(samples: bytes, frames: int, channels: int,
                           bits: int, sample_format: int) -> bytes:
    """Encode interleaved PCM bytes to block-independent CWA SAMP data.

    Integer PCM is losslessly delta/Rice coded. Float32 is stored as exact
    IEEE-754 bytes in raw blocks (no float quantization or normalization).
    """
    width = bits // 8
    if bits not in (8, 16, 24, 32) or channels < 1 or channels > 8:
        raise ValueError("unsupported CWA sample layout")
    if sample_format not in (FMT_SIGNED, FMT_FLOAT32):
        raise ValueError("unsupported CWA sample format")
    if sample_format == FMT_FLOAT32 and bits != 32:
        raise ValueError("CWA float samples must be 32-bit")
    if len(samples) != frames * channels * width:
        raise ValueError("PCM sample byte count does not match frame count")

    output = bytearray()
    frame = 0
    while frame < frames:
        block_frames = min(BLOCK_FRAMES, frames - frame)
        start = frame * channels * width
        end = (frame + block_frames) * channels * width
        raw = samples[start:end]
        # Float bit patterns are kept exact; no lossy float-to-int conversion.
        if sample_format == FMT_FLOAT32:
            output += struct.pack("<IB3x", block_frames, 0) + raw
            frame += block_frames
            continue

        per_channel = []
        for channel in range(channels):
            values = []
            for i in range(block_frames):
                offset = ((frame + i) * channels + channel) * width
                values.append(_signed_sample(samples[offset:offset + width], bits))
            best = None
            for order in range(min(4, block_frames - 1) + 1):
                if order == 0:
                    residuals = values
                elif order == 1:
                    residuals = [values[i] - values[i - 1] for i in range(1, len(values))]
                elif order == 2:
                    residuals = [values[i] - (2 * values[i - 1] - values[i - 2])
                                 for i in range(2, len(values))]
                elif order == 3:
                    residuals = [values[i] - (3 * values[i - 1] - 3 * values[i - 2] + values[i - 3])
                                 for i in range(3, len(values))]
                else:
                    residuals = [values[i] - (4 * values[i - 1] - 6 * values[i - 2] +
                                               4 * values[i - 3] - values[i - 4])
                                 for i in range(4, len(values))]
                k, encoded = _best_rice(residuals)
                seeds = b"".join(_sample_bytes(value, bits) for value in values[:order])
                candidate = (8 + len(seeds) + len(encoded), order, k, seeds, encoded)
                if best is None or candidate[0] < best[0]:
                    best = candidate
            per_channel.append(best)

        compressed = bytearray(struct.pack("<IB3x", block_frames, 1))
        for _size, order, k, seeds, encoded in per_channel:
            compressed += struct.pack("<BBHI", k, order, 0, len(encoded))
            compressed += seeds + encoded
        if len(compressed) >= 8 + len(raw):
            output += struct.pack("<IB3x", block_frames, 0) + raw
        else:
            output += compressed
        frame += block_frames
    return bytes(output)


try:
    from cwa_codec_native import encode_samples as _native_encode_samples
except ImportError:
    _native_encode_samples = None


def encode_samples(samples: bytes, frames: int, channels: int,
                   bits: int, sample_format: int) -> bytes:
    """Encode using the optional C extension, with a pure-Python fallback."""
    if _native_encode_samples is not None:
        return _native_encode_samples(samples, frames, channels, bits, sample_format)
    return _encode_samples_python(samples, frames, channels, bits, sample_format)


def decode_samples(data: bytes, frames: int, channels: int,
                   bits: int, sample_format: int) -> bytes:
    """Reference decoder used by tooling tests; mirrors the small C runtime."""
    width = bits // 8
    pos = 0
    done = 0
    out = bytearray()
    while done < frames:
        if len(data) - pos < 8:
            raise ValueError("truncated CWA sample block")
        count, mode = struct.unpack_from("<IB", data, pos)
        pos += 8
        if count == 0 or count > frames - done:
            raise ValueError("invalid CWA sample block frame count")
        if mode == 0:
            size = count * channels * width
            if size > len(data) - pos:
                raise ValueError("truncated CWA raw sample block")
            out += data[pos:pos + size]
            pos += size
        elif mode == 1 and sample_format == FMT_SIGNED:
            channel_values = []
            for _channel in range(channels):
                if len(data) - pos < 8 + width:
                    raise ValueError("truncated CWA Rice channel header")
                k, order, reserved, byte_count = struct.unpack_from("<BBHI", data, pos)
                pos += 8
                seed_count = order
                seed_bytes = seed_count * width
                if k > 31 or order > 4 or reserved or seed_count > count or byte_count > len(data) - pos - seed_bytes:
                    raise ValueError("invalid CWA Rice channel data size")
                values = []
                for _seed in range(seed_count):
                    values.append(_signed_sample(data[pos:pos + width], bits))
                    pos += width
                encoded = data[pos:pos + byte_count]
                pos += byte_count
                residuals = _rice_decode(encoded, count - seed_count, k)
                for residual in residuals:
                    if order == 0:
                        values.append(residual)
                    elif order == 1:
                        values.append(values[-1] + residual)
                    elif order == 2:
                        values.append(2 * values[-1] - values[-2] + residual)
                    elif order == 3:
                        values.append(3 * values[-1] - 3 * values[-2] + values[-3] + residual)
                    else:
                        values.append(4 * values[-1] - 6 * values[-2] +
                                      4 * values[-3] - values[-4] + residual)
                lo = -(1 << (bits - 1))
                hi = (1 << (bits - 1)) - 1
                if any(value < lo or value > hi for value in values):
                    raise ValueError("CWA Rice sample exceeds sample width")
                channel_values.append(values)
            for i in range(count):
                for channel in range(channels):
                    out += _sample_bytes(channel_values[channel][i], bits)
        else:
            raise ValueError("unknown CWA sample block mode")
        done += count
    if pos != len(data):
        raise ValueError("extra bytes after CWA sample blocks")
    return bytes(out)


def build_cwa(source_bytes: bytes, source_name: str, sample_bytes: bytes,
              sample_rate: int, channels: int, bits: int, frames: int,
              sample_format: int, media_type: int,
              source_mime: str = "application/octet-stream") -> bytes:
    sample_data = encode_samples(sample_bytes, frames, channels, bits, sample_format)
    audio = AUDIO.pack(sample_rate, channels, bits, frames, sample_format, 0)
    compressed = zlib.compress(source_bytes, 9)
    if len(compressed) < len(source_bytes):
        original = ORIG.pack(1, len(source_bytes)) + compressed
    else:
        original = ORIG.pack(0, len(source_bytes)) + source_bytes
    meta = ("source=" + source_name + "\nsource_bytes=" + str(len(source_bytes))).encode("utf-8", "replace")
    mime = source_mime.strip().encode("utf-8", "replace")
    if not mime or len(mime) > 128 or any(c < 0x20 or c > 0x7E for c in mime):
        raise ValueError("invalid source MIME type")
    chunks = (_chunk(SAMP, sample_data) + _chunk(AUDI, audio) + _chunk(ORIG_CHUNK, original) +
              _chunk(MIME, mime) + _chunk(META, meta))
    header = HEADER.pack(MAGIC, VERSION, 0, media_type, CODEC_RICE,
                         HEADER.size, len(sample_data))
    return header + chunks


def _validated_mime(raw):
    if raw is None:
        return ""
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        raise ValueError("invalid CWA MIME chunk")
    if not text or len(text) > 128 or any(ord(c) < 0x20 or ord(c) > 0x7E for c in text):
        raise ValueError("invalid CWA MIME chunk")
    return text


def parse_cwa_v2(blob: bytes, decode: bool = True):
    if len(blob) < HEADER.size:
        raise ValueError("truncated CWA header")
    magic, version, flags, media, codec, header_size, sample_size = HEADER.unpack_from(blob)
    if (magic != MAGIC or version != VERSION or flags != 0 or
            codec != CODEC_RICE or header_size < HEADER.size or header_size > len(blob)):
        raise ValueError("invalid CWA v2 header")
    chunks = {}
    pos = header_size
    while pos < len(blob):
        if len(blob) - pos < CHUNK.size:
            raise ValueError("truncated CWA chunk header")
        tag, size = CHUNK.unpack_from(blob, pos)
        pos += CHUNK.size
        if size > len(blob) - pos:
            raise ValueError("truncated CWA chunk")
        if tag in (SAMP, AUDI, ORIG_CHUNK, META, MIME):
            if tag in chunks:
                raise ValueError("duplicate CWA %s chunk" % tag.decode())
            chunks[tag] = blob[pos:pos + size]
        pos += size
    if SAMP not in chunks or len(chunks[SAMP]) != sample_size or AUDI not in chunks or ORIG_CHUNK not in chunks:
        raise ValueError("CWA v2 requires matching SAMP, AUDI, and ORIG chunks")
    if len(chunks[AUDI]) != AUDIO.size:
        raise ValueError("invalid CWA AUDI chunk")
    rate, channels, bits, frames, sample_format, reserved = AUDIO.unpack(chunks[AUDI])
    if reserved or rate < 8000 or rate > 384000 or not frames or channels < 1 or channels > 8 or bits not in (8, 16, 24, 32):
        raise ValueError("invalid CWA audio properties")
    if sample_format not in (FMT_SIGNED, FMT_FLOAT32) or (sample_format == FMT_FLOAT32 and bits != 32):
        raise ValueError("unsupported CWA sample format")
    original = chunks[ORIG_CHUNK]
    if len(original) < ORIG.size:
        raise ValueError("truncated CWA ORIG chunk")
    method, original_size = ORIG.unpack_from(original)
    payload = original[ORIG.size:]
    if method == 0:
        original_bytes = payload
    elif method == 1:
        decoder = zlib.decompressobj()
        original_bytes = decoder.decompress(payload, original_size + 1)
        if len(original_bytes) > original_size or decoder.unconsumed_tail or not decoder.eof or decoder.unused_data:
            raise ValueError("invalid or oversized compressed CWA ORIG data")
    else:
        raise ValueError("unknown CWA ORIG compression method")
    if len(original_bytes) != original_size:
        raise ValueError("CWA ORIG size mismatch")
    decoded = decode_samples(chunks[SAMP], frames, channels, bits, sample_format) if decode else None
    return {
        "media": media, "codec": codec, "sample_rate": rate,
        "channels": channels, "bits": bits, "frames": frames,
        "sample_format": sample_format, "samples": decoded,
        "original": original_bytes, "meta": chunks.get(META, b""),
        "mime": _validated_mime(chunks.get(MIME))
    }
