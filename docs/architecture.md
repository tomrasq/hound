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
- `dom/`: Node tree and mutation API.
- `css/`: Tokenize/parse CSS and match selectors. Pure where possible.
- `style/`: Compute final styles for DOM nodes.
- `layout/`: Produce geometry (box tree / fragments).
- `render/`: Build display list and paint through a backend interface.
- `gfx/`: Backend-agnostic drawing primitives.
- `js/`: JS engine adapter. Exposes host bindings; does not own DOM rules.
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

## Initial milestone

1. Open a window (SDL2).
2. Render a solid background + text.
3. Parse a tiny HTML subset into DOM.
4. Parse a tiny CSS subset and compute styles.
5. Build block layout and paint it.
6. Load a local file via CLI argument.
7. Integrate QuickJS for minimal DOM scripting.
