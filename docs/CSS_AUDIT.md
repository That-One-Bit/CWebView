# CSS property audit

This audit covers every declaration name registered in `sources/shared/sources/web/css/cwv_css.c` (the actual accepted-key registry), checked against the shared layout and paint consumers. Unsupported CSS names are ignored; this file does not claim full Chromium compatibility.

## Selector status

The CSS rule engine and JavaScript `querySelector`, `querySelectorAll`,
`Element.matches()`, and `Element.closest()` share a tree-aware selector
matcher. Supported forms include:

- Type, universal, ID, class, and compound selectors (`button.primary#save`).
- Descendant, child (`>`), adjacent-sibling (`+`), and general-sibling (`~`) combinators.
- Comma-separated selector lists.
- `:first-child`, `:last-child`, `:only-child`, `:nth-child(an+b)`,
  `:nth-last-child(an+b)`, `:first-of-type`, `:last-of-type`,
  `:nth-of-type(an+b)`, and `:nth-last-of-type(an+b)`.
- `:root`, `:empty`, `:disabled`, `:enabled`, `:checked` (currently maps
  to the renderer's selected-option state), `:link`, and `:any-link`.
- Compound and comma-separated selector-list alternatives in `:not()`, `:is()`,
  and `:where()`, including descendant and child combinators within arguments.
- Attribute selectors on retained attributes: presence, exact, whitespace-token,
  language-prefix, prefix, suffix, and substring operators. ID and class use
  their dedicated node fields; `disabled` has a dedicated state check.
- `:active` remains the VCM press-state pseudo-class.

Selectors are bounded to 16 compounds and 256 characters per stored rule.
Attribute matching is limited to fields the current DOM node stores; this is
not a general arbitrary-attribute DOM. Complex selector-list parsing inside
pseudo-class arguments, pseudo-elements, namespace selectors, and the full
CSS Selectors Level 4 grammar are not implemented. Structural selectors that
need following siblings are evaluated after the HTML tree is complete.

## Property status

| Property or group | Status | Behavior and limits |
|---|---|---|
| `color` | Implemented | Parses the renderer's supported named/hex/rgb colors; inherited text color is propagated. Full CSS Color 4 syntax is not supported. |
| `cursor` | Implemented subset | Common keywords and a single `url()` cursor with optional hotspot; platform ports determine which native cursor forms can be shown. |
| `background`, `background-color`, `background-image` | Implemented subset | Solid color plus one `url()` image. Gradients, multiple layers, and full shorthand grammar are unsupported. |
| `background-repeat` | Implemented subset | `repeat`, `no-repeat`, `repeat-x`, `repeat-y`; `space` and `round` still fall back to repeat and are not equivalent to Chrome. |
| `background-position` | Implemented subset | One/two simple keyword, percentage, or length values; edge-offset syntax and `calc()` are unsupported. |
| `background-size` | Implemented subset | `cover`, `contain`, one/two dimensions, and percentages; full intrinsic sizing rules are simplified. |
| `background-attachment` | Implemented subset | `scroll` and `fixed`; fixed layers are viewport-anchored and clipped to the element. Scroll-container edge cases may differ. |
| `background-origin`, `background-clip` | Implemented | Border/padding/content box choices are distinct and affect solid-color painting and image placement/clipping. |
| `position`, `top`, `right`, `bottom`, `left` | Implemented subset | Static, relative, absolute, fixed; inset percentages use the viewport as the containing-block approximation. `sticky` currently paints as relative, not browser sticky positioning. |
| `width`, `height`, `min-width`, `max-width`, `box-sizing` | Implemented subset | The default is CSS `content-box`; `border-box` is opt-in. Width percentages resolve against the available block width; height/min/max percentage resolution is approximated against viewport dimensions. `auto`/intrinsic sizing differs from full CSS. |
| `margin`, `margin-*`, `padding`, `padding-*` | Implemented subset | Shorthand ordering and pixel/relative lengths are supported. Percentages are resolved using viewport width as an approximation rather than each actual containing block's content width. Auto margins and margin collapsing are not implemented. |
| `border`, `border-width`, `border-style`, `border-color` | Implemented subset | Solid/dashed/dotted/double are represented; groove/ridge/inset/outset approximate to solid. Per-side borders and full shorthand grammar are not implemented. |
| `font-size`, `font-family`, `font-weight` | Implemented subset | Font size and loaded/fallback font selection work. Weight is binary regular/bold, not a full 100–900 family. Browser font metrics can differ by platform. |
| `text-align` | Implemented subset | Left/start, center, and right/end in the renderer's LTR layout; `justify` and full RTL direction handling are unsupported. |
| `text-decoration`, `text-transform`, `letter-spacing`, `word-spacing`, `line-height` | Implemented subset | Basic underline/overline/line-through, ASCII case transforms, spacing, and line-height multiplier. Decoration geometry and non-ASCII text transforms are approximate. |
| `white-space` | Implemented subset | `normal`, `nowrap`, `pre`, `pre-wrap`, and `pre-line` have distinct handling. Whitespace normalization is ASCII-oriented; full Unicode/CSS line breaking is not implemented. |
| `display` | Implemented subset | `none`, `block`, `inline`, and `inline-block`; flex/grid/table layout modes are not implemented. Unknown values do not create browser-equivalent layout. |
| `overflow`, `overflow-x`, `overflow-y` | Implemented subset | Hidden/scroll/auto/visible policy and renderer scroll regions are supported with platform clipping differences. Not every nested overflow combination matches Chrome. |
| `opacity` | Implemented subset | Node/ancestor opacity multiplies into the renderer's software color path; it is not a full isolated stacking-context compositor. |
| `visibility` | Implemented subset | `hidden` and `collapse` hide paint/hit tests while retaining layout; `inherit` preserves the copied parent state. |
| `list-style`, `list-style-type` | Implemented subset | Disc, circle, square, decimal, none; image/custom marker types and full list marker positioning are unsupported. |
| `object-fit` | Implemented subset | `fill`, `contain`, `cover` for image elements. `object-position` is not registered. |
| `image-rendering` | Implemented subset | `pixelated`/`crisp-edges` use nearest sampling; `auto` uses the port's normal filtering. |
| `z-index` | Implemented subset | Stable paint sorting by numeric z-index; full CSS stacking contexts and positioned-element rules are not modeled. |

## Changes in this audit

- Background layer fields were previously parsed but never consumed by the painter. The painter now applies repeat mode, image position and size, fixed attachment, origin, and clipping for a single image layer.
- `background-origin` previously called the `background-clip` handler and had no independent state. It now has its own handler and field.
- One-value `background-position: top` / `bottom` now positions the vertical axis and centers horizontally; other single values center vertically.
- Inset percentage values (`top`/`right`/`bottom`/`left`) now resolve against the relevant viewport axis rather than being treated as raw pixels.
- `text-align: right` / `end` now has a distinct right-aligned paint path instead of falling through to left alignment.
- `white-space: pre-wrap` and `pre-line` no longer collapse into `pre`; they wrap and normalize/preserve whitespace according to their supported semantics.
- Shorthand margin/padding percentages and longhand margin/padding/height/min/max lengths now use viewport-axis approximations instead of interpreting a percentage's numeric part as pixels. `box-sizing` now defaults to CSS `content-box`, with `border-box` as an explicit opt-in. This is still a known approximation for nested containing blocks, not exact CSS percentage resolution.

## At-rules (86)

`@media` and `@supports` are evaluated while the sheet is parsed; before this change the prelude text became a selector that never matched and inner rules leaked into the global sheet.

- `@media` supports comma-separated alternatives, `and` chains, `screen`/`all`/`only` (and rejects `print` and other media types), and the features `min-width`, `max-width`, `min-height`, `max-height`, `width`, `height` and `orientation`, in `px` or `em`/`rem` (16px per em). Unknown features evaluate false, as in a browser.
- `@supports` is a property-level test: `(prop: value)` is true when `prop` is in the property registry, with `not` inversion. Value-level support (for example `display: grid`) is therefore reported as supported because `display` is registered, even though the value is not honoured.
- `@font-face`, `@keyframes`, `@page` and unknown at-rules are skipped as a whole block, and `@import` statements are consumed through their semicolon.

## Explicitly not claimed as supported

Flexbox, CSS Grid, sticky scroll positioning, gradients, multiple background layers, `calc()`, custom properties/variables, transforms, pseudo-elements, full font-weight ranges, `text-align: justify`, logical margin/padding properties, per-side borders, and full browser line-breaking/Unicode shaping are outside the registered property subset or remain incomplete. They should not be described as Chrome-compatible features.


## Attribute selector storage

Rendered generic HTML elements and dedicated full-parse nodes for `input` and `img` retain up to 12 attributes (24-character names and 64-character values each). The selector matcher supports presence, exact, whitespace-token, language-prefix, prefix, suffix, and substring operators. This is intentionally bounded for console memory use; attributes beyond the storage cap may not participate in attribute matching. `html` and `body` currently act as style/layout context nodes rather than entries in the rendered node collection, so they are not queryable through this renderer snapshot. SVG full-parse shapes retain their attributes for node-level inspection, but SVG CSS rule matching remains a separate limitation. Shadow DOM and custom-element shadow trees are not implemented by this attribute snapshot.


## Selector correctness and performance audit (2026-11-05)

- Fixed reverse structural indexing: `:last-child`, `:nth-last-child()`, and
  `:nth-last-of-type()` now scan the complete sibling run after parsing, rather
  than counting only siblings before the candidate. Regression coverage checks
  the second-to-last child and second-to-last element of its type.
- The selector engine remains intentionally bounded by `VW_MAX_NODES` (512),
  `VW_MAX_RULES` (256), 512-byte working selector buffers, and 16 selector
  compounds. Those caps bound worst-case work but do not make every selector
  operation constant-time.
- Rule application currently tests rules against nodes during parse, then runs
  a second node-by-rule pass for deferred selectors. The dominant avoidable
  cost for large stylesheets is repeated selector tokenization and matching;
  `:has()` additionally walks descendant/sibling ranges for each candidate.
  Structural pseudo-classes repeatedly recover parent/sibling relationships
  from the flattened node array, so deep or wide trees cost more.
- A host `-O2 -pg` profile of the existing JavaScript integration fixture was
  too short to accumulate a 0.01-second sample. It recorded 1,336 calls to
  `css_sibling_index`, 1,189 to `css_compound_matches`, and 771 to
  `selector_matches_node`; these are call counts for that small fixture, not
  timing claims or a representative page benchmark. A meaningful performance
  comparison still needs a larger repeatable HTML/CSS workload and target-device
  measurements, especially on Vita and Wii.
- Memory is a more immediate console concern: on the host compiler,
  `sizeof(CwvNode)` is 9,824 bytes and `sizeof(CwvRenderer)` is 5,693,656 bytes.
  The 12-entry attribute snapshot contributes 1,056 bytes per node (about
  540 KiB across the 512-node array). This is a fixed worst-case allocation,
  not per-page live usage. Consider a compact attribute arena or smaller
  bounded records before increasing the node or attribute caps.
- No speculative selector cache was added: rule/DOM mutation and the parser's
  stack-local candidate nodes need an explicit invalidation/lifetime design.
  The safe next optimization is to parse/cache immutable selector metadata at
  stylesheet ingestion, then invalidate only when stylesheets change.

Audit conclusion: selector correctness is suitable for the current bounded
renderer subset after the reverse-index fix. This is not a claim of complete
CSS Selectors Level 4 or browser-equivalent CSS. The current profile is too
small to justify a timing-based optimization; prioritize compact node storage
and cached selector parsing when a repeatable device benchmark is available.
