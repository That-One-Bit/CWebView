# The HTML menu: replacing the native CWMenu drawing with a page

Status: **proposal**, not implemented. Written 2026-12-09.

Today the in-app menu is drawn natively (`sources/shared/sources/menu/`,
`cwv_menu_ui.c` + `cwmenu_api.c`), configured by `app0:/cwmenu/default.cwm` and
driven by the pad through `CwvMenuInput`. This document proposes replacing the
*drawing and layout* with a normal HTML page, while keeping the C layer that
performs the actions.

## Why it is attractive

- Menus become ordinary pages: CSS layout, images, animation, no C rebuild for
  a new look, and no second drawing vocabulary to learn.
- One layout engine instead of two. The renderer already does CSS, focus rings,
  scrolling, pointer input and text measurement; the native menu reimplements a
  subset of that by hand.
- Custom menus (today a `.cwm` DSL) become a folder of HTML a designer can open
  in a browser.
- The menu can reuse page-side pieces that already exist: the JS console, the
  fetch path, storage, and the devtools panel.

## Why the native path must survive

This is the part I would not give up, and it is the reason the proposal is
"both", not "replace".

1. **The menu is the recovery mechanism.** If a page hangs the JS engine, the
   menu is how the user reloads, navigates away or exits. A menu implemented in
   the same JS engine that just hung cannot recover from a hang.
2. **The built-in Exit button is a safety requirement** on Wii, where there is
   no OS-level quit. It must be drawn even when `default.cwm` is missing today,
   and the same rule has to hold when the menu page is missing or broken.
3. **Boot order.** The menu must open instantly on a page that is still
   loading, or on a page whose JS context failed to initialise. The native path
   needs no JS context at all.
4. **Cost.** Booting a JS context to show a menu costs real time on Vita, and
   the menu is the one surface that must feel immediate.

So: the HTML menu is the *default*, the native menu is the *fallback*, and the
fallback is chosen automatically when the menu page fails to load or its JS
context is unavailable. `L+R+SELECT` still opens the menu; which implementation
answers depends on that check, not on a user setting.

## The bridge

The page must not be able to do anything the native menu could not. A single
namespace, installed only in menu pages, mapping onto `CwvHost` calls that
already exist:

```js
// read
CWV.menu.mode           // "main" | "pageops" | "settings" | "devtools" | "files"
CWV.menu.items          // the native menu's item list, for menus that want parity
CWV.page.url            // current URL
CWV.page.title
CWV.page.status         // "loading" | "ready" | "error"
CWV.page.canGoBack / canGoForward
CWV.page.zoom / scrollX / scrollY / contentWidth / contentHeight
CWV.settings.get(key)   // same keys default.cwm reads today
CWV.storage.get/set/remove(key)          // page storage, menu-scoped
CWV.cache.size()                          // what "clear cache" would free
CWV.console.lines() / stats()             // errors, warnings, count

// act
CWV.page.load(url)      // cwv_host_load
CWV.page.reload()       // load(current url), keeping scroll when possible
CWV.page.back() / forward()
CWV.page.scrollBy(dx, dy) / scrollTo(y) / setZoom(z)
CWV.page.focusNext() / focusPrev() / activate()
CWV.settings.set(key, value)
CWV.cache.clear()
CWV.menu.close()                          // back to the page
CWV.menu.open("settings")                 // switch section without a reload
CWV.app.exit()                            // the Exit button, same call as native
CWV.files.list(path) / CWV.files.open(path)
```

Rules for the bridge:

- Every method maps to an existing host call; if something needs a new host op,
  it is added to `cwv_host.h` first so the native menu can use it too.
- No method may change the boot path, install a page as the browser chrome, or
  reach outside `app0:/`.
- `CWV.app.exit()` and `CWV.page.load()` keep the same confirmation behaviour
  the native menu has; the bridge does not bypass it.

## Loading and trust

- Menu pages live in `app0:/cwmenu/`, entry point `index.html`. `default.cwm`
  stays supported: if `index.html` is absent, the native menu is used, which is
  also what every existing app gets without changes.
- The menu page is loaded into its own host instance, not into the page being
  browsed, so a hostile or broken page cannot reach the bridge.
- Beta key `cwv-arg beta-html-menu` while it is new, following the existing
  convention for large new surfaces.

## Development loop, and what DevTools covers

The menu is plain HTML/CSS/JS, so **yes, the standard browser DevTools workflow
applies**: open the menu page in Chrome or Firefox from the repo, use the
element inspector, the console and breakpoints, and the result is what the
engine renders because both use the same CSS subset. Two caveats worth stating
plainly:

- Console and Firefox DevTools cannot attach to the console itself. There is no
  CDP endpoint on Vita, Wii U or Wii. On device, the equivalents are the
  in-engine DevTools panel, `CWV_CONSOLE_STREAM=1` (mirrors the page console to
  stderr as lines are written) and the `CWV.console` bridge calls above.
- The engine's CSS subset is smaller than a desktop browser's. `docs/CSS_AUDIT.md`
  is the authority on what is supported; a menu that leans on flexbox gaps or
  grid will look right in Chrome and wrong on device.

A `desktop_test/` harness that loads `app0:/cwmenu/index.html` the same way the
device does keeps that gap honest, and is the cheapest way to catch it.

## Migration order

1. Bridge (`CWV.*`) over existing host calls, no UI change. Testable alone.
2. `desktop_test` harness that opens a menu page and prints bridge results.
3. A reference menu page that reproduces today's main, page-ops, settings,
   devtools and files sections one for one.
4. Auto-fallback: try the page, fall back to native on failure. Ship behind the
   beta key.
5. After a release with no regressions: make the page the default, keep the
   native menu as the documented fallback, and keep `.cwm` working.
