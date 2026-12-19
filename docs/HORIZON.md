# Hound Horizon — Gap Analysis & Road to a Real Browser Engine

**Purpose:** the single reference document for "how far are we from Gecko, and
what stands in the way." Any agent or contributor should read this first to
keep sight of the horizon. It is a living document: update phase statuses as
work lands, and link new plans back here.

**Companion docs:** [FIXES.md](FIXES.md) logs notable bug fixes (what/where/why)
— read the relevant entry before touching a fixed area. [PROTOCOL.md](PROTOCOL.md)
defines module-boundary targets; [roadmap.md](roadmap.md) the feature backlog;
[painting-plan.md](painting-plan.md) the paint-layer plan.

**Last reviewed:** 2026-12-18 (after overflow clipping, fixed-position viewport
containment, and top-bar offset fixes, on top of tag `v0.1-proto`).

---

## 1. Scale check

Hound is ~12,000 LOC (`src/` ≈ 8.7k + `css_engine/` ≈ 3.4k). Gecko is in the
*millions*. Honest framing: we are at the **foundation stage every real engine
also started from** (the "Browser Engineering" tutorial tier). The architecture
is already right — pipeline, pure layers, isolated effects — and that is the
part that is expensive to retrofit.

Rough estimate: **~20% of "renders static content pages correctly," ~5% of
"runs the modern web."**

---

## 2. State of the tree (verified at review time)

| Area | State | Module |
|---|---|---|
| Window/UI | SDL2 window, URL bar, history, status bar, themes | `platform/`, `ui/`, `browser/` |
| Networking | libcurl fetch, redirects, `about:`/`file:`/`http(s)`, external stylesheet fetch | `net/`, `url/` |
| HTML | Tokenizer → DOM: void/rawtext elements, entities, UTF-8, comments | `html/` |
| DOM | Node tree, parent pointers, attributes — standalone lib (`hound_dom`) | `dom/` |
| CSS (legacy, transitional DTO only) | Selectors, specificity + rightmost-keyword index, cascade, ~40 properties, flex props, floats | `css/simple_css.cpp` |
| CSS (new, wired, source of truth) | Spec-ordered tokenizer/parser, style resolver (cascade, inheritance, shorthands, UA defaults, `@media`), rightmost-key selector index; `layout::build` bridges it into layout DTOs | `css_engine/` |
| Layout | Block/inline/flex boxes, UA-like text rhythm, margin collapse to parent margin edges, line boxes with word-wrap and per-run height, block edge geometry (`margin`/`padding`/`border`), flexbox, floats (position only), percent sizes, overflow clipping (hidden/clip/scroll/alpha paint clip; scrollbars deferred) | `layout/` |
| Text | FreeType via fontconfig, weight matching, CSS font-size scaling, baseline metrics, alpha-blended runs, bitmap fallback | `text/` |
| Paint | Phases 0–2: `PaintContext`, debug overlays, per-side borders, bg propagation, list markers, `<hr>`, continuous inline decorations | `render/` |

### Known gaps in the tree itself

- **Lost in the `v0.1-proto` revert** (recoverable via `git cherry-pick` from
  reflog while the objects live): all `std::bad_alloc` hardening (fetch/image/
  file/URL caps, `operator new` guard, terminate handler) and the Phase-3
  image commit `7684a84`.
- **Two CSS engines coexist.** `css_engine/` is built and tested but the
  browser still runs `src/css/simple_css`. Retiring the legacy engine is
  Phase A.2 and has a deadline.

---

## 3. The road ahead (phases, ordered by dependency)

Each phase ends with the browser demonstrably better. Statuses: `[ ]` todo,
`[~]` in progress, `[x]` done.

### Phase A — Consolidate & harden (no new features)
- [x] A.1 Re-apply lost hardening: fetch body cap (~10 MB), image decode cap
  (4096²), file-read caps, URL/href length caps, `operator new` guard +
  terminate handler with backtrace.
- [x] A.2 Retire `src/css/`: wire `css_engine` + resolver into `browser/` and
  `layout/`; keep rightmost-selector indexing for large sites; delete the old
  engine. One CSS truth. *(Done: `layout::build` now parses via `css_engine`,
  resolves via the resolver, and bridges to the layout DTO. The legacy engine's
  parser/matcher/`StyleIndex` are deleted; `src/css/` remains only as the
  transitional style DTO + border helpers. Resolver gained rightmost-key
  indexing, combinator-aware matching, correct inheritance, and shorthands.)*
- [~] A.3 Test infrastructure: fuzz/property tests, WPT-derived fixtures,
  `ctest` integration. *(Done: fixed `ctest` discovery — `include(CTest)` ran
  after `add_subdirectory(src)`, so `add_test` was never registered and `ctest`
  found nothing. Added two deterministic mutation/garbage fuzzers, each with a
  ctest TIMEOUT hang-backstop and `--seed`/`--iterations`/`HOUND_FUZZ_TRACE`
  controls: `test_css_fuzz` (parser+resolver, stylesheet and inline `style=""`
  paths — it caught a real tokenizer OOB read on its first run, `be6af2d`) and
  `test_layout_fuzz` (drives `layout::build` — the css_style_from_resolver
  bridge — plus `layout_boxes` geometry over a rich DOM). Soak: 250k css +
  75k layout iterations across multiple seeds, 0 failures. Remaining: WPT-
  derived fixtures, which need a decision on vendoring test data.)*
- [x] A.4 Docs audit: this document, plus updates to `architecture.md`,
  `roadmap.md`, `painting-plan.md`, `PROTOCOL.md`.

### Phase B — HTML5 parsing completeness
- [~] B.1 Tree-construction error recovery instead of the minimal parser.
  *(Done: HTML5 implied end tags / auto-closing for `li`, `p`,
  `option`/`optgroup`, `td`/`th`, `tr`, `thead`/`tbody`/`tfoot`, `dt`/`dd`,
  plus the complete void-element set — the fixes real-world HTML needs most,
  since pages routinely omit these end tags (`<li>` without `</li>` used to
  nest instead of sibling). Extracted `hound_html` as a testable library and
  added `test_html` (13 cases: nesting, void, auto-closing, raw text,
  entities, comments, malformed input). Remaining for full B.1: RCDATA for
  `title`/`textarea`, `html`/`head`/`body` insertion modes, and adoption-
  agency misnested-tag recovery.)*
- [ ] B.2 `charset`/encoding detection, `<base href>`, full entity table.

### Phase C — CSS completeness (the big one for "looks right")
- [x] C.1 UA stylesheet + real cascade in the resolver. *(UA defaults for
  block/inline/heading/list/`hr` text rhythm; two-pass `!important`, specificity,
  rightmost-key index, inheritance, shorthands. See `FIXES.md`.)*
- [~] C.2 `@media` evaluation wired into the resolver cascade with real viewport
  dimensions; `@import` fetching still deferred.
- [ ] C.3 Shorthand expansion: `border`, `margin`, `padding`, `font`,
  `background`.
- [ ] C.4 `calc()`, `var()`/custom properties, `min()/max()/clamp()`
  evaluation. (Tokenizing/parsing already exists.)
- [ ] C.5 Pseudo-class matching (`:hover/:active/:focus` need Phase G events;
  `:first-child`, `:nth-child`, `:not/:is/:where` matching) and
  `::before/::after` materialized as anonymous boxes.
- [ ] C.6 More colors (`hsl()`, later `color-mix()`), `border-radius` parsing.

### Phase D — Layout completeness
- [~] D.1 `box-sizing: border-box`; negative margins; `overflow`
  hidden/scroll/clip (+ scrollbars later). *(box-sizing done — content +
  percent widths resolve through the bridge into `resolve_content_width`;
  overflow clipping done — content (text runs + children) is clipped to the
  padding box when overflow is not Visible; background/border paint is NOT
  clipped. new `tests/test_layout.cpp` asserts overflow bridging via
  test_overflow_clip. Remaining: negative margins, scrollbar painting,
  scroll state for overflow: scroll/auto.)*
- [~] D.2 Positioning: `relative` → `absolute` → `fixed` → `sticky`, then
  `z-index`/stacking contexts (painting-plan Phase 5 depends on this).
  *(Geometry done: `relative` offsets in flow; `absolute`/`fixed` are
  out-of-flow, resolved against the nearest positioned ancestor (fixed →
  viewport), positioned by top/right/bottom/left insets, with explicit/percent/
  stretch/shrink-to-fit widths. `fixed` is viewport-relative (not
  root-relative) and offsets by the top bar height when painted. Resolver inset
  parsing fixed to accept bare numbers (`top: 0`). Unit-tested; fuzzer clean.
  `z-index` paint order landed separately (D.2b). `sticky` is implemented as
  relative offset (true sticking during scroll deferred).
  Remaining: `sticky` true sticking behavior, absolute children of flex
  containers.)*
- [~] D.3 Float text wrap-around: line boxes wrap around floated boxes with
  proper margin separation. *(Done: `flow_inline` accepts left/right float
  margin-box rect lists and computes available width per line. `layout_box`
  propagates floats to child layout calls. Test page: tests/test_pages/float.html.
  Remaining: float clear property, float containment, float clearing preceding
  block content.)*
- [~] D.4 Flex completion: `flex-wrap`, `flex-shrink`, `flex-basis`,
  `align-self`, `order`, reverse directions. *(Row-direction `flex-wrap` done —
  items break into lines that fit the container width, per-line flex-grow,
  lines stacked on the cross axis; reuses the single-line placer per line.
  Covered by `tests/test_layout.cpp`. `flex-shrink`, `flex-basis`,
  `align-self`, and `order` also landed. Remaining: reverse, column wrap,
  align-content.)*
- [ ] D.5 Tables (`table-cell` auto layout is its own mini-project).
- [ ] D.6 Grid (last — biggest layout item).

### Phase E — Images & graphics (painting-plan Phases 3–4)
- [x] E.1 `<img>`: intrinsic sizing and libpng decoding, document-relative
  src resolution, and a visible placeholder for broken images. *(Reimplemented
  from scratch; the lost `7684a84` was intentionally not restored.)*
- [ ] E.2 `background-image` with repeat/position/size basics.
- [ ] E.3 `border-radius`, `box-shadow`/`text-shadow`, `opacity`, linear
  gradients, overflow clipping.

### Phase F — Text & fonts
- [ ] F.1 Font-family fallback chain (per-glyph), `font-style: italic`
  (synthesized slant first), `letter-spacing`/`word-spacing`,
  `text-transform`, `white-space: pre/pre-wrap`, `text-align: justify`.
- [ ] F.2 HarfBuzz shaping (kerning/ligatures/complex scripts) — first *new*
  dependency; decide vendored-vs-system per project rules. Bidi and CJK line
  breaking after that.

### Phase G — Interactivity (renderer → browser)
- [ ] G.1 Event loop refactor: non-blocking fetch, input queue, repaint
  scheduling (currently blocks the UI thread).
- [ ] G.2 Event dispatch + hit-testing → `:hover/:active/:focus`, link
  navigation on click.
- [ ] G.3 Form controls: `<input>`, `<button>`, `<select>`, `<textarea>`
  (rendering + focus + submission-free state).
- [ ] G.4 JS engine: QuickJS(-ng), DOM/CSSOM bindings, event listeners,
  timers. The single largest remaining chunk after Grid.

### Phase H — Networking & security
- [ ] H.1 Cookies + cookie jar, memory/disk cache, `Content-Type` charset.
- [ ] H.2 Same-origin policy, CSP basics, mixed-content rules; resource
  limits everywhere (extends A.1).

### Phase I — Performance & correctness at scale
- [ ] I.1 Style/layout invalidation (re-layout only dirty subtrees),
  display-list retained mode (PROTOCOL §5), optional GPU backend.
- [ ] I.2 Track **WPT score** as the objective "how close to Gecko" metric —
  the only honest yardstick, and it makes Phase C/D work verifiable.

### Stretch (beyond "featherweight", keep off the critical path)
- Accessibility tree, service workers, WebSockets, HTTP/2+, multi-column,
  Shadow DOM — explicitly *not* Gecko-parity goals.

---

## 4. The one-paragraph answer

We have a working vertical slice — URL in, pixels out — with block/inline/flex
layout, real typography, and decorations, plus a spec-compliant
CSS tokenizer/parser/resolver that is the most Gecko-like component in the
tree. What separates us from Gecko is not any one algorithm but *breadth ×
completeness × interactivity*: full HTML5 tree construction, the whole CSS
feature surface, positioned layout and stacking, images, shaping, events, and
a JS engine. Phases A–C get us to "renders most non-JS content sites
convincingly," which for a featherweight engine is a very good place to be.