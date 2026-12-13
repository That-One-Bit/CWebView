## 2026-12-12 - mLIFF renders: five engine bugs between an export and a picture

Task 0 of the handoff, end to end. The GameMaker export (Lost in Firefly
Forest, `experimental/liff-port`) now draws its own frame on the Linux port;
before this it produced an empty canvas, then a white canvas, then a black one.
Each of those was a separate real defect, all fixed at the source:

- **Texture pages upload (130).** GameMaker hands a texture page to WebGL with
  the six-argument DOM form of `texImage2D(target, level, internalformat,
  format, type, source)` - the form that takes an `<img>` or a `<canvas>`. The
  engine only understood the nine-argument pixel-array form, so every page
  landed as a zero-filled texture and every sprite sampled transparency. The
  DOM form now resolves the source element to RGBA (canvas pixels, or a decoded
  image through `cwv_tex_read_rgba_buffer`) and uploads it.
- **Intrinsic CSS sizing (130).** `width: fit-content` / `height: max-content`
  could not be parsed as lengths, so they arrived as 0 and became an explicit
  zero size. GameMaker's generated page CSS sizes its canvas exactly this way,
  and the canvas collapsed to a sliver. The keywords now mean "keep the
  intrinsic size", which for a canvas is its `width`/`height` attributes.
- **Linux texture readback convention (130).** `cwv_tex_read_rgba_buffer()` and
  `cwv_tex_update_rgba_buffer()` returned 0 on success on this port while every
  other port and every caller treats 1 as success, so a successful copy read as
  a failure and both `drawImage(<img>)` and the DOM `texImage2D` path produced
  nothing on Linux.
- **Canvas size is a memory budget, not a layout constant (130).** The JS layer
  clamped every canvas to 1024x768. A page may legitimately own a much larger
  offscreen canvas (GameMaker composites texture pages at 1024x2048), and a
  clamped canvas both truncates the page and reports the wrong `canvas.height`
  back to the script. `cwv_css_set_canvas_limit()` now publishes the per-port
  cap: the desktop ports raise it to 4096x4096 at boot, the consoles keep the
  1024x768 default.
- **Element `width`/`height` are ordinary properties (130).** Reading them on a
  non-canvas element returned `undefined` and writing them was dropped, so
  `img.width` in arithmetic became NaN and GameMaker's `createElement("surf")`
  surfaces read back 0 - which turned every surface UV into NaN and left the
  final blit sampling nothing. Images now report their decoded size, and any
  other element stores and returns what was assigned, as Chrome does.
- **ARRAY_BUFFER and ELEMENT_ARRAY_BUFFER are separate bindings (130).**
  `bindBuffer()` ignored its target, so an element-buffer bind re-pointed the
  vertex stream and `vertexAttribPointer()`/`bufferSubData()` could act on a
  different buffer than the one bound at the time.

Verified: `desktop_test/run_all_gates.sh` 35/35 green; a real Linux frame
capture at the game's native 400x300 shows the title screen (31 distinct
colours, correct sprite UVs), where before it was an empty canvas.

Still open on this page: the export's hardcoded 800x600 canvas shows the
400x300 game unscaled in the corner - the canvas bitmap is not CSS-upscaled to
the layout box, which is the next piece of work.

## 2026-12-12 - The right cure for the Vita link, and a handoff a stranger can use

- **Vita link fixed properly (129).** Build 127 raised the linker page alignment
  to buy room for the SCE module block; that made `vita-elf-create` fail later
  with `Layout error: overlapping sections`, which is worse. `CWV_VITA_SEGMENT_ALIGN`
  is now empty by default and the room is reserved by
  `sources/vita/cwv_sce_pad.c`, one page-aligned page of read-only space that
  ends on a page boundary, so the SCE data always has a full page. 4KB of image.
- **HANDOFF.md rewritten for a cold start.** New section 0 carries the working
  prompt to hand a new agent, the archive and naming conventions, how to talk to
  David, and the split between what he owns and what the agent owns. Section 4c
  records the Vita overlap with both the wrong and the right cure. The gaps list
  is current and now names the `--skip-audio` caveat (staged mp3/ogg do not play)
  and the single-voice audio limitation.
- `--skip-audio` remains as shipped in 128; the Vita run confirmed it works
  (`audio sources staged unconverted`, staging 116224 KB -> 115823 KB).

## 2026-12-12 - Audio conversion stops being a tax on every build

- **`--skip-audio` (128).** `./build.sh <targets> --skip-audio`, or
  `CWV_SKIP_AUDIO=1`, stages audio sources unconverted. Useful while iterating
  on anything that is not the audio itself.
- **Packed audio is cached across builds.** `tools/optimize_web.sh` keeps
  packed containers in `build/.cwa-cache/<profile>/`, keyed by source path,
  size, mtime and profile. A rebuild re-packs only what changed; verified with
  a two-run test showing `reused cached sn_ClueScroll.cwa` on the second pass.
  Delete the cache directory to force a full re-pack.
- **Audit notes** (no code change needed, recorded so they are not re-derived):
  WebGL scissor clipping is applied in the rasteriser; z-index paint ordering
  exists; `texImage2D(..., null)` already allocated storage correctly;
  `position: fixed` is viewport-anchored by subtracting the content origin.
- **Known gaps confirmed by the audit**: the audio engine plays one sound at a
  time (`cwv_audio_play_url` stops the previous one, so music and effects cut
  each other off); `position: sticky` renders as relative; `blendFuncSeparate`
  alpha factors are ignored and blend modes are reduced to the three common
  source/destination combinations.

## 2026-12-12 - The Vita link that broke when WebGL arrived

- **`vita-elf-create` segment overlap fixed (127).** Adding `cwv_gl.c` pushed the
  executable far enough that the SCE module block no longer fitted in the gap
  between the first and second loadable segments: `Cannot allocate 3764 bytes
  for SCE data at end of segment 0; segment 1 overlaps`. Vita segments are now
  linked with `-z max-page-size=0x100000` (`CWV_VITA_SEGMENT_ALIGN`, a cache
  variable), which leaves a large, effectively constant gap. The cost is virtual
  padding, at most 1MB in the packaged eboot.
- **`./build.sh all` no longer corrupts its own target list.** The "all"
  expansion reused the outer loop variable while deduplicating, so the walk
  could skip or repeat platforms. Inner loop now uses its own variable.
- **Failure handling verified.** `./build.sh vita linux -y` with a failing first
  target still builds the second and prints `vita: FAILED` / `linux: ok`.
- HANDOFF.md gained a troubleshooting entry for the overlap, including the
  `0x400000` fallback.

## 2026-12-12 - Several platforms in one command, and the handoff brought current

- **`build.sh` takes multiple platforms (126).** `./build.sh linux windows`
  builds each in the order given and prints one summary; `all` still expands to
  every platform, duplicates are dropped, and `-y`, `--debug` and
  `--webapp DIR` forward to every port. The single-target path is unchanged, and
  the dispatcher now returns instead of `exec`-ing so the loop can continue.
  Verified: `./build.sh linux windows -y` produced both binaries and
  `linux: ok / windows: ok`.
- **`HANDOFF.md` brought from build 103 to 125 (126).** New section 4c records
  the 22 builds since the last handoff: JS stack traces and timing, canvas and
  `data:` URL fixes, the WebGL recorder and the software pipeline, the clip
  mapping fix, the Linux port and its path bugs, shared CWV.log, and the
  menu-only exit rule. The platform table gained Linux, the stale "Task 0" was
  replaced with the current one (make the game visible, then measure), and a new
  gaps list names what is genuinely missing: audio on Wii and Linux, video,
  WebAssembly, the HTML menu, CSS device features, and `screen`/`matchMedia`.
- **WebGL knobs documented (126).** `docs/MANIFEST_KEYS.md` now lists
  `beta-enable-webgl`, `webgl-quality` and `webgl-space` with their values and
  defaults, since a tuning switch nobody can find is not a tuning switch.
- **`cwv-args` no longer truncates at 255 characters (126).** The raw string is
  kept for modules that read their own switches (`webgl-quality`, `webgl-space`),
  and a manifest with several switches was at risk of losing the last one.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-12 - Vertices land on screen, and Linux paths stop lying

- **The clip mapping is solved (125).** The runner sends five matrices that are
  a view transform (translate by half the viewport), not a clip-space
  projection: applying them and then mapping to the viewport put every triangle
  far off screen. Two fixes: matrix composition now follows the shader's own
  order (`matrices[n-1] * ... * matrices[0]`), and the pipeline decides from the
  first transformed vertex whether the export sends clip space or pixels, then
  draws pixels directly. Overridable with `webgl-space=clip|pixels` when an
  export differs. Result: 976-1912 triangles and 29-57 million pixels written
  per run, into the visible 800x600 canvas. The frame is still the game's own
  black, which is now a game-state question rather than a pipeline one.
- **Drawing follows the context it was made on (125).** A page can hold several
  canvases (GameMaker keeps an offscreen one), and the last-created context was
  winning. Each context now carries its canvas node and re-targets on every
  call, so a page with many canvases paints the right one.
- **Linux paths (125).** Three real bugs, all of which made the same build work
  from one shell and fail from another:
  - a relative `--root` was resolved against the caller's working directory; it
    is now relative to the executable, which is what a launcher needs;
  - the content root is resolved to an absolute path once at startup;
  - CWV.log was written into the content directory, which is read-only on a
    packaged build, so it failed silently. It now goes next to the executable,
    like the Windows port, and the boot banner records both paths.
  Verified by launching from `/tmp` with no `--root`: the page loads from
  `<exe>/web`, the texture decodes, and the run draws 976 triangles.
- **Diagnostics that answered this, kept in (125):** the first non-identity
  matrix with its values, the first raw vertex, the resolved vertex space, and
  one line per canvas node at draw time (size, display, texture, dirty).
- Gates: 35 green, `FAILURES=0`.

## 2026-12-11 - A software WebGL pipeline: the geometry arrives, the matrix is wrong

Own pipeline, per David: performance over fidelity, our own code, tunable.

- **`core/cwv_gl.{c,h}` (124).** A fixed-function software rasteriser for the
  triangle work these exports do: textures (upload/sub-upload/filter), buffers,
  programs with named attribute roles, uniforms (colour, matrix, sampler),
  framebuffer objects with a colour attachment, viewport, scissor, blend and
  clear, and `drawArrays` for TRIANGLES and TRIANGLE_STRIP. Fixed-size tables,
  no per-frame allocation.
- **Quality knob (124).** `webgl-quality=off|fast|normal|high` (or 0-3) in
  cwv-args, default normal: off keeps the recorder, fast is nearest with integer
  edges, normal adds subpixel edges, high adds bilinear sampling. Read by the
  pipeline itself, so a console can be tuned without touching the JS layer. The
  chosen level and target are logged at startup.
- **Two real bugs found and fixed while wiring it (124).** GL handles are now
  JS objects, not numbers: the runner stores its own bookkeeping on them
  (`program._bP1 = []`), and property assignment on a number silently dropped,
  which surfaced as "cannot read property 'push' of undefined" inside the game.
  And attribute locations are now assigned per name instead of all returning 0,
  which had every attribute overwrite one slot, reading UVs as positions.
- **Where it stands, honestly (124).** The pipeline runs end to end: the export
  creates textures, uploads pages, binds buffers, and issues `drawArrays` with
  TRIANGLES, producing 1600-2400 rasterised triangles per run. **Zero pixels are
  written**: the transformed vertices land outside the viewport (-80002, 45602
  against an 800x600 viewport), so the matrix/clip mapping is wrong. The next
  probe is how the runner sets its `matrices` uniform: one call with an array,
  or one call per element, which decides whether multiplying them is right at
  all.
- **`cwv_gl` is linked everywhere (124).** Windows, Linux, Wii and Vita build
  lists plus the 15 desktop gates that compile the engine standalone.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-11 - WebGL: measured, not guessed

- **Answer to "do we need WebGL": yes, and the size is now known (123).**
  `beta-enable-webgl` hands the page a recording GL context instead of null.
  With it, the export compiles shaders, uploads texture pages, fills buffers and
  calls `drawArrays`, so its sprite path is alive. The whole surface is **51
  distinct methods and 5 shaders**, listed in `docs/GAMEMAKER_HTML5.md`. No
  `drawElements`, no instancing, one `getExtension` call, no extension use.
- **The recorder draws nothing and says so (123).** It answers plausibly so the
  runner proceeds, records the first use of every method to the page console,
  and keeps the first four shader sources verbatim. The canvas is unchanged:
  this is instrumentation, not a renderer.
- **Real bug found by the recorder: `data:` URL images were truncated (123).**
  `cwv_node_load_image` resolved every URL through a 1024-byte buffer, so an
  embedded base64 PNG was cut short and failed as "PNG chunk extends beyond
  input". GameMaker exports embed texture pages exactly that way. `data:` URLs
  now go straight to the decoder and the node's `src` field is left empty when
  the payload does not fit, which is honest: it is a record, not a payload.
  Verified: the decode error is gone from the console.
- **`beta-enable-webgl` is no longer a lie (123).** The old message said the
  flag was ignored; it now enables the recorder, and `cwv_webgl_enabled()`
  reports it.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-11 - Exit button is a menu control; every port keeps CWV.log

- **No exit button over the page (122).** Corrected per David: the forced exit
  is a menu control, not a page control. `cwv_forced_exit` no longer draws over
  the page on any port; the Linux port's arming on load failure is gone, and its
  header now states the contract - arm it only while a menu is open, disarm when
  it closes, and it is the cut-down backup for the HTML-menu era, not a
  permanent overlay. The native CWMenu keeps its own Exit button. Verified: with
  a page that fails to load, the bottom-right pixel is the page background, so
  nothing is drawn there.
- **`cwv_log` is shared by every port (122).** `sources/shared/sources/core/
  cwv_log.{c,h}` owns CWV.log: `cwv_log_open(dir)` creates it, `cwv_log_write`
  appends and echoes to stderr, `cwv_log_console` records the page's own
  `console.error`/`console.warn` and thrown-exception lines. The JS console
  funnel calls it, so a build with no visible console still has a record.
- **Linux writes CWV.log now (122).** It did not before; it only printed to
  stderr. It opens `<app root>/CWV.log` at boot and records the boot banner,
  viewport, load result and a clean-shutdown line, mirroring the Windows file.
  Verified under Xvfb: the file contains the banner, `load failed: ...`, and
  `shutdown clean`.
- **Windows records the entry path (122).** `entry url:` and `entry path:` are
  logged before the load attempt, so a runner that cannot see the folder
  (a sandboxed Bottles install, for instance) says so in the log instead of
  looking like a path bug.
- **Build lists updated (122).** `cwv_log.c` added to the Windows, Wii and Vita
  builds (Wii U globs the shared tree), to `build-linux.sh`, and to the 14
  desktop gates that compile the engine standalone.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-11 - Linux joins build.sh, and reads the same manifest as Windows

- **`linux` is a first-class target (121).** `./build.sh linux` and
  `./build.sh 5` both resolve to `sources/build-linux.sh`; `all` now includes it
  after windows, and the usage text and menu list it.
- **`sources/build-linux.sh` rewritten to mirror build-windows.sh (121).** It
  reads the manifest for `name`, `version`, `webpage`, `webappDirectory`,
  `cwv-args` and the architecture matrix, stages the web content into
  `build/linux/web` so the runtime layout matches the other ports, writes
  `run.sh` against the staged content, and keeps the progressive percentage
  output. New flags: `--webapp DIR`, `--arch LIST`, `-y`, `--debug`.
- **Architectures (121).** `linuxArchitectures` (or `linux.architectures`)
  accepts the same names and aliases as the Windows key: x64, x86, arm32,
  arm64. This port builds natively, so the host architecture is built, x86 is
  also built on an x64 host when `-m32` works, and anything without a toolchain
  is skipped with a one-line reason rather than failing the build.
- **Verified:** `./build.sh linux` runs end to end, staging 11 content files and
  producing `build/linux/CWebView`, and `build_linux_gate.sh` now also asserts
  that the wrapper resolves the target by name and by number.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-10 - Why the sprites never draw: the sprite table is empty

The draw-pass probe found the actual cause, and it is not in our canvas code.

- **`_Yy._Zy(sprite_index)` returns null (120).** Of the 3 live instances in
  `rm_Title`, one has `sprite_index = 37` and two have none (controller-style
  objects). The one with a sprite resolves to **no sprite at all**: the sprite
  store has no entry for it. A sprite draw with a missing sprite skips silently,
  which is why there is no error in the console and no blit in the counters.
- **Registration goes through the GL object (120).** Surface helpers call
  `_xo._3R1(...)` and page upload calls `_xo._IQ1(...)`. With every WebGL
  context request returning null, `_xo` is null, so pages and surfaces are never
  registered and the 2D fallback has nothing to blit. The fallback is real
  (surfaces are composited with `drawImage` every frame) but incomplete.
- **Consequence, stated plainly:** this export needs WebGL before it shows
  anything past its background. CWebView's 2D canvas support is necessary but
  not sufficient for it. That reframes the next piece of work from debugging to
  a decision about scope.
- **`docs/GAMEMAKER_HTML5.md` (120).** Only the general parts were added, per
  David's instruction: that a missing sprite draws nothing silently, that page
  and surface registration run through the GL object, and what that means for
  any export of this kind. Per-game status stays out of it.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-10 - mLIFF's instances are alive; the draw pass is the gap

A correction to build 118's conclusion, and a much narrower target.

- **The instances exist (119).** Build 118 reported no instances, based on a
  layer field that this runner does not use. Counting them properly (own
  properties of `_kL._lL`, which is what `instance_count` reports) gives **3
  live instances** in `rm_Title`, whose definition holds 2 layers and 2
  instances. Instantiation works.
- **So the export is not stuck before drawing.** It has live instances, it
  composites a surface to the screen every frame (449 times per run), and it
  never blits a single sprite. The remaining gap is inside the draw pass.
- **`docs/GAMEMAKER_HTML5.md` corrected (119).** The status section now records
  the live-instance measurement, the method used, and the warning that layer
  fields are not where instances live on this runner, so the same wrong turn is
  not taken twice.
- **Next probe, written down rather than guessed:** instrument the draw pass to
  log which instance draws what, whether its sprite index is set, and whether
  the sprite draw is skipped before it reaches `drawImage`.
- Audio stays out of scope as agreed; the .ogg assets and the CWA pipeline are
  untouched by any of this.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-10 - Windows capture, and where a GameMaker export actually stops

- **`--frames N --screenshot out.ppm` on Windows (118).** The same headless
  capture the Linux port has: run N frames, write the client area as a PPM and
  exit. It reads back through `GetDIBits`, so it captures whatever GDI drew
  regardless of render path. Nothing else test-specific was added, as asked.
  The Windows target still builds for both architectures and the gate passes;
  the capture itself is unverified here because this sandbox has no Wine, so it
  needs a run on David's machine.
- **`docs/GAMEMAKER_HTML5.md` (118).** The export-format knowledge collected so
  far, written down so it stays about GameMaker exports rather than about
  mLIFF: what an export expects from the browser, what CWebView provides, which
  three probes answer "why is the frame black", and the rule that fixes belong
  in the engine.
- **mLIFF: the export never reaches its sprite drawing (118).** A temporary
  probe of the running room (reverted before commit) shows 8 layers with one
  visible and no instances in the layer lists the runner walks, while the
  engine still records zero texture-page blits. So the export is not drawing
  sprites that we then lose; it is not drawing sprites at all. The next probe is
  whether the room's instances are created, which is before any blitting
  question.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-10 - Forced exit kept, CWMenu set aside, and no texture blits

Three things: the exit button that must never go away, the start of the CWMenu
extraction, and a hard fact about why mLIFF is still black.

- **`cwv_forced_exit` (117).** The one piece of CWMenu that stays in the core:
  `sources/shared/sources/core/cwv_forced_exit.{c,h}` draws a labelled button
  bottom-right, hit-tests it, and activates on release over it, with no menu
  system behind it and no allocation. It draws through the platform seam, so it
  works on every port. The Linux port arms it when a page fails to load and
  quits on click; verified under Xvfb (red button, white EXIT label, click
  exits). Ports decide when to arm it, and the Wii keeps its always-visible
  Exit rule.
- **New gate `build_forced_exit_test.sh` (117).** Compiles it with `-Werror`
  and checks the behaviours that matter: nothing when disarmed, a visible label
  when armed, activation only on release over the button, and no activation
  when the press started elsewhere or dragged off.
- **CWMenu extracted to `deprecated/cwmenu/` (117).** The native screens, the
  CWM script runtime, the templates, `default.cwm`/`extras.cwm`, the DSL docs
  and the four menu gates now live there with a README explaining what replaced
  them and what deliberately did not move. A standalone archive is delivered
  separately for a deprecated GitHub repository. **Not yet removed from the
  build:** four ports and four gates still reference it, and that surgery needs
  its own pass rather than a rushed one.
- **mLIFF: zero texture-page blits (117).** drawImage calls are now split by
  source size. Over a run: 449 image calls, **449 surface composites, 0 page
  blits**. The game composites its surface to the screen every frame and never
  once blits a texture page into that surface, so its sprite and tile layers
  draw nothing at all. That rules out our blitting path: the failure is in the
  game's layer setup, not in canvas drawing.
- Gates: 35 green, `FAILURES=0`.

## 2026-12-10 - A Linux port: X11 window, software framebuffer

The third development target. `sources/linux/` implements the console seam for
a desktop Linux machine, and it renders mLIFF on the first run.

- **`sources/linux/cwv_platform.c` (116).** The whole seam in software: files
  through POSIX calls, textures as top-down RGBA8, libpng for PNG, the shared
  BMP and CWI decoders for those containers, and the shared 8x8 font for text.
  Drawing is rectangle/circle/texture rasterisation into one 32-bit XRGB8888
  framebuffer with alpha blending and rect clipping.
- **`sources/linux/main.c` (116).** One X11 window, `XPutImage` to present,
  keyboard mapped to console buttons (arrows to the D-pad, Space to A,
  Backspace to B, X to X, Z to Y, Q/E to L/R, Return to START, Tab to SELECT),
  pointer motion and clicks, wheel to scroll, and auto-repeat filtered so a
  page sees one keydown and one keyup per press.
- **Headless capture (116).** `--frames N --screenshot out.ppm` runs N frames,
  writes the framebuffer and exits. That is how the port is verified here, under
  Xvfb, and it is the cheapest way to see what the renderer produced on any
  machine.
- **`sources/build-linux.sh` (116)** builds it with the same progressive
  percentage output as the other ports, checks for libX11 and libpng with a
  message naming the package, and writes a `run.sh` wrapper.
- **Verified:** builds clean, links, runs under Xvfb, loads
  `file:///app0/index.html` from the mLIFF fixture and renders its UI (dark
  background, grey text, the mod menu's accent colour) in 300 frames.
- **Deliberately not there yet:** audio, network, the on-screen keyboard and
  rotated texture draws are stubbed or approximated, and the native CWMenu is
  not wired into this port. Text uses the 8x8 bitmap font, so a TTF-heavy page
  will look coarse until freetype is added.
- **New gate:** `build_linux_gate.sh` compiles both Linux sources with
  `-Werror`, and skips (rather than fails) where X11 or libpng headers are
  absent, since a machine without them says nothing about the port.
- Gates: 34 green, `FAILURES=0`.

## 2026-12-09 - Vita link: libcurl and libcrypto need POSIX threads

Reported from a real Vita build on the user's machine: `libcurl.a` and
`libcrypto.a` both reference pthread and libc symbols the link did not provide.

- **`libpthread.a` is linked when the SDK has one (115).** libcurl and libcrypto
  are built with POSIX threads, and the Vita link line never included the
  pthread archive, so `pthread_rwlock_*`, `pthread_once`, `pthread_key_*`,
  `pthread_self`, `pthread_equal` and `pthread_atfork` were all unresolved.
  `VITA_PTHREAD_LIB` joins the `--start-group`, so ordering cannot matter.
- **`sources/vita/cwv_vita_compat.c` (115).** `sched_yield` and
  `pthread_atfork` are libc rather than pthread symbols and can be missing even
  on SDKs that ship libpthread, so they are always defined weak: a real
  implementation wins, and the stub only exists when nothing else does.
- **Full fallback when there is no libpthread (115).** If
  `${VITASDK}/arm-vita-eabi/lib/libpthread.a` is absent, CMake defines
  `CWV_VITA_NO_PTHREAD` and the same file supplies single-threaded stubs for the
  rest. That is only correct while the browser stays single threaded, and the
  file header says so.
- **Real bug: `img_pending_type` was one byte short (115).** The field was
  `char[16]` and `"oncanplaythrough"` needs 17 with its terminator, so gcc-15
  reported truncation and the handler name was stored clipped. It is `char[24]`
  now, which would have mis-fired audio element load events.
- **Truncation warning in `cwv_node_load_image` (115).** The local resolved
  buffer was 1200 bytes and the node's `src` field is 1024; they match now, so
  the copy cannot truncate.
- Verified: the compat file compiles warning-free under `-Wall -Wextra -Werror`
  for the Vita code path, and all gates stay green.
- Gates: 33 green, `FAILURES=0`.

## 2026-12-09 - Where the black frame comes from

Diagnostics for the remaining mLIFF problem, plus the answer to "is anything
being drawn at all".

- **The drawing lands on the right canvas (114).** `g_cwv_last_canvas_node`
  records the node the last resolved 2D context belonged to; it is node 1, the
  visible 800x600 canvas, so this is not a compositing mistake.
- **The op mix (114).** Over a harness run: 2474 canvas calls, of which 1485
  fillRect, 494 drawImage, 494 fill, 1 fillText, 0 clearRect. So the game is
  drawing, and it is blitting, not just clearing.
- **What it blits (114).** The first drawImage calls are `drawImage(surface, 0,
  0)` from an 800x600 canvas: GameMaker composites its surface onto the screen
  once per frame. That accounts for almost every drawImage call, which means
  texture-page blits into the surface are the thing that is not happening.
- **Every canvas is opaque black (114).** The visible canvas and both 800x600
  surfaces read centre pixel 0,0,0,255, so the surface is filled black and then
  copied. The scene never reaches the surface.
- New probes kept in the engine because they answer a recurring question: last
  draw target, per-op counters, and a hint when a drawImage source has no
  bitmap (no misses were seen, so sources are valid).
- Gates: 33 green, `FAILURES=0`.

## 2026-12-09 - Timers on a wall clock: mLIFF's frame pump runs

The frame loop was dying one frame after the main loop started, and the cause
was the engine's clock.

- **`js_now_ms()` uses a wall clock, not CPU time (113).** `clock()` counts
  processor time, so a page that sleeps or waits for vsync sees its clock crawl:
  `setTimeout(fn, 16)` fires long after 16 ms and any loop that reschedules
  itself through timers stops. mLIFF's pump did exactly that. On the POSIX ports
  it now reads `CLOCK_MONOTONIC`; mingw declares the constant without a linkable
  symbol, so `_WIN32` keeps the CPU clock as a documented fallback.
- **mLIFF now runs a real loop:** phase 3, 421 frame ticks over the harness run,
  about 6 canvas drawing calls per frame and 2214 in total, where before there
  were 19 in total and no per-frame calls at all.
- **Page load fell from 1.84 s to 0.44 s** as a side effect, because the loader's
  own timed waits stopped waiting on CPU time.
- **Frame cost, honestly measured (desktop x86, stub renderer):** 10.95 ms game
  update plus 0.04 ms renderer per frame, about 55 fps equivalent. That is a
  real workload now, not the idle 0.45 ms of the previous build, and it is the
  number to watch on Vita hardware.
- **Still flat:** every canvas reports a single colour, so the draw calls are
  reaching a surface that does not end up on screen, or drawing only a clear.
  Next step is recording which canvas node receives the ops.
- **Mod sources are the project directory now.** `experimental/liff-port/mods/`
  is the source of truth, mirrored into `web/mods/` by
  `tools/liff_mods_sync.py` (with `--check` for CI) so the page can read them.
  The README says which side to edit.
- Gates: 33 green, `FAILURES=0`.

## 2026-12-09 - Mods as real files, and XHR that behaves like a browser

The console-input mod now lives in the game directory as editable files, and the
engine's XHR stopped firing inside send().

- **Mods load from `mods/` inside the game directory (112).** `mods/index.json`
  lists the folders; each folder holds its own `package.jsonc` and the files the
  manifest names. `ConsoleInput` moved out of `mods_bundled.js` into
  `web/mods/console-input/`, so it can be edited in place without re-bundling
  into a base64 zip. The bundled list stays as the fallback for packed games,
  and bundled mods keep their order so a packed game behaves as before.
- **ModKit reads those files synchronously (112).** Bootstrap is synchronous, so
  the folder scan uses `open(..., false)`; the loader reports
  `loaded ConsoleInput from mods/console-input` and the boot line still reads
  `2/2 mod(s) active`.
- **XHR completes on the next tick, like a browser (112).** `send()` used to
  fetch and fire `onload` before it returned, so `xhr.send(); xhr.onload = fn;`
  attached the handler to a request that had already finished. Requests now
  queue and complete in `js_tick`. `open(method, url, false)` stays synchronous,
  which is what a loader reading its own files needs.
- **XHR reads local resources (112).** A `file:///` page can fetch its own files
  through the same path `<script src>` and `<img>` use; anything else still goes
  to the console network seam.
- **`decodeText` needed bytes, not strings (112).** There is no `TextDecoder` on
  this engine, so the byte loop ran on a JS string and produced garbage
  (`invalid json (at offset 1)`). ModKit now UTF-8 encodes fetched text first.
- **Restored `__MODKIT_SPRITE_LAYOUT__` (112).** It lived at the bottom of
  `mods_bundled.js` and was dropped when the key mod was removed, which made
  FireflyPet's overrides fail to match. Found by testing one mod at a time.
- **CHANGELOG.md truncated (112).** 5571 lines down to 709; everything before
  the 2026-10-31 release moved unedited to
  `docs/CHANGELOG-ARCHIVE-2026-10.md`, with a pointer at the end of the file.
- **mLIFF status:** the game has a 2D context and reaches its main loop, but
  still issues no per-frame canvas calls, so the next trace is the room draw
  step inside its frame tick.
- Gates: 33 green, `FAILURES=0`.

## 2026-12-09 - Proposal: HTML menu with a native fallback

Documentation only; no engine changes.

- New `docs/MENU_HTML.md` records the proposal to draw the in-app menu as a
  normal HTML/CSS/JS page instead of native code, with a `CWV.*` bridge over
  the host calls that already exist.
- The recommendation is "both, with the native menu as an automatic fallback",
  not "replace": the menu is the recovery path when a page hangs the JS engine,
  it must draw the built-in Exit button even when its config is missing, and it
  must open before any JS context exists.
- Also records what browser DevTools does and does not cover for menu work:
  the page itself is debuggable in Chrome, the console is not (no CDP on Vita,
  Wii U or Wii), and `CWV_CONSOLE_STREAM` plus the in-engine DevTools panel are
  the on-device equivalents.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - The loader finishes: element identity and the main loop

mLIFF now reaches its own "Entering main loop..." with every asset loaded. Two
engine bugs were behind it, and both were general, not game-specific.

- **One JS wrapper per element (110).** Wrappers were rebuilt on every lookup,
  so `img.onload = fn` set a property on a throwaway object and the handler was
  gone by the time the load completed. A browser has one object per element for
  its whole life and code depends on it. Wrappers are now cached in
  `__vw_elems` by node index, so properties, handlers and identity persist.
  This alone moved the loader from `total=18 done=0` to `done=18`.
- **`HTMLImageElement` and friends exist (110).** `x instanceof
  HTMLImageElement` threw a ReferenceError. HTMLElement, Element, Node,
  HTMLImageElement, HTMLCanvasElement, HTMLVideoElement, HTMLAudioElement,
  HTMLDivElement, HTMLScriptElement and HTMLBodyElement are now constructors
  whose `.prototype` is the shared element prototype, so instanceof answers
  true for elements. The limitation is real and noted in the source: canvas and
  img are indistinguishable to that test.
- **`js_canvas_op_count()` (110)** counts canvas drawing calls, because "renders
  nothing" and "never calls a drawing API" look identical on screen.
- **Verified:** `Entering main loop...`, 18/18 assets, ModKit with 2 mods,
  console LEFT arriving as keyCode 37, page load 1.84 s, 0.77 ms game update and
  0.03 ms draw per frame. All 33 gates green.
- **Still black:** the game is in its main loop and issues only ~19 canvas draw
  calls in total, none per frame, so it is not reaching its 2D draw path. WebGL
  is correctly refused (four context names tried, all logged) and `_xo` stays
  null, so the 2D fallback is what to trace next.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - Load events fire on the next tick, like a browser

A correctness fix that matters far beyond this game: the engine fired image load
events inside the `src` setter, which is not what a browser does and which
silently breaks the most common loader pattern there is.

- **`img.src` fires `onload` on the next tick (109).** A browser queues the
  event, so `img.src = url; img.onload = fn;` works. Firing synchronously meant
  a handler attached one line later never ran, and an asset loader waited for a
  completion that had already gone by. The event now goes on a pending queue and
  `js_tick` fires it on the following frame.
- **`<audio>`/`<video>`/`<source>` `src` (109).** The element `src` setter tried
  to decode everything as an image, so a sound asset failed and fired nothing at
  all. Non-image elements now check that the file exists and report
  `oncanplaythrough` or `onerror` on the next tick.
- **`onerror` now fires for a missing image (109)**, instead of staying silent.
- **Page load improved** from 2.55 s to about 1.9 s for the fixture (fewer
  failed decodes to log).
- **Attempted and reverted:** Audio-element event plumbing
  (`addEventListener`/`canplaythrough` on `Audio`). Two gates caught it as
  wrong, and instrumentation proved the game never constructs an `Audio`
  object, so it was reverted rather than debugged. The finding is in the
  changelog so the next attempt starts from evidence.
- **Still open:** the loader announces 43 assets and never reaches its
  "Entering main loop" step. Only one dynamic `<script>`, zero `Audio`
  constructions and zero XHR requests occur, so the sound path is none of those
  three and that is the next thing to identify.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - Diagnostics for a silent stall, and honest frame numbers

The game's animation loop runs at 60 fps and its canvas is cleared every frame,
but nothing is ever drawn on it. Finding that required better instruments than
I had, so this build is mostly diagnostics.

- **`CWV_CONSOLE_STREAM=1` (108)** mirrors the page console to stderr as lines
  are written. The in-page console is a ring buffer, so a loading screen evicts
  exactly the early lines you need when a loader stalls.
- **`getContext()` refusal is explained (108).** It returns null for anything
  but "2d", and now logs why: not a canvas, canvas disabled by the beta key, or
  an unimplemented context type. A page silently handed null was
  indistinguishable from a page that draws nothing.
- **`js_pending_raf()` / `js_pending_timers()` (108).** Public counters for
  outstanding scheduled work. A loop that has silently stopped looks exactly
  like a page that draws nothing; this tells the two apart.
- **Dynamic scripts and XHR are named in the console (108)**, with the URL and
  outcome, so a loader waiting on one asset is visible.
- **Boot harness (108)** paces frames at 60 Hz instead of running 600 of them in
  0.2 s (the game's loader and animation advance on wall-clock time, so the old
  loop gave it about a dozen animation callbacks), runs 120 further frames after
  a console press, reports pending work, and probes the animation loop by
  wrapping `requestAnimationFrame` *and* `requestAnimFrame` (GameMaker schedules
  through its own polyfill).
- **Measured (desktop x86, stub renderer, paced):** page load 2.55 s; 0.45 ms
  game update and 0.03 ms renderer draw per frame before input, 0.49 ms and
  0.03 ms after. The animation loop registers 60 frames in 60 paced frames.
- **Where it stalls:** the loader announces 23 `sn_*` sound assets and only one
  dynamic `<script>` ever reaches appendChild
  (`tph_ArmorGamesIntro.js`). Zero XHR requests are made, so this is not the
  synchronous XHR path. Next step is identifying which loader path announces
  those 23 assets.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - dynamic scripts, parentNode, and the first frame timing

The game now allocates and clears its own 800x600 canvas, and the harness can
measure the frame loop instead of guessing at it.

- **Runtime `<script src>` loads and runs (107).** GameMaker loads its sound
  data by creating a script element, setting src, appending it and waiting for
  `onload`. appendChild now loads, runs and fires the callback, and fires
  `onerror` when the file is missing. Before this the asset loader waited
  forever.
- **`insertBefore` (107).** Same placement as appendChild; sibling order inside
  a container is not modelled yet, and the comment says so.
- **`parentNode` / `nextSibling` / `previousSibling` (107).** The flat node
  array keeps nesting as `depth`, so the parent is the nearest earlier box one
  level up, exactly as the parser emitted it. The runtime walks up from an
  element to insert dialogs and overlays.
- **`setAttribute("id"/"class")` now stored (107).** An element created at
  runtime was invisible to `getElementById` because its id was never recorded.
- **`document.head` falls back to body (107)** when the page has no head node.
- **Boot harness measures (107).** It drives `update()` + `draw()` like a real
  frame loop (the loader advances on timers, so draw alone left it stalled),
  reports page load time, per-frame game time and renderer time separately,
  counts page nodes, and dumps the first painted canvas to a PPM for inspection.
- **Measured on this desktop (x86, stub renderer):** page load 2.52 s for the
  fixture (parse + 3.4 MB script + asset decode); 600 frames of update+draw at
  0.38 ms/frame, split 0.36 ms game (update) and 0.02 ms renderer (draw). The
  canvas is allocated and cleared but still solid black: the game has not
  reached its first real frame, so these are loader-state numbers, not gameplay
  numbers, and the stub renderer says nothing about Vita or Wii GPU cost.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - appendChild, Image, and the game's asset loader

The GameMaker runtime now gets past element creation and starts loading its own
assets through `new Image()`. The engine's own loader reports 43 assets loaded
in the boot harness.

- **`appendChild` / `removeChild` (106).** The node array is paint order and
  layout is computed at parse time, so appendChild clears `detached` and gives
  the node a box instead of re-flowing the page. A created canvas is fitted to
  the viewport without distortion, which is the only geometry that makes sense
  before the game applies CSS. Created nodes are already last in the array, so
  they paint on top without being moved - moving one would invalidate the node
  index every JS wrapper holds.
- **`new Image([w[,h]])` (106).** Creates a detached `img` node.
- **`img.src` (106).** Loads through the same decoder and cache the `<img>`
  parser uses, via the new public `cwv_node_load_image()`, then fires `onload`.
  The load is synchronous, so `onload` runs before the assignment returns.
- **`naturalWidth` / `naturalHeight` (106).** Read back from the loaded texture.
- **Boot harness (106).** Now asks `ModKit` directly instead of scanning the
  console ring buffer (a loading screen pushed the boot lines out and made the
  harness report a false negative), draws 120 frames because the asset loader is
  frame-driven, and reports how many game canvases exist and whether any has
  painted pixels.
- **Status:** boot, mods (2 active) and console input all verified; one game
  canvas exists and has not painted yet. The loader finishes its asset list and
  the next step is finding what it waits on before the first frame.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-27 - mLIFF boots: window/global unification, stack traces, DOM gaps

The GameMaker build now starts, the ModKit loads both mods, and console input
reaches the game. Everything below was found by the headless boot harness, in
this order - each fix revealed the next.

- **Script errors report their stack (105).** `js_report_error()` pulls the
  duktape `stack` and collapses the frames onto one console line. Before this,
  a 3.4 MB bundle reported `TypeError: unexpected type` and nothing else.
- **`window` IS the global object (105).** It used to be a plain object
  registered under the name "window", so `window.ModKit = {...}` followed by a
  bare `ModKit.bootstrap()` threw ReferenceError. The window properties are now
  copied onto the global object, and window/self/globalThis point at it.
- **`load` and `DOMContentLoaded` fire (105).** Nothing in the engine ever
  dispatched them, so any page that starts from `window.onload` - the GameMaker
  runtime does - silently did nothing. Both fire after the scripts run, and
  `document.readyState` becomes "complete".
- **`location.search/hash/pathname/protocol/host/hostname/port/origin` (105).**
  location only had `assign` and `href`; start-up crashed on
  `location.search[0]`. One C accessor answers every part from the page URL.
- **`document.URL` / `documentURI` / `referrer` / `charset` / `compatMode` /
  `readyState` (105).** `document.URL.substring(0,5)` is read during start-up.
- **`document.body` / `head` / `documentElement` (105).** Set after parsing.
  The node model is flat, so body falls back to the first node when the markup
  has no explicit `<body>` (the LIFF page is one div).
- **`alert` / `confirm` / `prompt` (105).** alert logs to the page console,
  confirm answers true, prompt answers null. A missing `alert` aborted start-up.
- **`getBoundingClientRect()` (105).** Projects the laid-out node box into
  client coordinates (zoom and scroll applied); no new layout.
- **`setAttribute` / `getAttribute` / `removeAttribute` (105).** width/height on
  a canvas are real (they resize the backing store), `src` and `id` read back;
  other attributes are accepted without re-running CSS.
- **`XMLHttpRequest.prototype` (105).** The constructor had no prototype, so
  `"response" in XMLHttpRequest.prototype` threw. It now has a real prototype
  object with `response`/`responseText`/`status`/`readyState`/`responseType`
  and the methods, and instances get it via `__proto__`.
- **Boot result:** `modkit booted: yes`, `console LEFT: arrived as keyCode 37`,
  both mods active (FireflyPet and ConsoleInput). The next named blocker is
  `appendChild`, then whatever follows it.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-26 - Handoff updated to build 103

Documentation only; no engine changes.

- `HANDOFF.md` rebaselined from `290894e` (2026-11-10) to `5ef8abe` (build 103).
- New §4b records builds 98-103 as one thread: the GameMaker HTML5 goal, what
  each build shipped, the LIFF fixture and its `ConsoleInput` mod, and how to
  boot it headlessly with `desktop_test/build_liff_boot_test.sh`.
- New Task 0/0b/0c in §8: stack traces on uncaught script errors first, then
  the named blocker, then page modes (None/Browser/App/Cursor, which do not
  exist yet), then Path2D behind `beta-enable-path2d`.
- New §9b lists the open issues honestly: the unlocated `TypeError`, missing
  page modes, dead `features.cursor`, synchronous text-only XHR, detached
  createElement nodes sharing the 512-slot array, ASCII-only canvas text, and
  the outstanding hardware validation.
- The CWA/audio tasks stay in §8 as backlog, explicitly marked as not the
  current user priority.

## 2026-11-26 - document.createElement and XMLHttpRequest

Two more of the APIs the GameMaker runtime calls before it draws anything.

- **`document.createElement(tag)` (103).** Returns a real node flagged
  `detached`: it lives in the node array (that is where a canvas backing store
  lives) but layout and paint skip it, so it behaves like an offscreen surface.
  `canvas` gets Chrome's 300x150 defaults and a working `getContext("2d")`;
  every tag gets style/setAttribute/appendChild/onclick through the existing
  element wrapper. The paint loop skips `detached` nodes.
- **`XMLHttpRequest` (103).** Synchronous subset, matching the engine's existing
  `fetch()`: `open`, `send`, `abort`, `readyState`, `status`, `statusText`,
  `responseText`, `response`, `onload`/`onerror`/`onreadystatechange`. It does
  NOT reorder work like a browser's async XHR, and `responseType` is text only.
- **Boot progress.** The fixture now gets past `createElement` and
  `XMLHttpRequest` and stops at `TypeError: unexpected type` inside Lost.js.
  That error carries no location, so the next step is a duktape stack trace on
  uncaught script errors rather than another API.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-26 - LIFF boot test, script loader fixes

First real boot of the mLIFF fixture, and the two engine bugs it exposed.

- **Scripts over 256 KB can load (102).** `load_resource` used `load_file`,
  whose `VW_MAX_HTML` cap is the HTML parser's contract; a 3.4 MB game bundle
  therefore failed with "cannot load script" even though the file was present.
  `.js/.mjs/.ts/.css/.json` now go through `load_text_file` (16 MB cap).
- **Extension detection (102).** The walk-back to the extension stopped one
  character late, so `Lost.js` compared as `"js"` against `".js"` and never
  took the text path. Fixed; the 3.4 MB script now loads.
- **`cwkbutton` renamed to `cwvbutton` (102)** for consistency with `cwv-args`
  and `CwvInput`. It was a coined name, not a convention.
- **`desktop_test/liff_boot_test.c`** boots the fixture headless, draws frames,
  dispatches a console button and checks it reaches `window.onkeydown` as
  keyCode 37. It is a diagnostic runner, deliberately not in `run_all_gates`
  while the game still cannot boot.
- **Next blocker, precisely:** `document.createElement` is undefined, which the
  GameMaker runtime calls before anything else. That is the next feature.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-23 - LIFF console input mod, window.on<type> dispatch

The LIFF fixture in `experimental/liff-port` is the real mLIFF build; the mod now
exists instead of a plan.

- **`window.on<type>` handlers fire (101).** `js_dispatch` builds the event once
  (`js_push_event`) and now also calls `window.onkeydown`/`onkeyup`/`onmouseup`
  property handlers, not just `addEventListener` callbacks.  This is what the
  GameMaker HTML5 runtime uses, so LIFF could never have seen engine input
  without it.
- **Raw console event channel (101).** `cwv_js_dispatch_console_key()` always
  raises a `'cwkbutton'` window event carrying `button` and `down`, then applies
  the keyboard shim only when `enable-key-shim` is on.  Mods get raw console
  input without the engine guessing at a mapping.
- **`window.CwvInput` (101).** `pointerX`/`pointerY` track the engine cursor, so
  a mod can synthesise a click where the cursor actually is.
- **`experimental/liff-port/mods/console-input`** - the mod itself.  LIFF reads
  arrows (37-40) and WASD, and interacts with `mouse_check_button(1)`, so the mod
  maps DPAD to arrows, A to a click at the cursor, B to Escape, X to Space and
  START to Enter.  The game's own files are untouched.
- **`tools/bundle_liff_mods.py`** rebuilds `web/mods_bundled.js` from the mod
  sources, preserving pre-bundled entries (FireflyPet) and the sprite-layout
  blobs that follow the array.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Key shim becomes opt-in, Vita storage dir, ModKit bridge

Owner direction: a built-in shim only suits games with ordinary keyboard
controls, so per-game input belongs in a mod.

- **The pad-to-keyboard shim is now a cwv-arg (100).** `enable-key-shim`
  (alias `beta-enable-keyshim`) turns it on; without it `cwv_host_console_key()`
  returns immediately.  Games with irregular input are served by a mod instead
  of a wrong mapping.
- **localStorage follows the data folder (100).** New
  `cwv_platform_storage_dir()` / `cwv_platform_set_storage_dir()`; it defaults
  to the app root and Vita points it at `ux0:data/CWebView/<TITLEID>`, the same
  folder as `settings.cfg`, because `app0:` is read-only and page data could
  never persist there.
- **`mods/` added** with `console-input-bridge.js`: a self-contained ModKit
  bridge that remaps console buttons onto a game's real controls
  (`CwvConsoleKeys.bind/target/tap/map`), uses only APIs the engine implements,
  and never touches the game's own files.  `mods/README.md` explains when to use
  the cwv-arg shim and when to write a mod.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Event listeners, console key mapping, localStorage

Goal: get modded Lost in Firefly Forest running without touching the game, by
shimming console input onto its existing keyboard controls.

- **addEventListener takes any event type (99).** The listener table now stores
  the type per entry and `VW_MAX_LISTENERS` doubled to 128.  `click` still works
  exactly as before; `keydown`, `keyup`, `keypress`, `pointer*`, `mouse*`,
  `touch*` and custom mod events are all deliverable.  `removeEventListener`
  matches the type as well as the node.
- **Window/document scope.** `window.addEventListener`, `window.removeEventListener`
  and `window.dispatchEvent` exist, plus `addEventListener`/`dispatchEvent` as
  bare globals.  `dispatchEvent` reads `type`/`key`/`code`/`keyCode`/`clientX`/
  `clientY` off any object and returns a boolean like a browser.
- **Event constructors.** `Event`, `KeyboardEvent` and `CustomEvent` exist on
  `window` and as globals, copying `key`, `code`, `keyCode`, `detail`, `bubbles`
  and `cancelable` from the options object.  `preventDefault()` and
  `stopPropagation()` are present on every event.
- **Universal console key map (99).** `cwv_js_dispatch_console_key()` maps one
  shared table for every port: DPAD -> Arrow keys, A -> Enter, B -> Escape,
  X/Y -> x/y, L/R -> q/e, START -> Enter, SELECT -> Tab, +- -> +/-, 1/2 -> 1/2.
  A game with keyboard controls therefore works unmodified, and the ModKit shim
  can dispatch the same keys from JS.
- Ports wired: Wii (WPAD + Classic Controller edges) and Wii U (SDL GamePad
  buttons, X/Y ids added).  Pointer events are dispatched from the shared
  backend, so every port raises pointerdown/up, mousedown/up and touchstart/end.
- **localStorage (99).** `getItem`/`setItem`/`removeItem`/`clear`/`key`/`length`
  backed by `cwv_storage.txt` in `cwv_platform_path_root()`; values are
  percent-escaped so any character survives.  A read-only root (Vita app0:)
  degrades to session-only storage instead of failing.
- Gates: 33 green, `FAILURES=0`; the canvas smoke page asserts key/custom event
  delivery, dispatchEvent's return value and a localStorage round-trip.

## 2026-11-22 - requestAnimationFrame and performance.now

Game viability pass (Lost in Firefly Forest question): a canvas game cannot run
without a frame callback, and the engine had none.

- **requestAnimationFrame / cancelAnimationFrame (97).** Up to 8 callbacks,
  fired once per rendered frame from `js_tick()` with the frame timestamp in
  milliseconds.  The slot is cleared BEFORE the call, so the standard
  self-re-registering game loop gets a fresh slot and is never called twice in
  one frame.  Throwing callbacks are logged to the console and do not stop the
  loop.
- **performance.now()** returns the same monotonic clock, with
  `performance.timeOrigin` = 0, and `devicePixelRatio` (1) exists on `window`
  and as a bare global.
- Two stack-discipline bugs were caught by the gates before shipping: the
  `performance` object assignment popped `window` off the stack (fatal duktape
  abort), and the bare `devicePixelRatio` global was missing.
- Still missing for a real game: `localStorage`, `AudioContext`, and event
  listeners other than "click" (keydown/keyup/touch/pointer).  `addEventListener`
  rejects every other event name today.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - DOMMatrix and Navigator parity

- **DOMMatrix (96).** `getTransform()` now returns a real matrix object instead
  of a bare `{a..f}` literal: `a..f`, the `m11..m44` aliases, `is2D`,
  `isIdentity`, `toString()` ("matrix(a, b, c, d, e, f)") and the mutating
  methods `multiply`, `translate`, `scale`, `rotate`, `invert`,
  `transformPoint`.  `setTransform()` accepts a DOMMatrix, a matrix-like object
  or a 6-element array, and `new DOMMatrix([a..f])` / `new DOMMatrix({a..f})`
  are available on `window` and as a bare global.  Post-multiplication follows
  Chrome exactly: `new DOMMatrix([2,0,0,2,10,20]).translate(5,5)` gives
  e=20, f=30.
- **Navigator (96).** Beyond `platform`/`userAgent`: `appCodeName`, `appName`,
  `appVersion`, `product`, `vendor`, `vendorSub`, `language`/`languages`,
  `onLine`, `cookieEnabled`, `webdriver`, `doNotTrack`, `hardwareConcurrency`
  (1 - there is no Worker implementation to spread over more cores),
  `deviceMemory` (0.25, Chrome's floor, so pages take low-memory paths),
  `maxTouchPoints` (1 on Wii U and Vita only) and `javaEnabled()` (false).
  The user agent is now a real UA-shaped string carrying the console name and
  the port's `CWV_APP_VERSION`.
- The canvas smoke page now asserts all of the above, which caught two real
  bugs while it was being written: the mutating methods wrote into the
  argument below `this`, and a negative duktape index shifted as values were
  pushed.  Both fixed before shipping.
- Path2D / OffscreenCanvas / ImageBitmap are NOT separate libraries - they are
  interfaces in the same Canvas 2D spec - so there is nothing extra to link;
  they stay planned work behind a beta key.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Last truncation warning, Windows rotation removed, canvas parity members

- CSS `css_compound_matches`: the attribute-selector buffers were still too
  small (`name[40]` and `value[64]` filled from a 128-byte `expr`).  Both are
  128 now, which clears the last `-Wformat-truncation` warning in every port.
- Windows: the rotated blit added in (91) was unreachable - a mouse reports
  x/y only, so the shared layer never requests a rotation.  Replaced with a
  plain centred pass-through and the `<math.h>` dependency removed, so the port
  no longer carries an untested software rotation path.
- Canvas 2D gained the three Chrome members that feature detection looks for:
  `getContextAttributes()`, `isContextLost()` and `drawFocusIfNeeded()`
  (no-op, as there is no focus ring to draw).
- Audit result: `Path2D`, `OffscreenCanvas`, `createImageBitmap`/`ImageBitmap`
  and `DOMMatrix` are still absent; `fill(path)`/`stroke(path)`/`clip(path)`
  accept and ignore a path argument today.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Build warning cleanup, vendor warning switch

Owner ran all three builds on his machine; this clears the noise and fixes one
real defect the warnings exposed.

- **Windows: missing `<math.h>` in the rotated blit (real bug).**  `cosf`,
  `sinf` and `sqrtf` were implicitly declared, so on the x64 ABI they were
  assumed to return `int` and called with the wrong argument convention - the
  360 degree cursor art would have been wrong or crashed on Windows.  Fixed by
  including the header.
- Wii U: split two `if (...) x = a; if (...) x = b;` clamp lines that tripped
  `-Wmisleading-indentation`, and dropped an unused pinch variable.
- Wii: diagnostics format their long fields with explicit precision
  (`%.300s`), so `-Wformat-truncation` no longer fires on argv0/entry URL.
- CSS: `css_parse_rules` working buffer 512 -> 704 bytes and the selector name
  buffer 40 -> 160 bytes; both were smaller than the values copied into them.
- JS runtime: split the remaining one-line clamp chains (filters, paint bounds,
  drawImage), removed the dead `js_canvas_text_width` wrapper and an unused
  loop variable in the PNG encoder.
- **Duktape warning switch.**  All three build scripts now honour
  `CWV_VENDOR_WARN_FLAGS` (default `-Wno-unused-but-set-variable`) for vendor
  sources only; set it to an empty string to see Duktape's own warning again.
  Windows compiles one command, so the switch is passed once there (Duktape is
  the only vendor unit).
- Wii bundle manifest report no longer claims "code-drawn arrow" when cursor art
  is about to be staged; it names the source file it will copy.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Wii U: HOME-menu recovery, real audio session handling

Owner report: the "open HOME and come back" workaround is still required, and
audio still produces nothing on Wii U.  Both trace to the AX session and stale
input latches surviving a foreground switch.

- **Focus recovery (94).** `SDL_WINDOWEVENT_FOCUS_GAINED` now flushes the stale
  event queue, clears every input latch (`finger_down`, `finger_dragging`,
  `pinch_active`, finger ids, `menu_buttons`, `s_cursor_a`) and resumes audio,
  then logs the event.  That is exactly what pressing HOME used to do by hand.
- **Audio device lifecycle (94).** The device is opened with
  `SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_SAMPLES_CHANGE` instead of
  demanding an exact match, the negotiated rate/channels are remembered, and
  `cwv_audio_platform_resume()` rebuilds the device when the old AX session is
  dead after the HOME menu (previously it just unpaused a stale handle).
- **Audio subsystem acquired at boot (94)**, not lazily on the first sound, so AX
  is initialised before the overlay can ever appear.
- `cwv_audio_platform_set_volume()` is no longer a no-op; it clamps and stores
  the level.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Built-in Exit button, persistent Wii error screen

Field report: the Wii build could only be left by powering the console off, the
Wii error screen vanished after ~10s before the message could be read, and CWMenu
would not open on Wii U (the menu hotkey is L+R+SELECT, or L+R+START depending on
Settings > Controls > Menu hotkey).

- **Built-in Exit button (93).** `CwvMenuUi` draws an "Exit app" button in the
  window's bottom-right for EVERY mode, painted independently of the CWM script,
  so a missing `cwmenu/default.cwm` can never strand the user.  Hit testing runs
  before any template test, and ports poll `cwv_menu_ui_take_exit()`:
  Wii calls `GRRLIB_Exit()` then `SYS_ResetSystem(SYS_RETURNTOMENU, 0, 0)`,
  Wii U stops audio and exits.  Cursor taps reach it on both IR ports.
- **Wii error screen stays until the page is really ready.**  The 2-second retry
  used to clear the overlay on any `cwv_host_load()` returning 0, which is also
  what a still-broken navigation returns; it now requires
  `cwv_host_status() == CWV_STATUS_READY`.  The overlay text now names the
  escape route: "HOME opens the menu - Exit app is always in it."
- Wii gate gained a stub `ogc/system.h` (SYS_RETURNTOMENU, SYS_ResetSystem).
- Gates: 33 green, `FAILURES=0`.  Cursor rotation confirmed working on hardware
  by the owner (build 91).

## 2026-11-22 - Wii U package layout, Wii bundle manifest report

- Wii U staging folder renamed from `build/wiiu/content/` to
  `build/wiiu/cwebview/`, and the WUHB is now packed INTO that folder
  (`build/wiiu/cwebview/CWebView.wuhb`) instead of sitting beside it, so the
  whole folder is the `sd:/wiiu/apps/cwebview/` package (owner request).
  Cemu SD deploy and the README paths follow the new layout.
- Wii build prints a bundle manifest report: the name, author, version,
  description and icon the Homebrew Channel will show, each with the source
  path it came from, plus an explicit MISSING line when no icon is staged.
  Cursor art is reported the same way.  Overrides live in `package.jsonc`
  (`name`, `author`, `description`, `icon`) or as `webapp/wii/icon.png`,
  `webapp/wii/cursor.png`, `assets/icon-wii.png`, `assets/cursor-wii.png`.
- Gates: 33 green, `FAILURES=0`.

## 2026-11-22 - Full-angle cursor rotation, Wii U audio rate fallback

- Cursor rotation is now continuous (owner request): `CwvCursor.rot_deg` stores
  0-360 clockwise degrees and `cwv_cursor_set_rotation()` no longer snaps to
  quadrants.  Art is drawn through a new shared hook,
  `cwv_draw_texture_scale_rot(tex, cx, cy, xs, ys, degrees)`, implemented for
  Vita (`vita2d_draw_texture_scale_rotate`), Wii U (`SDL_RenderCopyExF`), Wii
  (`GRRLIB_DrawImg` with an angle) and Windows (inverse-mapped rotated blit).
  The code-drawn fallback arrow still snaps to 90 degree steps because it is
  built from axis-aligned rects; PNG art rotates smoothly.
- Wii U audio: `SDL_OpenAudioDevice` previously demanded the exact source rate,
  so a 32 kHz CWA asset (the Wii quality profile) or any rate the AX backend
  rejects produced silence.  Playback now retries at 48 kHz and linearly
  resamples, logging both the failure and the rate it settled on.
- Cursor input for CWMenu: Wii and Wii U both forward pointer taps to
  `cwv_menu_ui_touch()` (down and up), which dispatches against the active
  template, including `CWV_MENU_CUSTOM` CWM scripts.  Verified in the port
  sources; the CWA/audio rate fallback above was the reason menu audio and
  page audio could fail on the same build.
- Gates: SDL/vita2d/GRRLIB stubs gained the rotated-draw declarations;
  `FAILURES=0` across all 33 gates.

## 2026-11-21 - Wii entry recovery + diagnostics, cursor rotation, pinch zoom

Field report: the Wii build reached the engine but the page and CWM both failed
to load (`file:///sd:/apps/cwebview/web/index.html`, backend rc=-3), the Wii U
cursor snapped to the top-left outside the viewport, and zoom was slow.

- Wii entry resolution is now self-healing: it probes `web/index.html`,
  `web/index.htm`, `index.html`, `web/Index.html` and then one level of wrapper
  directory (`<root>/<dir>/web/index.html`), which covers an SD card unpacked one
  folder too deep.  The chosen URL is logged.
- Wii boot diagnostics log argv[0], the resolved app root, the entry URL, whether
  both index spellings open, and the first twelve app-root entries.  `wii_log`
  takes one formatted message, so the lines are pre-formatted (this also fixes
  the Wii gate).
- Cursor is never drawn outside the viewport on Wii or Wii U: the outermost pixel
  ring counts as "not pointing", so the cursor hides instead of sticking to a
  corner (owner decision).
- Cursor rotation (owner request): `cwv_cursor_set_rotation()` snaps to 90 degree
  quadrants and rotates the code-drawn arrow, so a Wiimote rolled left points
  left while its position stays put.  Wii feeds it `ir.angle`, Wii U feeds
  `KPADStatus.angle`.  PNG cursor art still draws unrotated - rotated texture
  draws are the next step.
- Pinch zoom: Wii U tracks fingers by SDL finger id (a second finger no longer
  corrupts scrolling) and applies at most one zoom step per 40 ms because each
  step re-lays out the page; Vita uses the second touch report with a 5% dead
  band.  Windows keeps Ctrl+wheel.
- Finding: page taps and buttons do reach the host; page TEXT entry does not
  exist anywhere in the engine yet (no host text-input API).

## 2026-11-21 - Wii boot diagnostics, cursor viewport bounds, pinch zoom

Field reports from the console pass (86-88): the Wii build cannot find its
index page, CWM fails to load as well, the Wii U cursor parks in the top-left
corner, page text input does nothing, and zooming on Wii U is slow.

- **Wii boot diagnostics (89).** The initial-load failure now logs argv[0],
  the resolved app root, the entry URL, whether `<root>/web/index.html` and
  `<root>/index.html` exist, and the first entries of the app-root directory.
  A missing page and a missing CWM share one cause (the app root), so the
  dump names the folder the engine actually resolved instead of only the
  load return code.
- **Cursor is not drawn outside the viewport (89).** Both IR ports clamped an
  off-screen pointer to the screen edge, which parked the cursor in the
  top-left corner.  The outermost pixel ring now counts as "not pointing" and
  the cursor is hidden, as requested.
- **Two-finger pinch zoom (89).** Wii U tracks fingers by SDL finger id, so a
  second finger no longer corrupts the single-finger scroll gesture; zoom is
  applied at most once every 40 ms because each step re-lays out the page.
  Vita reads `report[1]` and applies the same ratio with a 5% dead-band.
  Windows already had Ctrl+wheel (`sources/win/main.c`), so no change there.
- **Page text input is missing engine-wide, not broken on Wii U.** There is no
  host text-input API and no per-port character path: taps and focus work, but
  typing into a page field cannot reach the document.  The Wii's software
  keyboard is wired to the URL bar only.  Tracked as the next feature.
- Cursor *rotation* is not implemented: the cursor API has no rotation concept
  and the engine has no display-rotation mode, so the request needs a
  definition of what the art should rotate against.

All gates green (`FAILURES=0`).

## 2026-11-15 - Latin-1 font coverage, code-point text, device smoke page

Requested: more glyphs in the bitmap font, and a smoke page for the 86/87
engineering. The README is David's to rewrite; nothing here touches it.

### Font

- `tools/gen_font8x8.py` now emits Latin-1 (U+00A0..U+00FF) and a small extras
  set (dashes, curly quotes, ellipsis, euro, arrows, check/cross) alongside the
  ASCII table. Glyph shape comes from `assets/font.ttf` through the same
  crop-and-rescale pipeline, so the new glyphs match the existing weight.
- The ASCII table is byte-identical to before, so no golden reference moved and
  no existing page looks different.
- The header is self-describing: `cwv_font_glyph(cp)` returns the eight rows for
  a code point and `cwv_utf8_next()` walks UTF-8. Both are used by Canvas text
  and by the Wii U fallback text path.
- Cost is about 17 KB of tables. Text drawing already paid one glyph lookup per
  cell, so there is no per-frame change.

### Text is measured in code points

- `measureText`, `fillText`, `strokeText` and the ink metric scan decode UTF-8
  before counting cells, so `é` advances one cell instead of two bytes. Before
  this, any accented string measured and aligned wrong even though the glyph now
  exists.
- Word spacing keys off U+0020 only, matching Chrome.

### Smoke page

- `test_pages/smoke_86_88.html` with `test_pages/package.jsonc` (canvas is
  opt-in, so the page set declares `beta-enable-canvas`). Covers the API
  surface, nonzero vs evenodd fill, drawImage clamping, text metrics and
  Latin-1 advance, letterSpacing, destination-out, PNG export, `@media`
  evaluation at the current viewport, and an audio construction probe.
- `desktop_test/build_smoke_page_test.sh` runs it headless and prints the
  PASS/FAIL lines, so the page cannot silently rot between device runs.

## 2026-11-12 - CWA: source MIME recording and the per-console quality ladder

User direction: ORIG should expose the MIME type of the file it preserves, even
though the transport is CWA, and the channel/quality policy should favour
quality where a platform can afford it.

### MIME chunk

- New optional `MIME` chunk in CWA v2 records the ORIGINAL source media type as
  1-128 printable ASCII bytes: `audio/wav`, `audio/mpeg`, `audio/flac`,
  `audio/ogg`, `audio/mp4`, `audio/aac`, `audio/midi`.
- The packer sniffs the format (RIFF/WAVE, `fLaC`, `OggS`, ID3/MPEG sync,
  ISO-BMFF `ftyp`) and falls back to the file extension; unknown types record
  `application/octet-stream` rather than a guess.
- The native parser exposes it through `CwvCwaInfo.mime` and
  `cwv_cwa_mime_text()`; it is metadata only and never selects a decoder.
  Pre-87 containers simply report "unrecorded".
- `cwa_pack.py info` prints the recorded type alongside rate, depth, channels,
  frame count and chunk sizes (a size-reporting bug in the same command is
  fixed).

### Channel policy

- The runtime decodes mono/stereo only, but the packer accepted 1-8 channels,
  so a 5.1 source packed cleanly and then failed to play. Sources wider than
  stereo are now downmixed at pack time with ITU-R BS.775 (L/R + 0.707 x centre
  + 0.707 x surround, LFE dropped) and the container records stereo.
- `ORIG` still holds the untouched multichannel source, so a remaster needs no
  original asset.
- A 5.1 file now packs to a stereo CWA on every profile, and the runtime channel
  limit matches what the packer can emit.

### Per-platform quality profiles

- `cwa_pack.py pack --profile <native|windows|wiiu|vita|wii>` selects the
  native tier. Depth never increases: a profile can only reduce what the source
  provides.

| Profile | Depth | Max rate | Reasoning |
|---|---|---|---|
| native | source | source | preserve exactly (default) |
| windows | up to 24-bit | 96 kHz | CPU and memory are not scarce |
| wiiu | 16-bit | 48 kHz | hardware mixer is S16, memory ample |
| vita | 16-bit | 48 kHz | hardware output is S16, card space tight |
| wii | 16-bit | 32 kHz | 88 MB RAM, slow CPU, small card |

- Downsampling uses a Lanczos-3 kernel with an anti-alias cutoff at the target
  rate; depth reduction rounds to nearest with symmetric clamping. Both happen
  at build time, so console playback stays a fixed-cost decode.
- `tools/optimize_web.sh` now packs raw audio found in the staged web content
  with the profile for the port being built (`wii`, `vita`, `wiiu`, `windows`,
  otherwise `native`), then validates every `.cwa`. An existing `.cwa` beside a
  raw source wins and is never rewritten.

### Tests

- New gate `desktop_test/build_cwa_profiles_test.sh` (26 -> 27 gates) generates
  fixtures and asserts: MIME round-trip on every profile, 6-channel downmix to
  stereo, wii = 32 kHz/16-bit, vita = 48 kHz/16-bit, windows keeps 24-bit at
  96 kHz, exact ORIG restoration, `validate --deep` acceptance, and that the
  native parser reads the MIME chunk.

### Documentation

- `docs/CWA_FORMAT.md` documents the `MIME` chunk, the downmix policy and the
  profile table, plus `info` and `--profile` in the tooling section.

## 2026-11-11 — Canvas 2D API completion, CSS at-rules, gate repair

- Completed the Canvas 2D surface against Chrome/Firefox: added `arcTo`, `roundRect`, `isPointInPath`, `isPointInStroke`, `reset()`, `createConicGradient`, `toDataURL()`/`toBlob()` (built-in PNG writer) and `ctx.canvas`, plus the missing state properties `globalCompositeOperation`, `imageSmoothingEnabled`/`Quality`, `shadowColor`/`Blur`/`OffsetX`/`OffsetY`, `filter`, `direction`, `letterSpacing`, `wordSpacing`, `fontKerning`, `fontStretch`, `fontVariantCaps` and `textRendering`.
- Fixed three real parity defects found by the audit: `fill()` used an even-odd scanline and ignored the fill rule (now nonzero by default with `fill('evenodd')` support), 9-argument `drawImage` dropped the whole draw when the source rectangle ran off the image (now clamps and scales the destination proportionally), and new contexts lacked the full default state.
- Implemented Porter-Duff and separable blend modes in the software rasteriser, alpha-weighted bilinear sampling under `imageSmoothingEnabled`, per-pixel filter chains, approximate shadow passes, and conic-gradient sampling.
- Text now reports full TextMetrics (bounding boxes and baselines) consistent with the bitmap face, honours `direction` for `start`/`end`, applies `letterSpacing`/`wordSpacing` to measurement and drawing, supports all six baselines, and condenses to `maxWidth` the way Chrome does.
- CSS: `@media` and `@supports` are evaluated at parse time (width/height/orientation features, comma-OR, `and` chains, `not`), other at-rules are skipped whole, and `@import` statements no longer leak into the following rule. Previously the prelude became a non-matching selector and the block's remaining rules leaked into the global sheet. Added `desktop_test/css_media_unit.c` as a gate.
- Gates: nine scripts still linked `cwv_js.c` without the newer audio units and failed to link; all now link `cwv_audio.c`/`cwv_cwa.c`/`cwv_wav.c`. `check_reference.sh` re-blessed because `@font-face` is no longer recorded as a rule (18 → 17 rules on the reference sheet, no layout change).
- Verification: `run_all_gates.sh` FAILURES=0 (26 gates), golden reference identical at 6813 lines, and the canvas fixtures assert the new API surface, fill rules, compositing, text alignment and PNG export.

## 2026-11-10 — Agent handoff rewrite

- Replaced the chronological, partially stale `HANDOFF.md` with a current project guide covering architecture, implementation rules, platform status, CWA v2, Canvas 2D, experimental features, known limitations, verification workflow, and the recommended next work sequence.
- Clarified intentional archive omissions and the requirement to avoid staging their deletion.

## 2026-11-10 — Native CWA v2 audio format

- Reworked CWA from a source-file wrapper into a native CW audio format, following CWI's two-representation approach: runtime-native `SAMP` data plus an `ORIG` chunk that preserves the imported file exactly (raw or DEFLATE-compressed). Added `AUDI` sample metadata and retained v1 read/unpack compatibility.
- Added a compact lossless integer PCM codec with per-channel fixed predictors (orders 0–4), zigzag residuals, Rice coding, independent 4096-frame blocks, and raw-block fallback. Float32 keeps exact IEEE-754 bits in raw blocks. The shared C decoder expands v2 directly to the S16 format used by current platform output.
- Reworked `tools/cwa_pack.py` to convert WAV PCM/float internally and use optional FFmpeg only at build time for MP3, M4A/MP4 audio, AAC, Ogg/Vorbis, Opus, and FLAC imports. Original bytes remain exactly recoverable. Lossy compressed imports default to S16 (current backend output depth); FLAC defaults to S32. MIDI remains unsupported pending a synthesizer/instrument-bank design.
- Added an optional CPython C extension (`tools/cwa_codec_native.c`, `tools/setup_cwa.py`) to accelerate packing; the pure-Python reference encoder remains available. Added native/Python encoder parity tests, C decoder tests across 8/16/24/32-bit and float32, multi-block sine coverage, audio-manager integration coverage, v1 compatibility tests, and updated the hardware smoke asset to CWA v2.
- Validation: WAV, CWA v1/v2, native codec, audio-manager, exact Ogg unpack, and FFmpeg import/unpack fixtures for MP3, M4A, AAC, Ogg/Vorbis, Opus, and FLAC pass; `git diff --check` passes. A representative 82-second, 593 KiB Ogg asset packs to about 4.1 MiB at S16 native playback precision; this is an intentional lossless-decoded-sample tradeoff versus retaining a compressed lossy source stream. Physical Vita/Windows/Wii U playback and target SDK builds remain unverified; Wii output is still stubbed.

Older entries (before the 2026-10-31 release) are in
`docs/CHANGELOG-ARCHIVE-2026-10.md`.
