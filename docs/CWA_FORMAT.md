# CWA — CWebView Audio

CWA is a **native CWebView audio format**, not a wrapper around WAV, MP3,
Ogg, FLAC, or another source format. Its runtime representation is designed
for a small shared C decoder. Import-time conversion belongs to the CWV tools;
console builds do not need the source format's decoder or encoder libraries.

CWA follows the same two-representation idea used by CWI:

- `SAMP` is the native playback representation. The runtime reads it directly
  and does not invoke a large general-purpose codec.
- `ORIG` retains the exact imported file bytes, optionally DEFLATE-compressed.
  The unpacker restores those bytes exactly, including source-format metadata,
  tags, ancillary chunks, and data that the runtime does not need.

For PCM WAV input, the native representation preserves every decoded sample
exactly, including its bit depth. Compressed formats are decoded by the build
tool to a configurable integer depth; the automatic default is S16 for lossy
formats because that matches current platform output, and S32 for FLAC. The
original imported file is always preserved exactly in `ORIG`, so a different
native depth can be generated later from the same source. The platform audio
backend currently outputs S16 PCM; that output conversion does not change the
samples stored in CWA or the bytes restored by unpacking.

## CWA v2 binary layout

All integer fields are little-endian. Serialize fields explicitly; do not write
native C structs directly.

### Fixed header (24 bytes)

| Offset | Size | Field | Meaning |
|---:|---:|---|---|
| 0 | 4 | Magic | ASCII `CWAF` |
| 4 | 2 | Version | `2` |
| 6 | 2 | Flags | `0` in v2 |
| 8 | 2 | Source media | Imported source type identifier |
| 10 | 2 | Native codec | `32` = CWA Rice PCM |
| 12 | 4 | Header size | `24` for v2 |
| 16 | 8 | SAMP size | Exact byte size of the `SAMP` chunk |

### Source media identifiers

The header's source-media field records the imported file family. It does not
determine the runtime decoder; v2 playback always reads the native `SAMP`
representation.

| ID | Source media |
|---:|---|
| 0 | Unknown |
| 1 | WAV |
| 2 | MP3 |
| 3 | MP4 audio / M4A |
| 4 | AAC |
| 5 | Ogg family (Vorbis/Opus containers) |
| 6 | FLAC |
| 7 | MIDI (reserved; not currently packable) |

The v2 codec field is `32` (`CWA Rice PCM`). The older v1 codec IDs remain
reserved for source codecs such as PCM, MP3, AAC, Vorbis, Opus, FLAC, and MIDI.

### Chunks

Every chunk is a four-byte FourCC, a 32-bit little-endian payload length, and
that many payload bytes. Chunks may appear in any order. Unknown chunks are
skipped. The following chunks are currently defined:

| Chunk | Required | Purpose |
|---|---|---|
| `SAMP` | Yes | Native block-compressed PCM used for playback; its size must match the header |
| `AUDI` | Yes | Audio properties required to interpret `SAMP` |
| `ORIG` | Yes | Exact original source file, stored raw or DEFLATE-compressed |
| `MIME` | No | Original source MIME type (1-128 printable ASCII, no NUL) |
| `META` | No | UTF-8 source filename and informational metadata |

`AUDI` is exactly 20 bytes:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | Sample rate (8,000–384,000 Hz) |
| 4 | 2 | Channel count (1–8) |
| 6 | 2 | Sample depth (8, 16, 24, or 32) |
| 8 | 8 | Frame count |
| 16 | 2 | Sample format: `1` signed integer PCM, `2` IEEE float32 |
| 18 | 2 | Reserved; zero |

For integer PCM, 8-bit samples are represented internally as signed two's-
complement values. This differs from the unsigned 8-bit convention used by
RIFF/WAVE, and the packer performs that conversion losslessly. 16-, 24-, and
32-bit samples are signed little-endian. Float32 samples retain their exact
IEEE-754 bit patterns; float blocks are currently stored raw rather than
quantized or lossily compressed.

### SAMP block encoding

`SAMP` is a sequence of independent blocks. Each block begins with:

| Size | Field |
|---:|---|
| 4 | Frame count in this block (nonzero) |
| 1 | Mode: `0` raw, `1` Rice-coded integer PCM |
| 3 | Reserved; zero |

Blocks contain at most 4096 frames.

- **Raw mode (`0`):** interleaved sample bytes, `frames × channels × bytes_per_sample`.
- **Rice mode (`1`):** one channel stream at a time. Each channel starts with
  `u8 k`, `u8 predictor_order` (0–4), `u16 reserved` (zero),
  `u32 encoded_byte_count`, and `predictor_order` seed samples in the declared
  signed sample width. The remaining samples are represented as residuals
  from a fixed predictor of order 0, 1, 2, 3, or 4. The encoder chooses the
  smallest representation for each channel block. Each signed residual is
  zigzag-mapped to an unsigned integer, then encoded with Rice parameter `k`:
  unary quotient
  (zero bits followed by one), then `k` remainder bits, most-significant bit
  first. The byte count bounds each channel bitstream; only zero padding in the
  final byte is permitted.

The packer selects raw mode whenever Rice coding would not save space. Float32
uses raw blocks to preserve all bit patterns. This deliberately favors a small,
straightforward runtime decoder over a complicated codec implementation. The
predictor is a compact FLAC-like fixed predictor; it is not the FLAC bitstream
or a dependency on a FLAC decoder.

### ORIG chunk

`ORIG` starts with a one-byte method and an eight-byte original byte count:

- Method `0`: remaining bytes are the original file verbatim.
- Method `1`: remaining bytes are a zlib/DEFLATE stream that expands to the
  declared original byte count.

Unpacking validates the declared size and compression stream before writing
anything. This guarantees byte-exact reconstruction; `ORIG` is not a second
runtime playback stream.

### MIME chunk

`MIME` records the ORIGINAL source file's media type as text, so a `.cwa` still
says what it was packed from (`audio/wav`, `audio/mpeg`, `audio/flac`,
`audio/ogg`, `audio/mp4`, `audio/aac`, `audio/midi`). The payload is 1-128
printable ASCII bytes with no NUL terminator and no padding.

The packer sniffs the format (RIFF/WAVE, `fLaC`, `OggS`, ID3/MPEG sync,
ISO-BMFF `ftyp`) and falls back to the file extension. The runtime exposes it
through `CwvCwaInfo.mime` / `cwv_cwa_mime_text()`; it is metadata only and does
not select a decoder. Containers written before 87 have no `MIME` chunk, and
readers must treat that as "unrecorded" rather than an error.

### Channel policy and quality profiles

The runtime decodes mono/stereo only, so the packer never emits more than two
channels: sources with 3-8 channels are downmixed at pack time with ITU-R
BS.775 (L/R + 0.707 x centre + 0.707 x surround, LFE dropped) and the container
records stereo. `ORIG` keeps the untouched multichannel source, so a later
remaster does not need the original asset.

`cwa_pack.py pack --profile <name>` selects the native quality tier. Depth never
increases; a profile can only reduce what the source provides.

| Profile | Native depth | Max sample rate | Rationale |
|---|---|---|---|
| `native` | source | source | preserve exactly (default) |
| `windows` | up to 24-bit | 96 kHz | CPU and memory are not scarce |
| `wiiu` | 16-bit | 48 kHz | hardware mixer is S16, memory is ample |
| `vita` | 16-bit | 48 kHz | hardware output is S16, card space is tight |
| `wii` | 16-bit | 32 kHz | 88 MB RAM, slow CPU, small card |

Downsampling uses a Lanczos-3 kernel with an anti-alias cutoff at the target
rate; depth reduction rounds to nearest with symmetric clamping. Both are
build-time operations, so playback stays a fixed-cost decode on every console.


## Legacy CWA v1

CWA v1 remains readable for compatibility. It stores a source media/codec ID
and a byte-exact `DATA` chunk, with optional `META`. The old format is retained
as a legacy import format; newly packed files use v2. Existing v1 CWA files are
not silently rewritten by the build staging process.

## Tooling

Pack an ordinary WAV file into native CWA:

```sh
python tools/cwa_pack.py pack music.wav music.cwa
```

Unpack to the exact original source bytes:

```sh
python tools/cwa_pack.py unpack music.cwa restored.wav
```

Validate the container and exact-source chunk without decoding all samples:

```sh
python tools/cwa_pack.py validate music.cwa
```

Run the slower full sample-stream check as well:

```sh
python tools/cwa_pack.py validate music.cwa --deep
```

Inspect a container without decoding samples:

```sh
python tools/cwa_pack.py info music.cwa
```

Pack for a specific console tier (see the profile table above):

```sh
python tools/cwa_pack.py pack music.wav music_vita.cwa --profile vita
```

WAV integer PCM (8/16/24/32-bit), IEEE float32, and standard
WAVEFORMATEXTENSIBLE PCM/float subformats are decoded by the built-in Python
packer. Other supported source extensions (MP3, M4A/MP4 audio, AAC, Ogg/Vorbis,
Opus, and FLAC) can be imported when FFmpeg is installed. FFmpeg is used only
by the build-time tool to decode compressed sources: lossy formats default to
S16 because that is the output precision of all current platform backends;
FLAC defaults to S32 to avoid reducing its PCM precision. Override this with
`--decode-bits 16|24|32` when a different native sample depth is needed. The
exact original compressed file is always retained in `ORIG`. MIDI is not yet a
supported runtime audio source because it requires a synthesizer and instrument
bank, not just a waveform decoder.

The Python tool verifies the exact source bytes before writing a new CWA.
Pass `--verify-samples` to decode the newly encoded sample stream and compare
it with the source samples as an additional, slower check. Repacking an
existing valid CWA copies it byte-for-byte and
never nests a CWA inside another CWA. The shared web staging step validates
pre-packed CWA assets and preserves their bytes.

## Runtime support

The shared C runtime now reads both legacy v1 WAV payloads and native v2
`SAMP` blocks. V2 playback does not need WAV, MP3, Vorbis, Opus, FLAC, or AAC
runtime decoder libraries. The CWA parser validates chunk boundaries and
audio metadata; the native decoder expands the Rice/raw sample representation
to the S16 buffers currently consumed by platform output backends. The file
format can retain up to eight channels, but current platform playback accepts
mono/stereo only; surround downmixing and channel-layout metadata are future
work.

Current platform output status remains:

- PS Vita: native SceAudio output port and worker thread.
- Windows: WinMM wave output.
- Wii U: SDL queued audio.
- Wii: output backend still stubbed.

The JavaScript `Audio` constructor uses CWA resources. It remains an early
embedded-browser API rather than a complete WHATWG `HTMLMediaElement`: one
shared playback channel, synchronous `play()` result, and no duration,
currentTime, events, or simultaneous tracks yet.
