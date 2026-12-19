# Hound Roadmap

This document tracks the browser's current state and what remains to be built.
Goal: a lightweight, modular, Gecko-like browser engine — no quirks mode, no legacy baggage, featherweight but full-featured.

The big-picture gap analysis ("how far from Gecko, and in what order do we
close it") lives in [HORIZON.md](HORIZON.md) — read it first; phase IDs (A.1,
C.2, …) referenced below point there.
Painting work is tracked separately in [painting-plan.md](painting-plan.md).

## Architecture Principles

- Two-pass pipeline: DOM → styled box tree (pass 1) → geometry/layout (pass 2) → paint (pass 3)
- No system-wide dependencies beyond SDL2, libcurl, FreeType, fontconfig
- No GTK/Qt; SDL2 fetched/statically linked by default
- Clean module boundaries under `src/`

---

## Implemented

### Windowing & UI (`src/platform/`, `src/ui/`, `src/browser/`)
- SDL2 resizable window, accelerated renderer
- Top bar with back/forward history buttons, URL address bar (light theme)
- URL bar: copy/paste (Ctrl+C/V/X), select-all (Ctrl+A), selection via mouse drag
- Auto-prefix `https://` for domain-like input on Enter
- History back/forward stack
- Status bar at bottom (right-aligned, monospace)
- Light theme (#efefef top bar, #f0f0f0 URL input, white on focus)

### Networking (`src/net/`)
- libcurl HTTP(S) fetch with redirects, user-agent, timeout
- `about:`, `file://`, `http(s)://` URL schemes

### HTML Parser (`src/html/`)
- Minimal HTML tokenizer/parser producing DOM tree
- Void elements (`br`, `hr`, `img`, etc.)
- Raw text elements (`script`, `style`)
- HTML entity decoding (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&nbsp;`, numeric entities)
- UTF-8 text nodes
- Comment and doctype skipping

### CSS — Legacy Engine (`src/css/`, currently what the browser runs)
- Tag, class (`.foo`), id (`#bar`), combined (`div.foo#bar`) selectors
- Descendant combinators (`div p`, `.foo .bar`)
- Specificity ranking (a,b,c) + document order tie-breaking
- Stylesheet rules are indexed by rightmost selector for fast cascade on large sites
- Inline `style=""` attributes take highest priority
- Inheritance of unset properties (`color`, `font-size`, `font-weight`, `list-style-type`) from parent
- Properties: `color`, `font-size`, `font-weight`, `font-family`, `line-height`, `text-align`, `text-decoration`/`text-decoration-line` (`underline`, `line-through`, `none`), `background`/`background-color`, `border`/`border-width`/`border-color`, per-side `border-*` width/color/style shorthands with `solid`/`dashed`/`dotted`/`double`, `list-style-type`, `margin`/`margin-*`, `padding`/`padding-*`, `width`, `height`, `display` (block/inline/inline-block/flex/grid/none), flex properties (`flex-direction`, `justify-content`, `align-items`, `gap`, `flex-grow`, `flex`), `float`
- Color syntax: named colors, `#rgb`/`#rrggbb`/`#rgba`/`#rrggbbaa`, `rgb()`/`rgba()` (comma and space separated, percentages)
- Selectors: tag/class/id, combined, descendant combinators, comma-separated selector lists, universal selector `*`
- Fetches external stylesheets (`<link rel=stylesheet>`)
- `display:none` parsed but NOT honored from author stylesheets (sites hide content behind JS)
- Scheduled for deletion in HORIZON.md phase A.2

### CSS — New Engine (`src/css_engine/`, tests green, integration pending → A.2)
Strict tokenizer following CSS Syntax token consumption order (whitespace and
comments emitted as tokens; numbers scanned before delimiters so `-5px`/`.5em`
tokenize correctly; `ident(` becomes a Function token; reachable comments and
`<!--`/`-->`).
- Parser: selectors (tag/class/id/attribute, combinators incl. `>` `+` `~`,
  pseudo-class/element parsing with `:not/:is/:where/:has` args, compound
  chaining like `div.foo#bar:hover`), specificity, comma-separated lists
- Declarations: typed values (`CssValue` variant: Length, float, string,
  Color…), multi-part values (`0 auto`, `url(a) format("b")`, `Arial, serif`),
  `!important` parsed and stored, `--custom-property` idents
- At-rules parsed: `@media`, `@supports`, `@font-face`, `@keyframes`,
  `@layer`, `@property`, `@counter-style`, `@import` (collected, not fetched),
  `@charset`; unknown at-rules consumed with recovery
- Error-tolerant recovery with guaranteed progress (no infinite loops on
  malformed input)
- Resolver: cascade + inheritance over the DOM (shared `hound_dom`)
- Test suite: tokenizer, stylesheet, media query, `@font-face`, specificity,
  resolver integration — all passing

### DOM (`src/dom/`)
- Node tree with element, text, document types
- Non-owning `parent` pointers (set by parser)
- Attribute lookup (`find_attr`)

### Layout (`src/layout/`)
- Box tree: block, inline, flex, none display
- Box model: content/padding/border/margin rects
- Block stacking with sibling margin collapse
- Inline text flow: word-wrap, space breaking, text-align (left/center/right)
- Line boxes with per-span styling (color, font-size, font-weight, underline)
- Link underlines (blue default, underlined)
- Block margins/padding/borders
- Flexbox: row/column, justify-content, align-items, gap/row-gap/column-gap, flex-grow, flex shorthand
- Float: left/right (positioned at top of content area; text wrap-around NOT yet implemented)
- Percent widths/heights (percent height against auto container falls back to natural)
- `min-content` width estimation for flex items

### Text Rendering (`src/render/`, `src/text/`)
- FreeType font rendering (loaded via fontconfig)
- Font caching by (family, weight, pixel_size)
- Font-weight: regular/bold/etc. via fontconfig weight matching
- Font-size: CSS `font-size` controls rendered glyph size
- Font ascent/descent/baseline metrics for baseline-relative decorations
- UTF-8 text decoding
- Alpha-blended glyph rendering (horizontal run optimization)
- Bitmap font fallback if FreeType fails

### Painting (`src/render/`)
- Centralized `PaintContext` with document/screen conversion, clipping, and debug box/line overlays
- `html`/`body` background propagation to the canvas
- `background-color` painted over the border box
- Per-side border widths/colors/styles (`solid`, `dashed`, `dotted`, `double`)
- `<hr>` painted from UA/default border and margin styling
- List markers for `disc`, `circle`, `square`, and decimal lists
- Baseline-relative `text-decoration: underline` and `line-through`
- Continuous inline backgrounds/borders across adjacent text runs
- Explicit `text-decoration: none` cancels inherited decorations and link defaults

### Not Yet Implemented (Roadmap)

#### Layout
- [ ] Float text wrap-around (floats are positioned but inline text doesn't wrap around them)
- [ ] Negative margins
- [ ] `float: none` override
- [x] Flex `flex-wrap` (row direction — multi-line wrapping, per-line grow, lines stacked on the cross axis)
- [ ] Flex `flex-shrink`, `flex-basis`, `align-self`, `order`, reverse directions, column-direction wrap
- [ ] Flex reverse directions (`flex-direction: row-reverse`, `column-reverse`)
- [ ] Flex baseline alignment
- [ ] CSS Grid layout
- [ ] `@media` evaluation (legacy engine skips them; `css_engine` parses them — wiring is A.2/C.2)
- [ ] Tables (`<table>`, `<tr>`, `<td>`, etc.)
- [x] `position: relative` / `absolute` / `fixed` (geometry: out-of-flow, containing-block resolution against viewport for `fixed`, inset positioning; unit-tested). `fixed` is viewport-relative and offsets by the top bar height when painted. `sticky` is implemented as relative offset (true sticking during scroll deferred).
- [~] `position: sticky` (implemented as relative offset; true sticking deferred)
- [~] `float` text wrap-around (text wraps around floated boxes; unit-tested)
- [ ] `z-index` / stacking contexts (paint order — D.2b; positioned boxes currently paint in tree order)
- [~] `overflow` (clip hidden/clip/scroll/alpha paint clip done; scrollbars deferred)
- [x] `box-sizing: border-box` (content + percent widths; layout unit-tested)
- [ ] `width: auto` shrink-to-fit for non-block elements
- [ ] `height: auto` for blocks with only inline content (currently works via line boxes)

#### Text & Fonts
- [ ] Font-family fallback chain (currently takes first match only)
- [ ] Variable font axes (wdth, wght, etc.)
- [ ] `font-style: italic`
- [ ] `font-variant` (small-caps, etc.)
- [ ] `letter-spacing`, `word-spacing`
- [ ] `text-transform` (uppercase, lowercase, capitalize)
- [ ] `white-space` (pre, pre-wrap, nowrap)
- [ ] `text-align: justify`
- [ ] HarfBBuzz shaping (ligatures, kerning, complex scripts: Arabic, Indic, CJK)
- [ ] Emoji / color fonts

#### HTML / DOM
- [ ] `<img>` rendering (currently just an inline box with no image)
- [ ] `<a>` link hover states
- [ ] `<form>`, `<input>`, `<button>`, `<select>`, `<textarea>` (form controls)
- [ ] `<table>`, `<tr>`, `<td>`, `<th>`, `<thead>`, `<tbody>`
- [ ] `<video>`, `<audio>` (media)
- [ ] `<canvas>`
- [ ] `<svg>`
- [ ] `<canvas>`
- [ ] `data:` URLs
- [ ] `mailto:`, `tel:`, etc. schemes

#### CSS
- [ ] `@media` *evaluation* against the viewport (parsed by `css_engine`, applied by nobody yet — C.2)
- [ ] `@import` fetching (parsed/collected by `css_engine`; legacy engine fetches `<link>` sheets only — C.2)
- [ ] Pseudo-class *matching* (`:hover`, `:focus`, `:active`, `:nth-child`, … — parsed + specificity-counted by `css_engine`; `:hover`/`:focus`/`:active` also need events, G.2)
- [ ] Pseudo-element materialization (`::before`, `::after` — parsed; anonymous boxes not created — C.5)
- [ ] `!important` honored in the cascade (parsed + stored by `css_engine`; cascade inversion pending — C.1)
- [ ] `!default`
- [ ] Custom properties: `var()` *resolution* (idents and `var()` parse; substitution pending — C.4)
- [ ] `calc()`/`min()`/`max()`/`clamp()` evaluation (parse as functions; no math — C.4)
- [ ] `background-image`, `background-repeat`, `background-position`
- [ ] `border-radius`
- [ ] `box-shadow`, `text-shadow`
- [ ] `opacity`
- [ ] `transform`
- [ ] `transition`, `animation`
- [ ] `@keyframes` (parsed by `css_engine`; no animation engine consumes them)

#### JS Engine
- [ ] No JS engine integrated yet (QuickJS-ng candidate)
- [ ] No DOM API (no `document.getElementById`, etc.)
- [ ] No event listeners (`onclick`, etc.)
- [ ] `display:none` not honored (sites hide content behind JS)

#### Networking
- [ ] Non-blocking loading (network fetches currently block the UI thread)
- [ ] HTTP/2, HTTP/3
- [ ] WebSockets
- [ ] Service workers
- [ ] Cookies, cookie jar
- [ ] Cache (disk/memory)
- [ ] `Content-Type` charset detection (non-UTF-8 pages)

#### Accessibility
- [ ] No accessibility tree
- [ ] No screen reader support
- [ ] No high-contrast mode

#### Security
- [ ] No same-origin policy
- [ ] No CSP (Content Security Policy)
- [ ] No HSTS
- [ ] No mixed-content blocking

---

## Release Milestones

### Milestone 1: Document Browser (current)
- Resizable window, URL bar, history, light theme
- HTML parsing, DOM, CSS cascade
- Block/inline layout, flexbox, float positioning
- Font rendering with font-size/weight/size scaling
- Links, scrolling

### Milestone 2: Form Controls & Media
- `<input>`, `<button>`, `<select>`, `<textarea>`
- `<img>` rendering
- `<video>`, `<audio>` placeholders

### Milestone 3: Advanced Layout
- Float text wrap-around
- Tables
- CSS Grid
- `position: absolute/fixed`
- `z-index`

### Milestone 4: JS Engine
- QuickJS-ng integration
- DOM API
- Event handling

### Milestone 5: Networking & Security
- Cookies, cache
- Same-origin policy
- CSP

---

## How to Contribute

1. Pick an item from the roadmap
2. Implement it in a small, focused commit
3. Test against real pages (DuckDuckGo, Wikipedia, simple blogs)
4. Update this roadmap when features land