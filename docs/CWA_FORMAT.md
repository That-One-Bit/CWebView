# CWA — CWebView Audio

CWA is the common audio asset container used by all CWebView targets. The
container standardizes identification and packaging; it does **not** convert
the encoded audio or guarantee that every platform can decode every codec.
The original media type and codec are retained in the header, and the original
encoded payload is stored byte-for-byte in `DATA`.

## Version 1 binary layout

All integer fields are unsigned little-endian values. Do not write a native C
struct directly; serialize each field explicitly.

| Offset | Size | Field | Version 1 value / meaning |
|---:|---:|---|---|
| 0 | 4 | Magic | ASCII `CWAF` |
| 4 | 2 | Version | `1` |
| 6 | 2 | Flags | `0` (all bits reserved in v1) |
| 8 | 2 | Original media type | `CWA_MEDIA_*` identifier |
| 10 | 2 | Codec | `CWA_CODEC_*` identifier |
| 12 | 4 | Header size | `24` for v1; may be larger for future header extensions |
| 16 | 8 | DATA size | Exact encoded payload length |

The header is followed by chunks, each encoded as a four-byte FourCC, a
32-bit little-endian payload length, and that many bytes. `DATA` is mandatory
and must occur exactly once; its size must equal the 64-bit `data_size` header
field. `META` is optional UTF-8 metadata. Unknown chunks are skipped by the
runtime so future metadata additions remain forward-compatible. The v1 DATA chunk is limited to 4 GiB minus one byte; a future chunked version can add incremental multi-chunk streaming. A truncated
chunk, duplicate `DATA`, mismatched data size, or unsupported version is
rejected.

### Media type IDs

| ID | Name |
|---:|---|
| 0 | Unknown |
| 1 | WAV |
| 2 | MP3 |
| 3 | MP4 audio (M4A container) |
| 4 | AAC |
| 5 | Ogg |
| 6 | FLAC |
| 7 | MIDI |

### Codec IDs

| ID | Codec |
|---:|---|
| 0 | Unknown |
| 1 | PCM unsigned 8-bit |
| 2 | PCM signed 16-bit little-endian |
| 3 | PCM signed 24-bit little-endian |
| 4 | PCM signed 32-bit little-endian |
| 5 | IEEE float 32-bit little-endian |
| 16 | MP3 |
| 17 | AAC |
| 18 | Vorbis |
| 19 | Opus |
| 20 | FLAC |
| 21 | MIDI |

The numeric IDs are container identifiers, not platform capability claims.
The payload remains the original encoded media stream/file. For WAV, the WAV
file (including its RIFF chunks) is retained; the codec field identifies the
codec contained by that WAV file. The v1 packer defaults WAV to PCM S16LE as a common default, so override
`--codec` when the WAV contains another codec.

## Tooling

Wrap a source file without transcoding:

```sh
python tools/cwa_pack.py pack music.wav music.cwa
```

Restore the exact original bytes:

```sh
python tools/cwa_pack.py unpack music.cwa restored.wav
```

Use `--media ID` and `--codec ID` to override automatic extension mapping.
