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