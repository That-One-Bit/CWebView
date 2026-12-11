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

## Status of the current fixture

Measured on mLIFF: 449 image calls per run, all of them surface composites,
zero texture-page blits. The room exists with 8 layers and one visible, and no
instances were found in the layer lists the runner walks, so the export never
reaches its sprite drawing. That is where the next probe goes: whether the
room's instances are created at all, before anything about blitting is worth
investigating again.

## Rules for fixes here

- Engine changes only. A game-specific patch hides the next export's problem.
- Any new large surface (WebGL, Path2D, OffscreenCanvas) goes behind a
  `cwv-arg` beta key.
- A probe that answers a recurring question stays in the engine and is
  documented here, rather than being added and removed per debugging session.
