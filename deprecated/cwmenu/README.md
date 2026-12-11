# CWMenu (deprecated)

This is the native CWMenu system as it shipped up to CWebView build 117,
extracted so it can be kept as a reference rather than deleted outright.

**Status: deprecated.** The menu is being replaced by an HTML/CSS/JS page
driven through the `CWV` bridge. Nothing here is built by the main project
any more once the removal pass lands, and no new features should be added.

## What is here

| Path | What it was |
| --- | --- |
| `sources/menu/cwv_menu_ui.{c,h}` | the menu screens: main, page ops, settings, devtools, files |
| `sources/menu/cwmenu_api.{c,h}` | the CWM script runtime: windows, elements, themes, project conditionals, script linking |
| `sources/menu/native_menu_templates.{c,h}` | the built-in menu definitions |
| `scripts/default.cwm`, `scripts/extras.cwm` | the shipped menu scripts (CWMenu 4 DSL) |
| `docs/CWM_SCRIPT.md` | the full DSL reference |
| `docs/CWM_METHOD_AUDIT.md` | what the menu could do, method by method |
| `desktop_test/*.sh` | the gates that exercised it |

## What replaced it, and what did not

The HTML menu replaces the *screens*: main, page ops, settings, devtools and
files become ordinary pages calling `CWV.page.*`, `CWV.settings.*`,
`CWV.console.*` and so on. A page is easier to restyle than a DSL and gives
full control over layout and art.

Two things did **not** move into the page, on purpose:

1. **The forced exit button.** It lives in the core as
   `sources/shared/sources/core/cwv_forced_exit.{c,h}`. It draws and hit-tests
   on every port with no menu system behind it, because a hung page must never
   leave a user reaching for the power switch, and on Wii there is no OS-level
   quit at all.
2. **The `.cwm` data files as a user-facing feature.** An app that shipped its
   own `default.cwm` still loads, so existing packages keep their menus during
   the transition; new apps should ship `cwmenu/index.html` instead.

## If you are porting a menu forward

`docs/CWM_METHOD_AUDIT.md` is the useful file: it lists every capability the
native menu had. Each row maps onto a bridge call, and anything without a
counterpart is a gap in the bridge worth filing rather than a reason to revive
this code.
