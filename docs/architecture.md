# Architecture

## Pipeline

The browser is organized as a data-flow pipeline with isolated side effects:

```
URL -> net fetch -> HTML parse -> DOM
DOM + CSS -> style resolution -> layout tree -> display list -> paint -> present
DOM + JS  -> script execution -> DOM mutation / events
```

## Module boundaries

- `platform/`: OS/window/input integration. Only module that knows SDL2.
- `html/`: Turns bytes/strings into DOM. No rendering, no network.
- `dom/`: Node tree and mutation API. Standalone library (`hound_dom`),
  shared by the HTML parser and the CSS resolver.
- `css_engine/`: The CSS source of truth (being integrated; see
  [HORIZON.md](HORIZON.md) phase A.2). Contains:
  - `parser/`: strict tokenizer (CSS Syntax token order) + recursive-descent
    parser producing a `Stylesheet` (rules, at-rules, typed values,
    specificity).
  - `resolver/`: cascade + inheritance, DOM + Stylesheet → styled tree.
  - `types/`: shared value/selector/stylesheet types.
- `css/`: **Legacy** CSS engine (tokenizer/parser/cascade/index). Still what
  the browser runs until A.2 lands; then deleted.
- `layout/`: Produce geometry (box tree / fragments).
- `render/`: Paint through a backend interface (display list is the v0.2
  target, see PROTOCOL.md §5; today paint is direct).
- `gfx/`: Backend-agnostic drawing primitives.
- `js/`: JS engine adapter (planned, not yet present). Exposes host
  bindings; does not own DOM rules.
- `net/`: Resource loading. No parsing.
- `browser/`: Orchestrates navigation, document lifecycle, and UI state.

## Functional style (C++)

- Prefer pure functions for transforms: `tokens -> ast`, `dom+rules -> styled tree`, `styled tree -> layout`.
- Keep data explicit; pass inputs, return outputs.
- Use `std::optional` / result types instead of sentinel values.
- Isolate effects at edges (network, window, filesystem, JS host).
- Favor composition over inheritance.

## Backend interfaces

Define small interfaces so core logic is testable and portable:

- `platform::Window` / `platform::EventLoop`
- `render::Backend`
- `js::Engine`
- `net::Client`

## Initial milestone (historical — all but 7 landed by tag `v0.1-proto`)

1. [x] Open a window (SDL2).
2. [x] Render a solid background + text.
3. [x] Parse a tiny HTML subset into DOM.
4. [x] Parse a tiny CSS subset and compute styles.
5. [x] Build block layout and paint it.
6. [x] Load a local file via CLI argument.
7. [ ] Integrate QuickJS for minimal DOM scripting (see HORIZON.md phase G.4).

The forward-looking plan lives in [HORIZON.md](HORIZON.md); the feature
backlog lives in [roadmap.md](roadmap.md); module-boundary targets live in
[PROTOCOL.md](PROTOCOL.md).
