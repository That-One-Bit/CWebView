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

Validate a container without extracting it:

```sh
python tools/cwa_pack.py validate music.cwa
```

Packing is safe to repeat on an existing valid `.cwa`: it validates and copies
that container byte-for-byte rather than nesting a second CWA header. All four
platform build pipelines use the shared web staging step, which validates
staged `.cwa` assets and preserves their original bytes. Invalid CWA files stop
the build with the offending path. Use `--media ID` and `--codec ID` to
override automatic extension mapping for raw source files.

## Initial runtime playback support

The first browser playback backend accepts **CWA-wrapped PCM WAV** only. The
`DATA` chunk contains the complete RIFF/WAVE file; the runtime validates CWA,
then decodes PCM/IEEE-float WAV to interleaved signed 16-bit samples. Raw WAV
files are not accepted by `Audio()` because CWA is the required shared audio
asset format.

The initial JavaScript surface is:

```js
const sound = new Audio("audio/theme.cwa");
sound.loop = true;
sound.volume = 0.75; // range 0.0 to 1.0
sound.play();        // returns true when native playback starts
sound.pause();
sound.play();         // resumes when the same source is paused
sound.stop();
```

`window.Audio` is also provided. HTML `<audio>` controls/elements are not wired
up yet; use the JavaScript `Audio` constructor for now. This is an early
embedded-browser API, not a complete WHATWG HTMLMediaElement implementation: `play()` is synchronous and
returns a boolean rather than a Promise; currentTime, duration, events,
multiple simultaneous tracks, source selection, and compressed codecs are
not implemented yet. The initial implementation has one active playback
channel shared by all `Audio` objects. Local and remote CWA resources are capped at 32 MiB by
the playback loader. Vita uses the native SceAudio output port and a worker
thread; Windows uses WinMM wave output. Wii U currently has a basic SDL queued
audio path; Wii output is intentionally stubbed until its native audio backend
is implemented. The initial Vita/Windows implementation is the hardware test
priority.

A ready-to-copy hardware test page and generated tone are in
`test_pages/audio/audio_smoke.html` and `test_pages/audio/audio_smoke.cwa`.
Copy both into the same folder under the app's `web/` directory, open the
HTML page, and press Play. The page also checks pause/resume and stop.
