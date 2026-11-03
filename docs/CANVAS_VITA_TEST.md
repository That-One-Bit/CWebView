# Testing the experimental Canvas 2D subset

CWebView's Canvas 2D implementation lives in the shared HTML/JavaScript renderer and is available on the Vita, Wii U, Wii, and Windows backends. It remains **opt-in** through `beta-enable-canvas`; it is not a complete browser Canvas implementation.

## Prepare the web content

1. Copy `docs/canvas_vita_smoke.html` into the packaged content directory as `web/canvas-vita-test.html` (the filename is historical; the page is cross-platform).
2. Ensure `web/package.jsonc` contains the `cwv-args` property with the value `beta-enable-canvas`. Merge the property into the existing JSON object rather than replacing other metadata:

   ```json
   {
     "cwv-args": "beta-enable-canvas"
   }
   ```

3. Build and install the platform package with this page as its entry page, or open the page from CWebView's Files browser.
4. Check the platform's `CWV.log` for `cwv-args: beta-enable-canvas enabled`.

The runtime checks `<app-dir>/package.jsonc` and `<app-dir>/web/package.jsonc` first, then falls back to the legacy `.json` filenames. The `.jsonc` file is kept strict-JSON formatted so ordinary JSON parsers remain compatible. The test page and manifest should be inside the packaged `web/` directory for the usual application layout. Canvas access remains disabled if the manifest flag is absent or invalid.

## What the page tests

The first canvas tests colored rectangles, alpha compositing, clearing, transformed rectangle outlines/clears, path preservation across rectangle methods, path filling, `rect()` and saved-state restoration, quadratic and cubic Bézier curves, circular and elliptical arcs, context identity, affine transforms (including transform restoration to identity), and dashed strokes (including `setLineDash()`/`getLineDash()`), line caps (`butt`, `square`, `round`), and joins (`miter`, `bevel`, `round`) with miter-limit fallback. The smoke page visually adds a rotated orange square, dashed white line, cap/join samples, and a clipped patch. The desktop fixture additionally checks nested clip intersections, both fill rules, clipped clearing, and resize reset. The second canvas is intentionally placed after a tall spacer and redraws continuously. Scroll through it and check that:

- the canvas follows its normal document position rather than sticking to the screen;
- partial visibility at the viewport edges does not produce jumps or obvious drawing outside the canvas;
- drawing remains intact when scrolling away and back;
- repeated redraws continue after the canvas is scrolled into view;
- the page remains responsive and does not flicker or crash.

This visual test cannot prove pixel-perfect browser parity. Please record the platform, whether the canvas was partially clipped at the viewport edge, whether the moving bar continued, and any relevant log entries.

## Current implementation and limits

Implemented context methods: `getContext("2d")`, `fillRect()`, `strokeRect()`, `clearRect()`, `beginPath()`, `moveTo()`, `lineTo()`, `closePath()`, `rect()`, `clip()`, `save()`, `restore()`, `quadraticCurveTo()`, `bezierCurveTo()`, `arc()`, `ellipse()`, `fill()`, `stroke()`, `translate()`, `rotate()`, `scale()`, `transform()`, `setTransform()`, `resetTransform()`, `getTransform()`, `setLineDash()`, `getLineDash()`, `createLinearGradient()`, `createRadialGradient()`, `drawImage()`, `fillText()`, `strokeText()`, and `measureText()`. Gradient objects expose `addColorStop()`.

Implemented context properties: `fillStyle`, `strokeStyle`, `lineWidth`, `lineCap`, `lineJoin`, `miterLimit`, `globalAlpha`, `lineDashOffset`, `font`, `textAlign`, and `textBaseline`. `save()`/`restore()` preserve the implemented transform, dash, cap/join, style, and clipping state, including nested save/restore calls. Affine transforms are applied when path points are recorded and to `fillRect()`, `strokeRect()`, and `clearRect()`; the latter two use temporary paths and do not modify the caller's current path. Dashed strokes support bounded patterns and offsets. Butt, square, and round caps are supported; bevel, round, and miter joins are supported with a miter-limit fallback. `clip()` builds an immutable per-pixel mask, intersects it with the current clip, supports the `nonzero` and `evenodd` fill rules, and applies it to drawing and clearing. Ellipses and curves are flattened into bounded line segments. Assigning the canvas `width` or `height` resets its bitmap, supported context properties, transform, dash pattern, and saved-state stack. Canvas backing dimensions are bounded to 1024 × 768.

The current path implementation uses bounded line-segment approximations for curves and ellipses and software rasterization. Linear and radial gradients are supported for fills and strokes. `drawImage()` accepts `<img>` elements and other canvases, supports the 3-, 5-, and 9-argument forms, and samples nearest-neighbor. Texture readback is provided by each platform backend; it has not yet been validated on physical hardware for every image format. Text is rasterized with the bundled 8×8 ASCII bitmap face; integer scale steps are supported, but font families, kerning, full Unicode shaping, browser-accurate metrics, and `maxWidth` are not. Patterns, pixel reads/writes, compositing modes, full browser compositing semantics, and WebGL are not yet implemented. Alpha is composited into the software backing store using CWV's current pixel-compositing approach; it is not a complete implementation of browser compositing semantics.

## Platform implementation notes

The DOM, JavaScript API, path rasterizer, and RGBA backing store are shared. Platform backends provide `cwv_tex_load_rgba_buffer()` for texture upload:

- Vita: Vita2D texture upload with padded texture width.
- Wii U: SDL RGBA texture upload.
- Wii: RGBA8 texture conversion for GX/GRRLIB.
- Windows: software texture buffer used by the GDI framebuffer renderer; readback copies its RGBA buffer.

`drawImage()` uses a matching readback seam: Vita copies the Vita2D texture's RGBA data, Wii converts GX's tiled RGBA8 blocks, Wii U retains a CPU-side RGBA shadow when an image texture is decoded from an SDL surface/CWI buffer, and Windows copies its software RGBA texture. The Wii U shadow table is bounded to 32 image textures and 32 MiB total (16 MiB per image, 4 megapixels); a texture can still display if the shadow budget is full, but Canvas readback then fails for that source. Canvas `drawImage()` also limits a source texture to 4 megapixels to bound temporary readback memory. These paths require native-device testing; in particular, Wii GX tile layout and Vita texture row stride should be verified with actual image elements.

Having an upload implementation does not replace physical-device validation. The desktop Canvas regression gate exercises the shared JavaScript-to-RGBA backing store; it does not test the Vita2D, SDL, GX, or Windows display paths. In particular, the scroll/redraw test should be run on each physical console where possible.

## Automated regression test

Run `bash desktop_test/build_canvas2d_test.sh`. It runs the Canvas fixture against both supported manifest fixture layouts and checks selected pixels in the shared backing store. Platform-specific builds are separate and require the corresponding toolchains.


## Performance note

Canvas remains opt-in with `beta-enable-canvas`. Dirty frames now update the existing texture rather than destroy/recreate it each frame. The current path still uploads the full canvas backing bitmap when any drawing command marks it dirty; partial dirty-rectangle uploads are not yet implemented. Compare animation smoothness and memory stability on target hardware before release.
