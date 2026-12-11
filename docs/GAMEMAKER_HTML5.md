# Running GameMaker HTML5 exports

CWebView's canvas support exists so that a GameMaker HTML5 export runs
unmodified. mLIFF (Lost in Firefly Forest) is the current fixture and Lost Veil
is the next target; the findings below are about the export format, not about
either game, and every fix belongs in the engine so any export of this kind
benefits.

## What an export needs from the browser

| Export expects | CWebView provides |
| --- | --- |
| `<canvas>` with a 2D context | yes, behind `beta-enable-canvas` |
| `requestAnimationFrame` and a frame pump | yes |
| `XMLHttpRequest` for assets | yes, synchronous or next-tick |
| `<img>` with `onload`/`onerror` | yes, and element identity is stable |
| `Image`, `Audio`, `canvas.toDataURL` | partial (`toDataURL` yes, audio decode no) |
| WebGL (`webgl`, `experimental-webgl`, ...) | **no**, the context request returns null |
| `ctx.globalCompositeOperation` | partial |

The runner tries WebGL first, falls back to 2D when every context request
returns null, and then renders through the 2D path: surfaces are composited to
the screen with `drawImage(surface, 0, 0)` and sprites are blitted from texture
pages with `drawImage(page, ...)`.

## How to tell where an export is stuck

The engine keeps three probes for this, because a black frame has several very
different causes:

- `js_canvas_op_count()` and the per-op counters (`g_cwv_ops_rect`,
  `g_cwv_ops_image`, `g_cwv_ops_text`, `g_cwv_ops_fill`, `g_cwv_ops_clear`)
  separate "nothing is drawn" from "drawing lands elsewhere".
- `g_cwv_last_canvas_node` names the canvas the last drawing call resolved to,
  so a compositing mistake is visible immediately.
- `g_cwv_img_surface` / `g_cwv_img_page` split `drawImage` by source size:
  a surface composite is about the viewport, a texture-page blit is much wider.
  **Zero page blits means the game draws no sprites at all**, which is a
  game-state problem, not a canvas problem.

## The finding that matters for any export

Measured on the current fixture, and likely true of every export built this way:

**An instance whose sprite is missing from the sprite table draws nothing, and
says nothing.** `_Yy._Zy(sprite_index)` returning null makes the sprite draw
skip silently, so the frame is a background with no error in the console. A
black screen with live instances and no sprite blits means the sprite table is
empty, not that the draw pass is broken.

**Sprite pages and surfaces are registered through the GL object.** The surface
helpers call `_xo._3R1(...)`, and page upload calls `_xo._IQ1(...)`, where `_xo`
is the WebGL renderer. When every `getContext('webgl')` request returns null,
`_xo` stays null and those registrations cannot happen, so the 2D fallback has
nothing to blit. The fallback exists in the runner (surfaces are composited with
`drawImage`), but it is not complete on its own.

Practical consequence: an export like this needs WebGL before it will show
anything beyond its background. The 2D canvas support in CWebView is necessary
but not sufficient for it.

## What an export actually uses from WebGL

Measured with the recorder (`beta-enable-webgl`, build 123) on the current
fixture, the whole GL surface is **51 distinct methods and 5 shaders**. The
complete list, in first-use order:

```
getParameter createProgram getError createShader shaderSource compileShader
getShaderParameter attachShader linkProgram getProgramParameter useProgram
getAttribLocation getUniformLocation getExtension uniformMatrix4fv uniform1i
createTexture texImage2D texParameteri activeTexture bindTexture bufferData
bufferSubData createBuffer bindBuffer vertexAttribPointer
enableVertexAttribArray disableVertexAttribArray uniform1f uniform4fv
blendFuncSeparate clearColor clear colorMask depthFunc depthMask enable disable
scissor viewport drawArrays stencilFunc stencilMask stencilOp createFramebuffer
bindFramebuffer framebufferTexture2D createRenderbuffer bindRenderbuffer
framebufferRenderbuffer renderbufferStorage
```

That is a bounded job rather than an open-ended one: no `drawElements`, no
instancing, no extensions beyond `getExtension` being called once, and the
shader set is small enough to translate rather than compile. Anything that
reports a bigger surface than this is a different runner version and worth
measuring again with the same recorder before writing code.

Also found and fixed while measuring: a `data:` URL image was being run through
the path resolver's 1024-byte buffer, truncating the base64 payload. Embedded
texture pages fail that way, so the recorder showed an image decode error rather
than a sprite problem. `cwv_node_load_image` now passes `data:` URLs straight to
the decoder.

## Status of the current fixture

Measured on mLIFF: 449 image calls per run, all of them surface composites,
zero texture-page blits, about 3 fillRect calls per frame.

The room is `rm_Title`, which defines 2 layers and 2 instances. At runtime the
room has 8 layer slots (one visible) and **3 live instances** in `_kL._lL`, so
instantiation works: an earlier probe that read the wrong layer field suggested
otherwise and was wrong. The export is not stuck before its instances exist.

So the gap is narrower than "the game never draws": its instances are alive,
its draw pass composites a surface to the screen every frame, and no sprite is
ever blitted. The next probe belongs inside the draw pass: which instance draws
what, whether its sprite index is set, and whether the sprite draw is skipped
before reaching `drawImage`.

`instance_count` for this runner is the number of own properties of
`_kL._lL`, which is how the live count above was measured; use that rather than
guessing at layer fields.

## Rules for fixes here

- Engine changes only. A game-specific patch hides the next export's problem.
- Any new large surface (WebGL, Path2D, OffscreenCanvas) goes behind a
  `cwv-arg` beta key.
- A probe that answers a recurring question stays in the engine and is
  documented here, rather than being added and removed per debugging session.
