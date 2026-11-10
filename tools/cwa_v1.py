"""Read-only compatibility validation for the original CWA v1 layout."""
import struct

HEADER = struct.Struct("<4sHHHHIQ")
CHUNK = struct.Struct("<4sI")

def validate_blob(blob: bytes):
    if len(blob) < HEADER.size:
        raise ValueError("truncated CWA v1 header")
    magic, version, flags, _media, _codec, header_size, data_size = HEADER.unpack_from(blob)
    if magic != b"CWAF" or version != 1 or flags != 0:
        raise ValueError("invalid CWA v1 header")
    if header_size < HEADER.size or header_size > len(blob) or data_size > 0xFFFFFFFF:
        raise ValueError("invalid CWA v1 header size")
    pos = header_size
    found = False
    seen_meta = False
    while pos < len(blob):
        if len(blob) - pos < CHUNK.size:
            raise ValueError("truncated CWA v1 chunk header")
        tag, size = CHUNK.unpack_from(blob, pos)
        pos += CHUNK.size
        if size > len(blob) - pos:
            raise ValueError("truncated CWA v1 chunk payload")
        if tag == b"DATA":
            if found or size != data_size:
                raise ValueError("duplicate or mismatched CWA v1 DATA")
            found = True
        elif tag == b"META":
            if seen_meta:
                raise ValueError("duplicate CWA v1 META")
            seen_meta = True
        pos += size
    if not found:
        raise ValueError("missing CWA v1 DATA")
