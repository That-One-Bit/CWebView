#!/usr/bin/env python3
"""Pack/unpack audio assets in the shared CWebView Audio (CWA) container.

CWA preserves the original audio bytes. It does not transcode or promise
that a target platform has a decoder for the selected codec.
"""
from __future__ import annotations
import argparse
import pathlib
import struct
import sys

MAGIC = b"CWAF"
VERSION = 1
HEADER = struct.Struct("<4sHHHHIQ")
CHUNK = struct.Struct("<4sI")
DATA = b"DATA"
META = b"META"

MEDIA = {
    "wav": 1, "mp3": 2, "m4a": 3, "mp4": 3,
    "aac": 4, "ogg": 5, "oga": 5, "opus": 5,
    "flac": 6, "mid": 7, "midi": 7,
}
CODEC = {
    "wav": 2, "mp3": 16, "m4a": 17, "mp4": 17,
    "aac": 17, "ogg": 18, "oga": 18, "opus": 19,
    "flac": 20, "mid": 21, "midi": 21,
}


def parse_cwa(blob: bytes) -> tuple[tuple[int, int, int, int, int], bytes]:
    """Validate a complete CWA v1 file and return its header fields and DATA."""
    if len(blob) < HEADER.size:
        raise ValueError("truncated CWA header")
    magic, version, flags, media, codec, header_size, data_size = HEADER.unpack_from(blob)
    if magic != MAGIC or version != VERSION or flags != 0:
        raise ValueError("invalid or unsupported CWA header")
    if header_size < HEADER.size or header_size > len(blob):
        raise ValueError("invalid CWA header size")
    if data_size > 0xFFFFFFFF:
        raise ValueError("CWA v1 DATA chunks cannot exceed 4 GiB minus one byte")

    pos = header_size
    payload = None
    seen_meta = False
    while pos < len(blob):
        if len(blob) - pos < CHUNK.size:
            raise ValueError("truncated CWA chunk header")
        kind, size = CHUNK.unpack_from(blob, pos)
        pos += CHUNK.size
        if size > len(blob) - pos:
            raise ValueError("truncated CWA chunk payload")
        if kind == DATA:
            if payload is not None or size != data_size:
                raise ValueError("duplicate DATA chunk or data_size mismatch")
            payload = blob[pos:pos + size]
        elif kind == META:
            if seen_meta:
                raise ValueError("duplicate META chunk")
            seen_meta = True
        pos += size
    if payload is None:
        raise ValueError("missing DATA chunk")
    return (version, media, codec, header_size, data_size), payload


def pack(source: pathlib.Path, target: pathlib.Path, media: int | None,
         codec: int | None) -> None:
    raw = source.read_bytes()
    # A build or batch conversion may encounter a resource that is already
    # wrapped. Validate it and copy it byte-for-byte; never create CWA-in-CWA.
    if raw.startswith(MAGIC):
        parse_cwa(raw)
        if source.resolve() != target.resolve():
            target.write_bytes(raw)
        return
    ext = source.suffix.lower().lstrip(".")
    media = media if media is not None else MEDIA.get(ext, 0)
    codec = codec if codec is not None else CODEC.get(ext, 0)
    if not media or not codec:
        raise ValueError("unknown audio extension; provide --media and --codec")
    if len(raw) > 0xFFFFFFFF:
        raise ValueError("CWA v1 DATA chunks cannot exceed 4 GiB minus one byte")
    meta = ("source=" + source.name).encode("utf-8")
    with target.open("wb") as out:
        out.write(HEADER.pack(MAGIC, VERSION, 0, media, codec, HEADER.size, len(raw)))
        out.write(CHUNK.pack(DATA, len(raw)))
        out.write(raw)
        out.write(CHUNK.pack(META, len(meta)))
        out.write(meta)


def unpack(source: pathlib.Path, target: pathlib.Path) -> None:
    _header, payload = parse_cwa(source.read_bytes())
    target.write_bytes(payload)


def validate(source: pathlib.Path) -> None:
    header, payload = parse_cwa(source.read_bytes())
    _version, media, codec, _header_size, data_size = header
    print(f"valid CWA v1: {source} ({data_size} DATA bytes, media={media}, codec={codec})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p_pack = sub.add_parser("pack", help="wrap an audio file without transcoding")
    p_pack.add_argument("input", type=pathlib.Path)
    p_pack.add_argument("output", type=pathlib.Path)
    p_pack.add_argument("--media", type=int, help="override CWA media type ID")
    p_pack.add_argument("--codec", type=int, help="override CWA codec ID")
    p_unpack = sub.add_parser("unpack", help="extract original audio bytes")
    p_unpack.add_argument("input", type=pathlib.Path)
    p_unpack.add_argument("output", type=pathlib.Path)
    p_validate = sub.add_parser("validate", help="check a CWA file without changing it")
    p_validate.add_argument("input", type=pathlib.Path)
    args = parser.parse_args()
    try:
        if args.command == "pack":
            pack(args.input, args.output, args.media, args.codec)
        elif args.command == "unpack":
            unpack(args.input, args.output)
        else:
            validate(args.input)
    except (OSError, ValueError) as exc:
        print(f"cwa_pack: {exc}", file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
