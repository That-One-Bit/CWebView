# CWebView — Agent Handoff

**Last updated:** 2026-11-26
**Repository baseline:** `5ef8abe` — `103: document.createElement with detached nodes, synchronous XMLHttpRequest, paint skips detached nodes`
**Latest build:** 103 (33 desktop gates green)
**Project:** CWebView (CWV)
**Primary targets:** PS Vita, Wii U, Wii, Windows

This document is the starting point for an agent continuing CWebView. It describes the product, architecture, verified implementation, experimental/unfinished work, constraints, and the recommended next tasks. It is intended to replace the older chronological handoff notes; use `CHANGELOG.md` for history and the focused documents listed below for implementation details.

---

## 1. Project overview

CWebView is a cross-platform native application that loads and renders local or remote web content as a homebrew/native application on consoles and desktop systems. Its purpose is to provide a practical HTML/CSS/JavaScript environment without depending on a full browser engine such as Chromium or WebKit.

The engine is implemented in **C**. It uses:

- A homegrown HTML parser, DOM-like node model, layout engine, and native renderer.
- A homegrown CSS parser, selector matcher, property registry, and styling/layout pipeline.
- Duktape 2.7.0 as the embedded JavaScript engine, with CwvESM preprocessing for supported modern JavaScript syntax.
- Native platform seams for graphics, input, files, networking, audio, and system integration.
- CWMenu, a native menu/UI system driven by `.cwm` templates/scripts.

CWebView is **not Chromium**, does not embed a full browser engine, and should not claim complete standards or Chromium parity. The goal is a useful, reasonably compatible subset with explicit limits, predictable performance, and portable behavior across the target platforms.

The native application is webapp-agnostic: a package supplies a web root containing its page (normally `index.html`). The renderer and platform shell should not depend on one specific website or game. `experimental/liff-port/` is a compatibility/test workload, not part of the engine's architecture or a required runtime dependency.

### Product direction and priority

The current agreed feature sequence is:

1. Finish and integrate the audio pipeline / CWA.
2. Improve language and internationalization support.
3. Investigate and implement WebGL where practical, with platform-specific backends where necessary.
4. Implement video playback.

Continue fixing correctness and build issues as they are found. Do not jump ahead to large new features while basic platform behavior or existing regressions remain unresolved.

---

## 2. Standing implementation rules

These are project constraints, not optional suggestions:

- **C is the engine language.** Keep the renderer, runtime, platform integration, and codec/runtime code in readable C. Do not introduce Python or another language into the engine. Python is allowed for developer/build tools, asset conversion, and optional build-time extensions.
- Keep reusable and console-neutral logic in `sources/shared/sources/`. Keep OS/console APIs, rendering submission, input acquisition, and platform-specific behavior in the relevant `sources/<platform>/` directory.
- Prefer small, explicit platform seams over `#ifdef` sprawl in shared code.
- Preserve the native renderer architecture. Do not replace it with a browser engine or add a large browser runtime as a shortcut.
- Prefer the real SDK/API headers and libraries over guessed declarations or invented APIs. When adding a Wii U API call, mirror the real API surface in desktop stubs so syntax gates catch mistakes.
- Keep code beginner-readable: descriptive names, straightforward control flow, comments for non-obvious format/algorithm details, and bounded allocations.
- Maintain C99/C11 portability where applicable. Avoid undefined behavior, unbounded parser work, and unchecked size arithmetic.
- Keep line endings consistent with the file being edited; new text files should use LF. Existing CRLF files must remain supported.
- Preserve Git history. Make one focused commit for each completed task. Update `CHANGELOG.md` after implementation and verification.
- Do not update golden references just to hide unexpected behavior changes. If a behavior change is intentional, explain it and update the reference with a focused regression test.
- Do not claim hardware validation based only on desktop stubs or syntax gates.

### Archive exclusions

The supplied archive intentionally omits the top-level `assets/` directory and the generated/binary `desktop_test/cwi_unit` artifact. The extracted Git checkout therefore shows deletions for those tracked paths. **Do not restore them, stage them, or accidentally commit their deletion.** Also, the project webapp/static asset folders may be intentionally omitted from handoff archives. `sources/shared/assets/` is a separate source directory and is present. Keep archive exclusions intact unless the user explicitly asks otherwise.

---

## 3. Repository map

```text
CWebView/
├── sources/
│   ├── shared/sources/          # Console-neutral engine implementation
│   │   ├── core/                # Host, backend, CWA/CWI, WAV, audio, platform seam
│   │   ├── web/html/            # HTML parsing, nodes, layout, tags
│   │   ├── web/css/             # CSS parser, selectors, properties
│   │   ├── web/js/runtime/      # Duktape and CWV JS bindings
│   │   ├── web/js/modern/       # CwvESM modern-JS preprocessing/library
│   │   ├── web/typescript/      # TypeScript stripping/preprocessing
│   │   └── menu/                # CWMenu parser and native menu UI
│   ├── vita/                    # VitaSDK, vita2d, Sce* APIs, main loop
│   ├── wiiu/                    # wut/SDL2 platform code and main loop
│   ├── wii/                     # libogc/GRRLIB platform code and main loop
│   ├── win/                     # Win32/GDI/WIC/WinHTTP platform code
│   └── build-*.sh               # Per-platform build/package scripts
├── tools/                       # Build-time conversion and developer tools
├── desktop_test/                # Desktop fixtures, stubs, and regression gates
├── test_pages/                  # Small engine regression/smoke pages
├── experimental/                # Non-production experiments and port tests
├── docs/                        # Format specs, audits, guides, and status docs
├── editors/vscode-cwm/           # VS Code syntax support for CWMenu
├── README.md                    # User-facing overview and build instructions
├── BUILD_NOTES.md               # Build environment and packaging notes
├── CHANGELOG.md                 # Reverse-chronological implementation history
└── HANDOFF.md                   # This agent handoff
```

The canonical source map is `docs/SOURCE_MAP.md`; the shared-source layout is also described in `sources/shared/sources/README.md`.

### Important architecture boundaries

- `sources/shared/sources/core/cwv_platform.h` is the shared platform contract. Platform-specific implementations live in each platform's `cwv_platform.c` and related files.
- HTML/CSS/JS parsing and language behavior belong in the shared tree, not in platform files.
- CwvESM is the one integrated ES2015+ transformation path. Do not create another modern-JS transformer per platform.
- The Vita `CwvScroll.suprx` remains a separate Vita-specific module for scroll/input policy. CwvESM is no longer a separate Vita runtime module.
- Wii U includes C++ bridge units for native system interfaces (currently keyboard and network fetch). The engine itself remains C; do not casually expand C++ use beyond platform bridges.

---

## 4. Current platform status

| Platform | Graphics / shell | Audio | Important qualification |
|---|---|---|---|
| PS Vita | Native Vita/vita2d path; primary target | SceAudio output port + worker thread implemented | Hardware playback and full native SDK validation still required |
| Wii U | wut + SDL2 path; secondary target | SDL queued audio implemented | Loop handling and live volume need work; physical validation required |
| Wii | libogc + GRRLIB path | **Stub only** | Native audio backend is a high-priority gap |
| Windows | Win32/GDI/WIC path | WinMM waveOut implemented | Windows cross-build was not run in the latest handoff because MinGW was unavailable; test x64 and ARM64 |

Desktop gates use stubs. A passing gate demonstrates source/API compatibility against those stubs, not a successful target SDK build or a real hardware test. Do not use Cemu as the main Wii U validation target; prioritize actual Wii U hardware and the user's devkitPro setup.

### Platform targets beyond the current four

Android, Switch homebrew, Unix-like systems, and Linux are documented as possible future ports in `docs/PORT_ROADMAP.md`. They are not current implementation priorities unless the user changes direction. Do not let speculative ports delay the active audio/language/WebGL/video roadmap.

---

## 4b. Work completed since the last handoff (builds 98–103)

The 2026-11-10 handoff predates a run of web-platform work driven by one goal:
**run a real GameMaker HTML5 game (Lost in Firefly Forest, "mLIFF") without
patching the game.** Treat this section as the current state of that thread.

### 4b.1 What shipped, in order

| Build | Content |
|---|---|
| 98 | `requestAnimationFrame` / `cancelAnimationFrame`, `performance.now()`, `devicePixelRatio` — the game-loop primitives a canvas game needs first. |
| 99 | `addEventListener` accepts **any** event type (listener records store the type; `VW_MAX_LISTENERS` 128). `window`/`document` scope plus `dispatchEvent`, and `Event`/`KeyboardEvent`/`CustomEvent` constructors as globals. Universal console key table (`cwv_js_dispatch_console_key`) wired on Wii (WPAD + Classic) and Wii U (SDL GamePad). Pointer events raised from the shared backend on every port. `localStorage` with file persistence. |
| 100 | The pad→keyboard shim became **opt-in** (`enable-key-shim` in `cwv-args`), because a generic shim only suits games with ordinary keyboard controls. `cwv_platform_storage_dir()` added; Vita points it at `ux0:data/CWebView/<TITLEID>` beside `settings.cfg` (`app0:` is read-only). `mods/console-input-bridge.js` + `mods/README.md`. |
| 101 | `window.on<type>` property handlers now fire alongside `addEventListener` callbacks (GameMaker's HTML5 runtime uses `window.onkeydown`). Raw console event channel `cwvbutton` (`button` + `down`), always raised; keyboard translation stays behind the cwv-arg. `window.CwvInput.pointerX/pointerY`. The LIFF `ConsoleInput` mod. `tools/bundle_liff_mods.py`. |
| 102 | Scripts over 256 KB can load: `load_resource` used `load_file`, whose `VW_MAX_HTML` cap is the HTML parser's contract, so a 3.4 MB bundle always failed. `.js/.mjs/.ts/.css/.json` now use `load_text_file` (16 MB). Extension detection walk-back fixed (it stopped one character late, so `Lost.js` compared as `js` vs `.js`). `cwkbutton` renamed `cwvbutton`. `desktop_test/liff_boot_test.c` added. |
| 103 | `document.createElement(tag)` returns a real node flagged `detached` — in the node array (where a canvas backing store lives) but skipped by layout and paint, i.e. an offscreen surface. `canvas` gets Chrome's 300×150 defaults and a working `getContext("2d")`. Synchronous `XMLHttpRequest` subset (`open`/`send`/`abort`/`readyState`/`status`/`responseText`/`response`/`onload`/`onerror`/`onreadystatechange`; text only). |

### 4b.2 The LIFF fixture and its mod

`experimental/liff-port/` holds the real GameMaker HTML5 build plus the ModKit
(`web/modkit.js`, `web/mods_bundled.js`). Mod packages are base64 zips of
`package.jsonc` + `init.js` inside `window.__MODKIT_BUNDLED`.

The game reads keys through `window.onkeydown`/`window.onkeyup` (codes 37–40
arrows, 65/68/87/83 WASD) and interacts with `mouse_check_button(1)`.

`experimental/liff-port/mods/console-input/` maps DPAD→arrows, A→click at the
console cursor, B→Escape, X→Space, START→Enter. It listens for `cwvbutton` and
dispatches `KeyboardEvent`s, so the game's files stay untouched. The mod is
written to drop into David's ModKit source tree as
`LIFF-modkit/mods/ConsoleInput/{package.jsonc,init.js}`, after which
`python3 build.py --all-mods` bundles it. `tools/bundle_liff_mods.py` regenerates
`web/mods_bundled.js` from `experimental/liff-port/mods/` while preserving
pre-bundled entries (FireflyPet) and the sprite-layout blobs that follow the
array — anchor on the array's closing **line**, not `];`.

### 4b.3 How to test the fixture headlessly

`desktop_test/build_liff_boot_test.sh` compiles `liff_boot_test.c`, which loads
`experimental/liff-port/web/index.html` with the real backend, draws frames,
installs a `window.onkeydown` probe, dispatches console LEFT and checks for
keyCode 37 in the JS console. It is a **diagnostic runner**, deliberately not in
`run_all_gates` while the game cannot boot. It prints the JS console either way,
which is how each new blocker was found.

Run it after every engine change that touches JS, resources, or input: it is the
fastest signal on whether the game moved forward.

---

## 5. Implemented capabilities and maturity

This is a practical summary, not a claim of full browser compatibility. The detailed method/feature inventory is `docs/SUPPORTED_METHODS.md`.

### Core web engine

- Native HTML parsing and layout with a growing set of common HTML elements and attributes.
- CSS parsing, property registry, selector matching, and native painting.
- JavaScript through Duktape with CWV bindings for window/document/elements and selected browser APIs.
- CwvESM transforms a supported modern-JavaScript subset to the ES5.1 execution path. Supported features and gaps must be checked in the method inventory and tests; do not assume all of ES2015–ES2024 works.
- TypeScript preprocessing/stripping exists; this is not a TypeScript type checker or full compiler.
- Resource loading for local files and supported network paths, MIME identification, image decoders, and bounded caches.
- Native navigation/history, input, focus, scrolling/zooming, CWMenu, and DevTools diagnostics.

### CSS / DOM / compatibility

The engine has a meaningful subset of CSS selectors and properties, including recent work on compound selectors, combinators, attribute selectors, structural pseudo-classes, and bounded `:has()`/`:is()`/`:where()` handling. Some selectors are evaluated after parsing so sibling relationships exist. Continue using regression fixtures for edge cases and avoid describing the selector engine as fully standards-compliant.

Unknown or unsupported CSS declarations are generally ignored or diagnosed rather than falsely treated as implemented. See `docs/CSS_AUDIT.md`, `docs/RENDERING_AUDIT.md`, and `docs/SUPPORTED_METHODS.md` before extending compatibility claims.

### Canvas 2D

Canvas 2D is **experimental and opt-in**, enabled with `beta-enable-canvas` through the `cwv-args` feature configuration. The implementation is a native software RGBA backing store with platform texture upload/presentation seams. It is not a GPU-backed browser Canvas implementation.

Implemented areas include:

- Context identity/state, fill/stroke styles, alpha compositing, rectangle drawing/clearing, paths, lines, arcs, quadratic and Bézier curves, ellipse, clipping, line caps/joins, and transforms.
- Linear/radial gradients, bitmap text (`fillText`, `strokeText`, `measureText`), `drawImage` from image/canvas sources, and patterns.
- `ImageData` creation/read/write operations and dirty-rectangle writes.
- Cross-platform texture update paths for Vita, Wii GX, Wii U SDL, and Windows.
- Pixel-level desktop tests and a hardware smoke page.

Known limitations include incomplete browser parity, limited bitmap font/Unicode behavior, nearest-neighbor image sampling, partial pattern/compositing/transform behavior, bounded image readback, and a CPU/software rasterizer. Pattern transforms and many advanced Canvas features are not implemented. The API remains opt-in; do not silently enable it by default or remove the feature gate without user direction and performance validation.

See `docs/CANVAS_VITA_TEST.md`, `docs/EXTENDING_THE_RENDERER.md`, and the Canvas fixtures under `desktop_test/` and `test_pages/`.

### CWI image container

CWI is the existing native image-container model and a useful design precedent for CWA: it stores a runtime-friendly representation and can preserve the original source representation for restoration. Study `cwv_cwi.*` and its tests before changing CW* container formats. Do not assume CWA should reuse image-specific encoding or data structures directly.

---

## 6. Audio and CWA status

Audio is the active workstream. The latest baseline implements **CWA v2 as a native CW audio format**, rather than merely placing WAV/MP3/Ogg files inside a generic wrapper.

### CWA design intent

- Build tools import and convert source formats into a compact native representation.
- Runtime reads the native sample representation directly and does not need general-purpose source codec libraries.
- Original source bytes are preserved in a separate chunk so unpacking can reproduce the imported file byte-for-byte, including metadata and ancillary data.
- The build pipeline may use substantial third-party tools/libraries; the console runtime should remain small.
- Do not compromise source quality, sample precision, channels, or metadata without making the conversion choice explicit.

CWA v2 uses a `CWAF` header and `SAMP`, `AUDI`, `ORIG`, and optional `META` chunks. The native sample stream uses independent blocks, per-channel fixed predictors (orders 0–4), zigzag residuals, Rice coding, and raw-block fallback. Float32 sample bit patterns are preserved exactly in raw blocks. The `ORIG` chunk stores the exact source file, either raw or DEFLATE-compressed. CWA v1 remains readable/unpackable for compatibility.

Read `docs/CWA_FORMAT.md` before editing the format. **Do not change v2 layout or semantics casually.** Any change requires format documentation, old-file compatibility tests, and byte/sample round-trip tests.

### Build-time tooling

- `tools/cwa_pack.py`: pack, unpack, validate, optional deep sample verification.
- `tools/cwa_codec.py`: pure-Python reference implementation.
- `tools/cwa_codec_native.c` and `tools/setup_cwa.py`: optional CPython C extension for faster packing. Build with `python tools/setup_cwa.py build_ext --inplace`.
- WAV PCM 8/16/24/32-bit, float32, and standard WAVEFORMATEXTENSIBLE PCM/float are decoded internally by the packer.
- FFmpeg is optional and used at build time to import MP3, M4A/MP4 audio, AAC, Ogg/Vorbis, Opus, and FLAC. It is **not** linked into console builds.
- Lossy imports default to S16 native samples because current output backends consume S16. FLAC defaults to S32. `--decode-bits 16|24|32` overrides this. Original compressed source bytes remain exact in `ORIG`.
- MIDI is not implemented. It needs a synthesis/instrument-bank strategy, not simply a waveform decoder.
- Repacking a valid CWA copies it byte-for-byte; it must never wrap CWA inside CWA. Shared staging validates and preserves prepacked CWA.

Important size observation: a representative 82.39-second, 593 KiB Ogg/Vorbis track produced about 4.1 MiB CWA at S16 native playback precision. This is expected when expanding lossy-compressed audio to a lossless decoded-sample representation. Do not claim that CWA is always smaller than MP3/Ogg/Opus. The current priority is a small, portable runtime decoder and exact source restoration; later work can evaluate a native lossy codec/profile if the project wants smaller runtime assets without introducing large runtime dependencies.

### Runtime audio

- Shared runtime reads CWA v2 native `SAMP` blocks and legacy v1 WAV payloads.
- Shared CWA decoder expands native samples to the S16 PCM consumed by platform output.
- Container supports 1–8 channels, but current playback is mono/stereo only. Channel-layout metadata and surround downmixing remain unfinished.
- `Audio()` is an early custom JavaScript API that consumes CWA resources. It is not a complete `HTMLMediaElement` implementation.
- Playback currently loads and decodes the entire resource into memory and uses one shared playback channel.
- No streaming, multiple independent audio objects/channels, mixing, resampling, duration/currentTime, media events, or HTML `<audio>` element integration yet.
- Current resource loading has a size cap; review `cwv_audio.c` before changing it or loading long assets.

### Platform audio gaps

- **Vita:** SceAudio output port and worker thread implemented; currently copies/holds the full PCM track. Hardware verification pending.
- **Windows:** WinMM waveOut implementation; hardware verification and Windows x64/ARM64 cross-build pending. A previous playback report was caused by passing an already-packed CWA asset through an incorrect packing path, not an audio-device startup race. Preserve the prepacked-CWA byte-copy behavior.
- **Wii U:** SDL queued output; currently queues a full track, ignores loop behavior, and `set_volume` does not affect already queued playback. Hardware verification pending.
- **Wii:** output backend is a stub and must be implemented against real libogc audio APIs after checking actual SDK headers/examples.

### Recommended audio next steps

1. Audit the complete resource staging path on all four builders. Verify raw source files are converted once, prepacked CWA is preserved, and no path double-packs an asset.
2. Add a Wii native output backend using verified libogc APIs; add desktop stubs and a focused test gate for the actual API surface.
3. Improve the shared playback architecture for bounded streaming/chunked decode. Avoid a design that expands a long compressed track into hundreds of MiB of RAM.
4. Fix Wii U loop and live-volume semantics; test stop/pause/resume and cleanup paths on all platforms.
5. Integrate HTML `<audio>` / media-element behavior and expand the JavaScript `Audio` API in deliberate, tested increments. Avoid claiming browser parity prematurely.
6. Add multi-channel/channel-layout policy and resampling only after a stable output-buffer/streaming contract exists.
7. Re-evaluate native CWA compression ratios with real game assets. Preserve exact `ORIG`; report both native playback size and source restoration behavior. If a lossy native profile is considered, make it explicit and optional rather than silently reducing quality.
8. Consider MIDI only after choosing a small synthesizer and a licensing-compatible instrument-bank distribution strategy.

---

## 7. Experimental and unfinished feature areas

### Language / internationalization

This is the next planned workstream after the audio integration is stable. First audit the existing text pipeline rather than immediately adding a large dependency. Identify:

- UTF-8 decoding and storage assumptions.
- Font glyph coverage, fallback, shaping, bidirectional text, combining marks, and line breaking.
- Locale/language discovery exposed by each platform.
- `navigator.language` / `navigator.languages` behavior and a consistent shared API.
- Date, number, and string formatting support, if in scope.
- Localization of native CWMenu strings and diagnostics separately from webpage text.

The current Canvas bitmap text is ASCII-oriented and must not be mistaken for complete Unicode text support. System fonts and SDL_ttf/Vita font paths have different capabilities. A useful first milestone is reliable UTF-8 parsing and a tested language/locale API, followed by glyph fallback and broader script rendering. Do not promise complex shaping or RTL until it is implemented and validated.

### WebGL

WebGL is not implemented. It is a substantial separate project, not a small extension to Canvas 2D. The user has identified Trilithium/TriGL as a possible Vita route, but this is exploratory, not an adopted dependency or proven backend.

Before implementation:

- Define the intended WebGL version/subset and the minimum useful API surface.
- Decide whether the shared API maps to native GL/GXM/GX/SDL/Win32 backends or whether some targets need an explicit unsupported result.
- Audit each target's available GPU API, shader language, context creation, texture formats, framebuffer behavior, synchronization, and memory constraints.
- Keep context/resource lifetime and JS bindings shared; keep GPU commands/platform context creation behind per-platform seams.
- Add conformance tests for shader compile/link, buffers, textures, uniforms, draw calls, and context loss/cleanup.
- Do not claim cross-platform WebGL support from a Vita-only prototype.

Potential platform difficulty differs greatly: Vita may be viable through a suitable native graphics layer; Wii uses GX rather than modern OpenGL; Wii U uses GX2; Windows has more conventional graphics options but must match the chosen compatibility target. A shared WebGL API may require several distinct native backends.

### Video

Video is not implemented as a complete media pipeline. It will need source import/asset strategy, demuxing, video codec decode, audio synchronization, frame scheduling, texture upload, seeking, buffering, and memory budgeting. Build-time conversion may simplify runtime codecs, but a video format must still support practical playback and seek behavior. Decide whether CWA's native-data philosophy should have a corresponding CW video format (e.g. a future CWV container) only after writing explicit requirements; do not assume the audio container design transfers directly.

Video should follow WebGL in the current roadmap unless the user reprioritizes. Existing experimental game assets and videos are test material, not proof of runtime support.

### Other experimental / partial areas

- `experimental/liff-port/` is a compatibility workload with a game and Ogg assets. Keep it isolated from production engine code.
- Canvas 2D is opt-in and has a meaningful subset, but remains incomplete and performance-sensitive on Vita/Wii.
- Browser API compatibility is partial. The custom `Audio` constructor is not a complete browser media implementation.
- Windows x64 and ARM64 builds are intended; latest archive's Windows cross-build was skipped due to unavailable MinGW.
- Android, Switch, Unix, and Linux are future port candidates only.
- Some native menu/DevTools UI features are demonstration or diagnostic features, not application APIs. In particular, the Performance panel's “Pitch (UI demo)” slider is only a UI/input test and does not affect audio playback.

---

## 8. Recommended immediate work plan

The next agent should work in this order unless new user instructions supersede it.

### Task 0 — Keep pushing mLIFF to boot (current active thread)

The game loads and executes its scripts now. It stops at
`TypeError: unexpected type` inside `Lost.js`, with **no file or line**. That is
a tooling gap, not a game bug:

1. **Add a duktape stack trace on uncaught script errors.** `js_run_source` and
   the `pcall` sites currently log `duk_safe_to_string`, which is the message
   only. Push `duk_push_error_object`-style `stack` (or
   `duk_get_prop_string(-1, "stack")`) into the console line so every failure
   names file, line and column. Do this first: it converts every later blocker
   from guesswork into a location.
2. Re-run `build_liff_boot_test.sh` and fix the blocker it names. Expect, in
   rough order: `Image`/`onload` semantics, `Audio` element methods, WebGL
   context creation returning null cleanly so the game takes its Canvas 2D
   fallback, and `performance`/timer edge cases.
3. Keep the mod as the input path. Do not re-enable a global keyboard shim for
   this game.

### Task 0b — Page modes (None / Browser / App / Cursor)

David's term "cwv-mode" means the **page mode**, and the engine has no such
concept: a full search of `sources/`, the manifest parsers and the docs finds
nothing, and `features.cursor` is written into generated metadata by `build.sh`
but never read back, so that toggle is dead config.

Design it as a per-page, load-time decision that answers: does the engine draw a
cursor, does it hand the pointer to the page, is browser chrome (address/history
affordances) shown, and does the page get the full viewport. LIFF wants **App**
with the cursor visible, because its interaction *is* a click at the cursor
position.

### Task 0c — Path2D behind `beta-enable-path2d`

Standing user rule: large new JS/canvas surfaces ship behind a cwv-arg beta key.
Follow the `beta-enable-canvas` pattern exactly (token parse in `cwv_args.h`,
accessor in `cwv_backend.c`, gate at the API entry point, diagnostic when off).
Then `OffscreenCanvas`/`ImageBitmap` on the same footing.

### Task A — Verify CWA build integration end-to-end

- Trace all four build scripts and `tools/optimize_web.sh` / related staging helpers.
- Confirm ordinary WAV and FFmpeg-supported compressed inputs are converted exactly once.
- Confirm already-packed v1 and v2 CWA are validated and copied byte-for-byte.
- Confirm missing FFmpeg produces a clear actionable build-time diagnostic only when conversion of a compressed source is required; do not warn when it is not needed.
- Confirm unpack restores original source bytes and `validate --deep` checks decoded samples.
- Add staging regression fixtures for a raw WAV, a compressed source, and prepacked CWA.

### Task B — Wii audio backend

- Inspect the actual installed libogc headers and examples before coding. Do not invent AX/DSP declarations.
- Choose the correct native audio path and buffer lifecycle for Wii hardware.
- Add bounded buffer submission, stop/pause/resume, loop behavior, volume, and shutdown cleanup as supported by the API.
- Mirror the actual used API surface in desktop stubs and add a gate.
- Build with devkitPPC and test on Wii hardware. Desktop gate success is not hardware success.

### Task C — Streaming / multi-channel audio design

- Define a shared pull-based or callback-driven audio stream interface before adding more codec work.
- Decode CWA in independent blocks and submit bounded chunks to platform queues.
- Avoid retaining both a full decoded PCM copy and a second full platform copy.
- Define threading/locking, end-of-stream, loop boundaries, pause/resume, seek policy, error propagation, and shutdown ordering.
- Preserve deterministic behavior on consoles with limited RAM and CPU.

### Task D — Media API integration

- Add HTML `<audio>` parsing/resource behavior and a deliberate subset of `HTMLMediaElement` properties/methods/events.
- Improve `Audio()` to use per-object state rather than one global channel.
- Make `canPlayType()` accurately reflect what the runtime can actually play. Do not report raw WAV/MP3/Ogg as supported merely because the build tool can convert them; runtime playback expects CWA-native data unless raw formats are explicitly wired.
- Add tests for source changes, preload policy, autoplay policy if any, error state, events, looping, and cleanup.

After audio is stable, move to language/i18n, then WebGL feasibility/prototype, then video.

---

## 9. Build and test workflow

Read `BUILD_NOTES.md`, `docs/BUILD_OUTPUT.md`, and the per-platform README before changing build scripts. Build scripts now expect developer-managed SDK/toolchain installations; do not reintroduce automatic package/SDK installation without explicit user direction.

### Useful checks

Run focused checks for the code being changed, then the full available suite. Audio checks include:

```sh
cd desktop_test
bash build_wav_test.sh
bash build_cwa_test.sh
bash build_cwa_v2_test.sh
bash build_audio_test.sh
```

Canvas checks include:

```sh
cd desktop_test
bash build_canvas2d_test.sh
bash build_canvas2d_smoke_test.sh
```

The repository's aggregate entry point is:

```sh
cd desktop_test
bash run_all_gates.sh
```

The full suite may include optional or environment-dependent phases. Record exactly which gates ran, which passed, which failed, which timed out, and which were skipped due to missing SDK/toolchains. Never convert a skipped hardware/SDK test into a “pass.”

For native builds, use the developer's installed VitaSDK, devkitPro/wut, devkitPPC/libogc, and Windows cross-compilers. Read `sources/vita/README*`, `sources/wiiu/README-WIIU.md`, `sources/wii/README-WII.md`, and `sources/win/README-WIN.md` as applicable.

### Git workflow

1. Inspect `git status` first. Recognize the intentional archive omissions described above.
2. Make one coherent task's changes.
3. Run focused regression tests and relevant platform gates.
4. Run `git diff --check` and inspect the final diff.
5. Add a dated summary to the top of `CHANGELOG.md`.
6. Stage only intended paths; do not use `git add -A` while the archive omissions appear as deletions.
7. Commit one completed task with a descriptive message.
8. Return a full repository ZIP with Git history preserved. Use the short commit hash in the archive name. Keep intentionally excluded top-level webapp/static asset folders excluded unless asked otherwise.

---

## 9b. Open issues and known gaps (as of build 103)

- **LIFF stops at `TypeError: unexpected type`** in `Lost.js` with no location.
  Fix the error reporting first (Task 0.1); do not guess at the cause.
- **No page modes exist.** See Task 0b. `features.cursor` is generated but never
  read, so "cursor off" does nothing today.
- **`XMLHttpRequest` is synchronous.** `send()` blocks and fires `onload` before
  returning; `responseType` is text only, so binary XHR (texture pages) is not
  supported yet. This is a real limitation, documented in `cwv_js.c`, not a
  shortcut to hide.
- **`document.createElement` nodes are `detached`.** They occupy node-array
  slots (512 max, shared with page layout) and are skipped by layout and paint.
  There is no `appendChild` into the live tree yet, no removal, and no reclamation
  of slots — a page that creates and discards many elements will exhaust the
  array. Revisit if a target app does that.
- **Canvas text is ASCII-oriented.** Do not read the canvas work as Unicode text
  support (see §7).
- **The keyboard shim is opt-in** (`enable-key-shim`). Pages that relied on the
  build-99 behaviour before 100 must add the flag, or a mod.
- **`cwvbutton` naming.** It was briefly `cwkbutton` in build 101 only; anything
  written against 101 needs the new name. Nothing shipped publicly used it.
- **Vita localStorage** writes to `ux0:data/CWebView/<TITLEID>`; on any platform
  where that write fails the store degrades to session-only rather than throwing.
  Worth a hardware check.
- **Hardware validation is still outstanding** for everything in this section:
  all of it was verified through desktop gates and the headless boot harness.

---

## 10. Important troubleshooting notes

- **Already-packed CWA:** if an asset is already CWA, validate/copy it. Do not pass its bytes to a source-format packer as if they were WAV/MP3/etc. The earlier Windows playback confusion came from this mistake, not a device-startup race.
- **Build script behavior:** do not restore package-manager/SDK bootstrap steps. The developer manages the toolchains. Skip installation prompts for dependencies already installed; do not warn about optional dependencies that are not needed for the selected build.
- **Wii U object collisions:** object output paths must preserve source-relative paths. Basename-only object names can overwrite same-named objects and cause misleading undefined references at link time.
- **Wii U API correctness:** check actual pinned wut headers. Some POSIX socket constants available on desktop are absent from wut; use the established `select()`-based wait pattern where needed.
- **Renderer debugging:** follow the load → CSS → parse → layout → draw path and inspect `CWV.log`. Do not assume a blank page is an input/cursor issue before checking navigation and asset-loading status.
- **Canvas performance:** avoid per-frame texture allocation. Update existing platform textures in place; resizing may recreate storage. Keep raster bounds and temporary image readback bounded.
- **Archive omissions:** tracked deletion entries for root `assets/` and `desktop_test/cwi_unit` are packaging artifacts, not requested source changes.

---

## 11. First files to read

1. `README.md` — product and build overview.
2. `docs/SOURCE_MAP.md` — source ownership map.
3. `docs/SUPPORTED_METHODS.md` — implemented HTML/CSS/JS/TS/WASM feature inventory and limitations.
4. `docs/CWA_FORMAT.md` — authoritative CWA v1/v2 format specification.
5. `docs/PORT_ROADMAP.md` — possible future platform ports.
6. `BUILD_NOTES.md` and the relevant platform README — toolchain and packaging behavior.
7. `CHANGELOG.md` — reverse-chronological implementation history.
8. `experimental/liff-port/STATUS.md` and `experimental/liff-port/mods/README.md`
   — the mLIFF fixture and its input mod.
9. `desktop_test/liff_boot_test.c` — how the fixture is booted headlessly.

**Baseline reminder:** start from the checked-out repository state, not assumptions from an earlier chat. Inspect Git status and the relevant source/tests before editing.

**Priority reminder:** the CWA/audio work in §8 Tasks A–D is still valid backlog, but it is not what the user is driving right now. The active thread is Task 0: get mLIFF booting, with input supplied by a mod rather than by engine shims.
