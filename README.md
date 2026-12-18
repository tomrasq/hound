# hound

A lightweight, modular web browser experiment.

## Goals

- Small, understandable codebase
- GTK-free, Qt-free
- Cross-platform windowing (X11/Xlibre first, portable by design)
- Modular architecture with clear boundaries

## Language

- **C++20** (recommended)
  - RAII and value types for safer memory management
  - `std::optional` / explicit result types for error handling
  - Functional-friendly style where it fits: pure transforms, small composable functions, immutable data for parse/style/layout passes
  - Avoid deep inheritance and template-heavy abstractions (KISS)

C remains an option for low-level modules, but C++20 is the default for ergonomics and safety.

## Suggested stack

| Concern | Suggestion | Why |
|---|---|---|
| Windowing / input | **SDL2** (primary) | Cross-platform (X11/Wayland/Win/macOS), C ABI, easy to package/vendor, handles window/input/clipboard/text input. GLFW is a viable alternative if we only need a GL context + input. |
| 2D rendering | **Blend2D** (page raster) + OpenGL blit | Fast, high-quality software 2D renderer, no mandatory external deps, C++ API. Good for implementing a CSS-style painter. |
| GPU/compositing | **OpenGL 3.3** (via SDL2) | Widely available on X11/Xlibre; simple compositing path. Can add a backend abstraction later. |
| Text | **FreeType** + **HarfBuzz** | Standard font rasterization + shaping; required for correct text layout. |
| JS engine | **QuickJS-ng** | Small, embeddable, C, easy to vendor, active fork of QuickJS. Good bootstrap engine. |
| Networking | **libcurl** (or minimal HTTP/1.1 client) | Pragmatic start; can be swapped behind `net/` interface. |
| Build | **CMake** + Ninja | Portable, familiar, supports vendored third-party deps. |

### Rendering notes

- Render pipeline target: `DOM + CSS -> style tree -> layout tree -> display list -> paint`.
- Start with CPU rasterization (Blend2D) into a framebuffer, then present via OpenGL texture. This keeps rendering deterministic and easy to debug.
- Keep a `render::Backend` interface so a GPU painter can be added later.

## Project layout

```
src/
  main.cpp
  platform/   # window, input, events, clipboard (SDL2 backend)
  browser/    # app shell, navigation, tabs/session state
  html/       # HTML tokenizer + tree builder
  dom/        # DOM node model
  css/        # Legacy CSS DTO + border helpers (transitional; wiring retired)
  css_engine/ # CSS source of truth: tokenizer, parser, resolver, cascade
  style/      # style resolution / computed values (in css_engine/)
  layout/     # box tree, layout/reflow
  render/     # display list, painting, compositing
  js/         # JS engine adapter (QuickJS backend)
  net/        # resource loading, HTTP
  url/        # URL parsing/resolution
  gfx/        # surfaces, colors, primitives
  text/       # fonts, shaping, glyph cache
  ui/         # browser chrome (address bar, tabs)
  util/       # small shared helpers (result, logging, strings)
third_party/  # vendored dependencies
tests/
docs/
```

## Design principles

- Small modules with single responsibility
- Short functions, explicit data flow
- Prefer pure functions for parsing/matching/layout calculations
- Isolate side effects (platform, network, JS host bindings)
- Backend interfaces for platform/render/js so implementations can be swapped

## Development environment variables

- `HOUND_INITIAL_URL=...` opens a URL on startup (useful for local fixtures).
- `HOUND_DEBUG_BOXES=1` draws margin/border/padding/content box outlines.
- `HOUND_DEBUG_LINES=1` draws line-box outlines.

Set a debug variable to `0` or leave it unset to disable it.

## Status

See [docs/roadmap.md](docs/roadmap.md) for current capabilities and remaining work.
