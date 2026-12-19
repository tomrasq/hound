# Fixes

A running log of notable bug fixes: **what** broke, **where** in the code it
lives, and **why** it happened. Newest first. Each entry names the commit, the
symptom, the root cause, the fix location, and the regression test that now
guards it.

This is a reference for "why is this line of code like this?" — when you touch
one of these areas, read the entry first so you don't reintroduce the bug.
Line numbers drift; the function name is the reliable anchor.

Conventions:
- `commit` — the short hash that landed the fix.
- `where` — `file:line (function)`, using the line at the time of the fix.
- `test` — the regression test in `src/css_engine/tests/test_parser.cpp`
  (unless noted otherwise).

---

## Float layout hardening (2026-12-19)

- **commit:** `22653a0`, `cc5a5e7`, `ad97adb`, `6904ebe`
- **symptom:** Floats on `tests/test_pages/float.html` did not match Firefox:
  text touched float borders, floated boxes overlapped the preceding `h2`,
  boxes were not top-aligned with wrapped text, right floats/indented floats
  misplaced their children, and a second float could overlap the first.
- **root cause:** Text wrapping used border boxes instead of margin boxes;
  floats started at the preceding block's border bottom instead of its margin
  bottom; floats were anchored by mutating only the float's own rects (not its
  subtree); `flow_inline` double-advanced `cur_y` after `flush_line`; new
  floats ignored existing floats.
- **where / fix:**
  - `src/layout/document_layout.cpp`: use margin-box rects for wrap-around;
    place floats at `cursor_y + max(mt, prev_margin_bottom)`; avoid overlapping
    previous floats or drop below them; shift the whole float subtree with
    `offset_subtree`; remove the duplicate `cur_y` advance and drop wrapped
    lines below float bands when needed.
  - `tests/test_layout.cpp`: `test_float_wrap_and_alignment`,
    `test_float_right_wrap`, `test_float_child_moves_with_float`,
    `test_float_stacking_and_drop`.
- **test:** `ctest` 6/6.

---

## `box-sizing: border-box` height (2026-12-19)

- **commit:** `6c9049d`
- **symptom:** On `tests/test_pages/float.html`, boxes declared `120px × 120px`
  with `box-sizing: border-box` painted taller than wide (144px tall): padding
  and border were added *on top* of the specified height.
- **root cause:** `resolve_content_width()` already subtracted padding/border
  for border-box widths, but explicit heights were assigned directly to
  `content_h`, then padding/border were added again in the derived rects.
- **where / fix:**
  - `src/layout/document_layout.cpp` (`layout_box`, `layout_flex`): for
    `box-sizing: border-box`, subtract vertical padding+border from explicit
    non-percent heights before assigning content height; clamp to 0.
  - `tests/test_layout.cpp`: `test_box_sizing_border_box_height` asserts a
    120px border-box with 10px padding + 2px border yields 96px content and
    120px border-box in both axes.
- **test:** `ctest` 6/6.

---

## Overflow clipping (hidden/clip/scroll/auto)

- **commit:** 3922a60
- **symptom:** Content painted outside its container when `overflow: hidden`/`clip`/`scroll`/`auto` was set — no clipping at all, overflow was ignored.
- **root cause:** The `Overflow` enum existed in `css_engine/types/values.h` and was parsed by the resolver, but it was never bridged to the layout DTO (`css::ComputedStyle`) and never consulted at paint time. `paint_tree` painted text runs and children unconditionally, with no clip to the padding box.
- **where / fix:**
  - `src/css/simple_css.h` (`ComputedStyle`): added `overflow_x`/`overflow_y` fields (default `Overflow::Visible`).
  - `src/layout/document_layout.cpp` (`css_style_from_resolver`): bridge `overflow_x`/`overflow_y` from resolver enum to DTO.
  - `src/layout/document_layout.cpp` (`paint_tree`): when `overflow_x` or `overflow_y` is not `Visible`, push a clip rect to the box's `padding_box` before painting text runs and children, then pop after. Background/border paint is NOT clipped (matches CSS spec: overflow clips at the padding edge).
  - `tests/test_layout.cpp`: `test_overflow_clip` verifies all four overflow values bridge correctly.
  - `tests/test_pages/box_model.html`: manual overflow test fixtures.
- **test:** `ctest` 5/5.

---

## Inline baseline alignment and block text decoration leak

- **commit:** 8b6fe92
- **symptom:** On `tests/test_pages/text.html`, mixed-size inline spans on one
  line were top-aligned (Firefox aligns baselines). In bordered block boxes,
  the text runs themselves were painted with the block's border/background.
- **root cause:** `flow_inline` sized a line by the tallest run but placed
  every run at `y=0` (no baseline alignment). Anonymous text nodes copied the
  full parent box style, so block border/background decorations were applied
  per text run during inline painting.
- **where / fix:**
  - `src/layout/document_layout.h/.cpp` (`InlineRun.y`, `InlineMetrics.ascent`,
    `flow_inline`): compute per-run ascent/descent and offset runs to a common
    baseline.
  - `src/render/document_view.h/.cpp`, `src/browser/app.cpp`: provide ascent
    measurement and paint runs at their line-relative `y`.
  - `src/layout/document_layout.cpp` (`build_boxes`): strip block
    border/background from anonymous text nodes (keep inline-element
    decorations).
  - `tests/test_layout.cpp`: baseline-offset assertion and inline-decoration
    regression tests.
- **test:** `ctest` 5/5.

---

## Welcome-page vertical rhythm and block edge geometry

- **commit:** d37786e
- **symptom:** On `about:welcome`, wrapped lines sat too far apart, `<hr>` had
  almost no breathing room, and `<h2>` overlapped the text above it. On
  `tests/test_pages/box_model.html`, padded/bordered block children were
  shifted left/up, and `margin: auto` never centered anything.
- **root cause:**
  1. The renderer added a hardcoded `line_gap = 10` on top of real font
     metrics, and `flow_inline` used only the parent's line height, so a larger
     inline span could not grow its line box. `em` lengths were resolved
     against the *parent's* font-size, making heading margins too small; the UA
     defaults for `p`/headings/lists/`hr` were incomplete, and `hr`/`li`
     spacing was patched with hardcoded values in the layout layer.
  2. Block-flow placed a child using its margin edge as if it were the
     content-box origin, so padding/border moved the border box the wrong way.
     A child's bottom margin was counted both in the parent's content height
     and as the parent's collapsed margin; sibling gaps after a separated box
     were counted twice. The CSS→layout DTO dropped explicit `auto` margins
     by mapping them to "unspecified".
- **where / fix:**
  - `src/render/document_view.cpp` (`Style::line_gap`): 0 — font metrics and
    UA line-height now provide the rhythm.
  - `src/css_engine/resolver/resolver.cpp` (`StyleResolver` UA stylesheet,
    `resolve_node`, `apply_property`, `resolve_length`): complete UA block/
    inline/heading/list/`hr` defaults, `em` relative to the element's own
    font-size, unitless `line-height` via `LengthUnit::Number`, `inset` em/rem.
  - `src/layout/document_layout.cpp` (`layout_box`, `flow_inline`,
    `css_style_from_resolver`, `build_boxes`): collapsed margins now move the
    parent's own border box and become its margin edge (not content height);
    children are placed at margin + padding + border; computed child bottom
    margins drive sibling gaps; explicit `auto` margins survive the bridge;
    `hr`/`li` rely on UA margins/padding instead of hardcoded offsets; a line
    box grows to its tallest run.
  - `tests/test_layout.cpp`: `test_vertical_rhythm`,
    `test_inline_line_height`, `test_block_edge_geometry`,
    `test_block_auto_margins`.
- **test:** `ctest` 5/5 (including `test_layout_fuzz`); debug geometry for
  `about:welcome` shows no overlap: heading/paragraph/hr gaps are 16–21px,
  body's border bottom meets its last child's border bottom, and the document
  height includes only the collapsed bottom margin.

---

## Trackpad scroll stepped/"terminal rows" on X11 (and the broken follow-up)

- **commit:** re-applied on `753115b` base (scroll-fix commit, see `git log`)
- **symptom:** On X11 (Xlibre) with a libinput trackpad, scrolling in hound felt
  like an old terminal: "row by row", stepped in large jumps. Small gestures
  could not move pixel-smoothly. A follow-up attempt made it worse: after one
  small movement scrolling kept coasting for a long time, then a later attempt
  made direction oscillate back-and-forth.
- **root cause (layered):**
  1. *Input was integer-quantized.* The vendored SDL2 2.30.9 X11 path maps wheel
     to button 4/5 ticks (`X11_IsWheelEvent` in
     `build/_deps/sdl2-src/src/video/x11/SDL_x11events.c`) and emits
     `SDL_SendMouseWheel(... (float)-xticks, (float)yticks, ...)` — whole
     numbers only. Confirmed by logging: `preciseY = -1.0000` on every event on
     the real device. (SDL2's X11 backend here does not use XInput2 smooth-scroll
     valuators.) Librewolf feels smooth because it reads libinput/XI2
     high-resolution scroll directly. No per-event math can make integer notches
     pixel-smooth without adding animation.
  2. *Bad "smoothing" attempt (never committed).* To hide the notches I
     accumulated a target (`scroll_target_y += 40*notch + accel`) and drained it
     per-frame at a constant px/sec. That is effectively inertial after-scroll
     (kept moving long after the gesture) and amplified each notch into a big
     stepped jump (~40-80px) — the opposite of what was wanted.
  3. *XI2 integration bugs (Xlibre, real cause of "back and forth").*
     - `XISelectEvents` for RawMotion on `XIAllMasterDevices` raised
       `BadValue (XInputExtension minor 46, value 0xb)` on this Xlibre server,
       which terminated the app (X error). Fixed by: only init when the SDL video
       driver is `x11`; require XI2 >= 2.1; query ALL devices but prefer
       **slave/floating physical pointers** (scroll valuators live on physical
       devices, not masters — selecting/registering masters+slaves doubled work);
       try select strategies (AllMasterDevices+hierarchy, then without hierarchy,
       then AllDevices) and trap X errors with `XSetErrorHandler` + `XSync`,
       falling back to SDL wheel instead of crashing.
     - **The back-and-forth:** XI2 `XIRawEvent` raw valuators are **relative
       deltas per event**, not absolute accumulators. I incorrectly treated them
       as absolute (`delta = v - last_value`), which turned each small delta into
       alternating +/- noise and wrong magnitude. The log confirmed fractional
       deltas (`dy = 0.0293 / 0.0586`) but with flipping sign each event.
- **fix:**
  - `src/platform/sdl_platform.cpp` (`xi2_*`, `poll_event`, `create`, dtor):
    add an XInput2 RawMotion smooth-scroll reader (Linux/X11). XI2 symbols are
    resolved via `dlopen("libXi"/"libX11")` so there is no hard link dependency
    (this system's libXi/libX11 shared-link chain is broken for direct linking).
    Discover scroll valuators (`XIScrollClassInfo`) on slave pointer devices,
    read `XIRawEvent` raw values for those valuator indices, convert
    `units = value / increment` (relative delta, per notch-unit), and emit a
    fractional `MouseWheel` event. When XI2 is active, SDL integer wheel events
    are dropped (replaced by XI2). Guarded to real x11 driver; safe fallback to
    SDL wheel on any XI2 failure.
  - `src/browser/app.cpp` (`apply_event` MouseWheel, `clamp_scroll`): scroll is
    **direct and immediate** (no target/animation, no momentum, no easing).
    `scroll_y += d * (kBase + kAccel * |d|)` with a small quadratic accel for
    fast flicks; per-frame `clamp_scroll` only bounds to content. `kBase`/`kAccel`
    are the tuning knobs (px per wheel notch-unit).
  - `src/browser/app.h`: scroll state reduced to `scroll_y` only (removed the
    broken target/rate/velocity fields).
  - `~/record_screen` (local helper, not in repo): use current `$DISPLAY`
    (normalized `:72` -> `:72.0`) instead of a hardcoded `:67.0` (this machine's
    display number increments across sessions).
- **how to verify / debug:**
  - Confirm fractional input: `HOUND_SCROLL_DEBUG=1 ./build/src/hound 2>/tmp/s.log`,
    scroll one direction, then `grep scroll /tmp/s.log | head`. Expect same-sign
    fractional `dy` (e.g. `0.0293`) and `smooth-scroll enabled (XI2 RawMotion
    valuators)`. If it prints a fallback reason or no XI2 lines, it's on the SDL
    integer path.
  - Confirm no after-scroll: one notch/flick moves a fixed distance and stops.
- **notes / gotchas:**
  - X11-only; other platforms keep SDL wheel. XI2 is best-effort and falls back.
  - The valuator sign: vertical scroll valuator positive == scroll down, which
    matches the app's `scroll_y += ...` convention (positive = content moves
    down / view moves down). If a platform inverts, flip in the XI2 block only.
  - Do NOT reintroduce a target+per-frame drain for "smoothness" — with integer
    or fractional input it becomes kinetic/after-scroll, which is unwanted here.

---

## Tokenizer out-of-bounds read on a trailing exponent marker

- **commit:** `be6af2d`
- **symptom:** Debug builds aborted with a `std::string_view::operator[]`
  bounds assertion (release builds: an out-of-bounds read / potential crash)
  on CSS where a number token ends with `e`/`E` at the very end of input
  (e.g. a truncated or mutated `1e`). Found by the new fuzz harness at
  seed `1311768467294899695`, iteration 446.
- **root cause:** `scan_number`'s exponent handling advances past the `e` and
  then reads `source_[pos_]` to check for a sign **without re-checking
  bounds**. When `e` is the last character, `pos_ == source_.size()` and the
  read is out of bounds.
- **where:** `src/css_engine/parser/tokenizer.cpp:230` (`scan_number`) — the
  sign check is now guarded by `pos_ < source_.size()`.
- **test:** `test_css_fuzz` (the harness that found it); the bounds check
  removes the OOB. Audited every other `source_[…]` access in the tokenizer —
  all are guarded or occur at a point where `next()` has already ensured
  `pos_ < size`.
- **found by:** the css_engine fuzz harness added in A.3 — i.e. the fuzzer
  earned its keep on its first run.

---

## Tiny link fonts (~0–2px) and dropped inline `style=""` attributes

- **commit:** `d75ec80` (2026-12-16)
- **symptom:** On duckduckgo.com, links rendered at ~1–2px (effectively
  invisible). Separately, inline `style="..."` attributes had no effect at all.
- **root cause (two independent bugs):**
  1. *font-size collapsed to 0px.* `resolve_node` only resolved `em`/`rem`
     font-size, and did it via `resolve_length(parent_font_size, 0, root)` —
     passing `containing_width = 0`. DuckDuckGo sets a **percentage** base
     (`body { font-size: 100% }`); a percentage resolves to
     `containing_width * value / 100`, i.e. `0 * 100 / 100 = 0`. So every
     `em`-sized descendant of a percent-sized ancestor (the links) computed
     `1em * 0 = 0px`. Percentage font-size was never resolved to px either;
     the layout bridge only approximated it as `% / 100 * 16`.
  2. *inline styles dropped.* The resolver parsed the `style=""` attribute
     value as a **full stylesheet**, but `color: red` is a bare declaration
     list (no selector, no braces), so it parsed to zero declarations and was
     silently ignored.
- **where:**
  - font-size resolution — `src/css_engine/resolver/resolver.cpp:167`
    (`resolve_node`): now resolves em/rem/**percent**/ex/ch to absolute px
    against the parent's computed font size *before* recursing, so each parent
    is already px when its children resolve. A guard clamps a computed
    `<= 0`/NaN to the root size so text can never render invisible.
  - inline styles — `src/css_engine/resolver/resolver.cpp:151`
    (`resolve_node`) now calls the new
    `Parser::parse_inline_declarations()` at
    `src/css_engine/parser/parser.cpp:92`.
- **test:** `test_font_size_resolution` (1em under a 100% base → 16px, not 0;
  90% → 14.4px; nested 2em→1.5em chain → 48px) and `test_inline_styles`.
  Verified end-to-end with a fixture: links compute 14–16px (were 0px) and an
  inline `font-size: 20px` applies and inherits.
- **found by:** manual test on duckduckgo.com + an instrumented
  resolver→bridge diagnostic harness.
- **note:** font sizes are integer px (`font_size_px` is `optional<int>` in the
  layout DTO), so 14.4px renders as 14px. Pre-existing; sub-pixel sizing is a
  possible later refinement.

---

## Malformed CSS terminated the page (uncaught `std::invalid_argument`)

- **commit:** `df67fb1` (2026-12-16)
- **symptom:** Opening duckduckgo.com aborted with
  `std::terminate called (likely uncaught std::bad_alloc)`. The terminate
  handler's "bad_alloc" guess was wrong — the real exception was
  `std::invalid_argument`.
- **root cause:** `apply_property`'s `z-index` branch called `std::stof(v)`
  directly. Real CSS like `z-index: calc(2 + 1)` or `z-index: var(--x)`
  serializes to a non-numeric string, so `stof` threw and nothing caught it →
  `terminate`. This was one instance of a class of bug: unguarded
  `std::stoi`/`std::stof`/`std::stod` on values taken verbatim from the
  stylesheet. `resolve_color` had the same problem (hex via `std::stoi(...,16)`,
  `rgb()` via `std::stoi`/`std::stof`) plus two latent UB bugs (`s[0]` on an
  empty string, `token.back()` on an empty `rgb()` component).
- **where:** `src/css_engine/resolver/resolver.cpp`
  - Safe helpers `hex_value()` (:19), `float_value()` (:36), `clamp_byte()`
    (:50) — never throw, never read out of bounds.
  - `z-index` (:856) parses via `float_value()`; ignores `calc`/`var`/`auto`.
  - `resolve_color` (:1236) rewritten on the safe helpers; malformed hex/rgb
    fall back to black, clamp to [0,255], handle comma- and space-separated
    components.
  - Defense in depth — `apply_declarations` (:489) wraps each declaration in a
    `try/catch` so any future malformed declaration skips itself instead of
    killing the page.
- **test:** `test_hostile_css` (`z-index: calc()/var()`, `#ggg`, `rgb(255,0)`,
  `#12g456` → resolves without throwing; well-formed declarations in the same
  block still apply). Verified the exact crash path
  (`layout::build → resolve → apply_property`) completes on a hostile fixture
  that previously aborted.
- **found by:** symbolizing the terminate-handler backtrace with `addr2line`.

---

## Descendant combinator parsed as compound (`div p` became `divp`)

- **commit:** `152cee5` (2026-12-16, landed during the A.2 engine integration)
- **symptom:** Descendant selectors like `div span` never matched; only the
  rightmost component was effectively considered.
- **root cause:** In `parse_selector_component`, the simple-selector chaining
  loop consumed the whitespace *between* compound parts before
  `parse_selector` could observe it, so the descendant combinator was lost
  (`div p` and `divp` produced the same token stream).
- **where:** `src/css_engine/parser/parser.cpp` — the chaining loop records
  trailing whitespace (`compound_trailing_space_`, :408) and `parse_selector`
  carries it into the next iteration's combinator detection (`carry_space`,
  :260).
- **test:** covered by `test_cascade_and_matching` (`div span`, `div > p`).
- **found by:** the layout bridge harness during A.2 verification.

---

## Prior hardening (resource-exhaustion / `std::bad_alloc`)

Not behavioral bugs, but recorded for completeness: a series of commits
(`9eb9915`…`476be3f`, re-applied after the `v0.1-proto` revert) capped fetch
body size (~10 MB), image decode size (4096×4096), all file reads, URL/href
lengths, and single heap allocations (`operator new` guard at 512 MB + a
terminate handler with backtrace). These bounded the damage from malformed or
hostile input; the fix above (`df67fb1`) addresses the *correctness* class of
crash that hardening alone could not.