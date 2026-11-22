# Mods

Per-game input mappings live here. Nothing in this folder ships inside the
engine package; a mod is loaded by the page (or by the ModKit loader) the same
way any other script is.

## Why mods instead of a built-in shim

The engine used to translate console buttons into keyboard events for every
page. That only fits games with ordinary keyboard controls: a game driven by
mouse position, gestures, or its own on-screen buttons gets nothing useful from
it, and a wrong mapping is worse than no mapping. So the shim is now opt-in
(`enable-key-shim` in `cwv-args`) and per-game behaviour belongs in a mod.

| Situation | Use |
| --- | --- |
| Game already reads keyboard keys | `enable-key-shim` in `cwv-args` |
| Game needs a different key per button | `mods/console-input-bridge.js` with `bind()` |
| Game is mouse-only or custom | A mod that dispatches pointer events / drives the game's own API |
| Game needs an on-screen button | A mod that draws it and calls `CwvConsoleKeys.tap()` |

## console-input-bridge.js

A small, self-contained bridge. It registers `CwvConsoleKeys` and listens for
the console key events the engine raises, re-dispatching them through a mapping
you control.

```html
<script src="mods/console-input-bridge.js"></script>
<script>
  // Remap to this game's actual controls
  CwvConsoleKeys
    .target(document.getElementById("game"))
    .bind({
      left:  { key: "a" },
      right: { key: "d" },
      a:     { key: " " },   // jump
      b:     { key: "Escape" }
    });

  // On-screen button: same path as a pad press
  document.getElementById("pause").addEventListener("click", function () {
    CwvConsoleKeys.tap("start");
  });
</script>
```

Notes:

- `target()` matters. Most games listen on `window` or `document`; a game that
  attaches to its canvas needs that element passed explicitly.
- The bridge only remaps keys that differ from the engine's default, so it will
  not double-fire when the mapping already matches.
- Everything it uses (`KeyboardEvent`, `window.addEventListener`,
  `dispatchEvent`) is implemented by the engine; see build 99.

## Adding a mod for a specific game

1. Create `mods/<game>-input.js`.
2. Load `console-input-bridge.js` first, then your file.
3. Bind the game's real controls, and keep the game's own files untouched.

The engine side of this contract is the console key table in
`sources/shared/sources/web/js/runtime/cwv_js.c` (`k_console_keys[]`) and
`cwv_js_dispatch_console_key()`.
