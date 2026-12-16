# Painting Plan

This document is the working plan for making hound's paint layer visibly useful.
The layout engine is growing, but paint is still close to "rectangles + glyphs".
The goal is not a large renderer framework — it is a set of small, composable
painting functions that make real HTML+CSS pages look progressively more correct.

See [roadmap.md](roadmap.md) for the full feature backlog. When a missing
feature is discovered while working on paint, add it there.

## Current State

`src/render/document_view.cpp` currently does:

- fill the viewport, propagating `html`/`body` backgrounds to the canvas;
- walk the styled box tree;
- paint `background-color` over each box's border box;
- paint per-side border widths/colors with `solid`, `dashed`, `dotted`, and
  `double` styles;
- paint inline backgrounds/borders and baseline-relative underlines/strikethrough
  over continuous groups of runs, then glyph runs;
- paint `<hr>` from its border/margin styling;
- paint list markers (`disc`, `circle`, `square`, decimal) as inline runs;
- hit-test links from line-box run rectangles.

Known paint gaps:

- `border-radius` is not implemented.
- Inline box geometry is still approximated from line-box run rectangles rather
  than full inline layout.
- Pseudo-class link states (`:hover`, `:visited`) are deferred with selector work.
- No `<img>`, background images, gradients, shadows, opacity, or overflow clip.
- No stacking contexts or z-index.
- Paint geometry and link hit-testing are duplicated in separate walks.

## Principles

- Keep paint font-agnostic: layout owns geometry, `FontContext` owns fonts.
- One coordinate convention: all boxes/line boxes are in document space; the
  painter applies scroll and content offset exactly once.
- No giant renderer class. Prefer short functions: `paint_background`,
  `paint_border_side`, `paint_inline_decorations`, `paint_text_runs`, etc.
- Do not add system dependencies. If images need a decoder, prefer a vendored
  header-only decoder or SDL's existing surface API over libpng/jpeg system deps.
- Every feature lands with a small local fixture and a roadmap update.

---

## Phase 0 — Paint Foundation (no visual change)

Goal: make paint code easy to extend without regressions.

- Introduce `render::PaintContext` holding platform, fonts, scroll offset,
  content origin, clip stack, and image cache.
- Centralize document→screen coordinate conversion in one helper.
- Make clipping explicit: clip to content area, and add a small clip-stack API
  for future `overflow: hidden`.
- Define and document paint order:
  1. canvas/root background;
  2. block backgrounds and borders;
  3. floats;
  4. inline decorations and text runs;
  5. in-flow block children;
  6. positioned/stacked content (later).
- Add a debug paint mode that can visualize margin/padding/border boxes and line
  boxes. This will make layout fixes much easier to verify.

**Acceptance:** existing fixtures render identically; DDG/GitHub smoke tests do
not regress.

**Status:** done in `fbbbae5`.

---

## Phase 1 — Box Decorations

Goal: make backgrounds and borders match the box model users can already see in
layout.

- Paint backgrounds over the border box by default (with `background-clip`
  deferred but designed for).
- Propagate `html`/`body` backgrounds to the canvas.
- Parse and paint per-side border widths/colors (`border-top-width`, etc.).
- Add basic border styles: `solid`, `dashed`, `dotted`, `double`.
- Improve `<hr>` using border/margin styling instead of a hard-coded line.
- Paint list markers (`disc`, `circle`, `square`, decimal) instead of the
  temporary `- ` text marker.

**Acceptance:** a local fixture with colored boxes, per-side borders, list
markers, and `<hr>` renders as expected.

**Status:** implemented. Verified with a clean build, a CSS/layout assertion
harness for per-side widths/styles/colors, markers and `<hr>`, and app smoke
tests with the local fixture (normal and debug overlays).

---

## Phase 2 — Inline Paint & Text Decorations

Goal: make links, spans, and styled text look intentional.

- Expose font ascent/descent/baseline from `text::Font`.
- Store enough per-run vertical metrics to draw baseline-relative decorations.
- Draw `text-decoration: underline` and `line-through` with thickness based on
  font size, not line-box height.
- Handle decoration inheritance/cancellation (e.g. `text-decoration: none` on
  a child link).
- Paint inline backgrounds/borders using run rectangles, with continuous
  backgrounds across multi-word spans/links.
- Add link states once selectors are available: `:link`, `:visited`, `:hover`.

**Acceptance:** multi-word links and nested styled spans look continuous; the
bottom DDG text stays aligned after decoration changes.

**Status:** implemented. `text::Font` exposes ascent/descent/baseline offset;
decorations are grouped across adjacent runs and drawn relative to the font
baseline. Link states remain deferred until pseudo-class selectors exist.
Verified with a clean build, an inline/style assertion harness, and app smoke
tests with a local fixture (normal and debug overlays).

---

## Phase 3 — Replaced Content & Images

Goal: render `<img>` and simple background images.

- Add an image box to the layout tree with intrinsic width/height from
  `width`/`height` attributes and CSS.
- Add an image loader/cache keyed by resolved URL; no system-wide image library.
- Paint `<img>` with basic `object-fit` (`fill`, `contain`, `cover`) later.
- Add `background-image: url(...)` with `no-repeat`/`repeat`,
  `background-position`, and `background-size` basics.
- Add `alt` text fallback when an image cannot be loaded.

**Acceptance:** a local PNG fixture renders; GitHub logos/avatars appear.

**Status:** not in the tree. This was implemented once (commit `7684a84`,
"Paint: replace content and images") but lost when history was reset to
`v0.1-proto`. The commit object may still be recoverable via
`git cherry-pick 7684a84` while it lives in the reflog — check before
re-implementing from scratch. Tracked as HORIZON.md phase E.1/E.2.

---

## Phase 4 — Visual Effects

Goal: common modern CSS visuals, still lightweight.

- `border-radius` with rasterized masks.
- `box-shadow` and `text-shadow`.
- `opacity` via a layer/compositing helper.
- Linear gradients as background images.
- `overflow: hidden`/`clip` using the clip stack from Phase 0.

**Acceptance:** simple cards/buttons with radius, shadow, and gradients look
close to a modern browser.

---

## Phase 5 — Stacking & Positioning

This depends on layout work (`position: absolute/fixed`, `z-index`).

- Add stacking contexts and paint order: negative z-index, in-flow, floats,
  inline content, positioned/z-index layers.
- Keep hit-testing in sync with paint order.

**Acceptance:** overlapping positioned boxes paint in CSS order.

---

## Immediate Next Steps

Steps 1–5 of the original list (PaintContext, baseline metrics, debug
overlay, per-side borders, border-box backgrounds) are all **done**
(phases 0–2). The current order of work:

1. Finish HORIZON.md phase A (hardening re-application, `css_engine`
   integration into the browser) — paint depends on a single CSS truth.
2. Then resume Phase 3 here (`<img>`/background images), checking first
   whether lost commit `7684a84` can be cherry-picked.

Each step should be a small commit, verified with the app smoke test and a local
HTML fixture, and should update `docs/roadmap.md` when a limitation is closed.
