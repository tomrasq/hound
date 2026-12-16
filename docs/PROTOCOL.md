# Hound Protocol Specification

**Version:** 0.1-draft
**Status:** Design document — defines module boundaries for v0.2+

---

## Goal

Extract Hound into independent, replaceable libraries with stable interfaces:

```
html_parser → dom
css_parser  → stylesheet
style_resolver → computed_style (DOM + CSS → StyledDOM)
layout      → box_tree (StyledDOM + constraints → BoxTree)
paint       → display_list (BoxTree + viewport → DrawCommands)
render      → pixels (DrawCommands + backend → surface)
```

Each layer is a pure function where practical. No layer knows about the layer after it.

---

## Implementation status (as of `94d52da`)

This document is the v0.2 *target*. Reality check, so nobody codes against
stale assumptions (details in [HORIZON.md](HORIZON.md)):

- **DOM (§1):** exists as `dom::Node` in `src/dom/node.h` (library
  `hound_dom`), not under the `DomNode`/`DomDocument` names below. The names
  here are the target API; reconcile during A.2 or rename the doc.
- **CSS parser (§2):** implemented by `src/css_engine/` with deliberate
  deviations from the sketch below — `Declaration::value` is a typed
  `CssValue` variant (not a raw `std::string`), `SelectorComponent` carries
  `attr_operator`/`attr_value`/`pseudo_args` and a `combinator` that includes
  `None` (compound selectors), and `Stylesheet` also carries `at_rules`.
  `:not/:is/:where/:has` args parse; nested-pseudo matching does not.
- **Style resolver (§3):** `css_engine/resolver/` implements a first cascade +
  inheritance pass; UA stylesheet, `!important` inversion, `var()`/`calc()`
  resolution, and pseudo-element materialization are open (HORIZON C.x).
- **Layout (§4) / Paint (§5):** implemented in `src/layout/` and
  `src/render/`, but paint is still **direct** (no `DisplayList`
  intermediate); the browser runs the *legacy* `src/css/` engine until
  HORIZON A.2 wires `css_engine` in.
- **Render backend (§6) / Hit testing (§7):** hit-testing exists over
  line-box runs; the `RenderBackend` interface and display-list rendering are
  targets, not current code.

---

## 1. DOM Layer (`dom`)

**Input:** HTML/XML string
**Output:** `DomDocument` — tree of `DomNode`

```cpp
enum class DomNodeType { Document, Element, Text, Comment };

struct DomNode {
    DomNodeType type;
    std::string name;           // tag name (lowercase) or "#text", "#comment", "#document"
    std::string text;           // for Text/Comment nodes
    std::vector<DomAttribute> attributes;  // for Element nodes
    std::vector<std::unique_ptr<DomNode>> children;
    DomNode* parent = nullptr;  // non-owning, set by parser
};

struct DomAttribute {
    std::string name;
    std::string value;
};

struct DomDocument {
    std::unique_ptr<DomNode> root;  // #document
    std::string source_url;         // for relative URL resolution
};
```

**Parser contract:**
- Well-formed HTML5 parsing (not XML strict)
- Script/style contents as raw text (not parsed)
- Entities decoded
- Whitespace preserved per HTML spec (collapsible vs pre)
- `source_url` set for `base` href resolution

**No CSS, no layout, no style.**

---

## 2. CSS Parser (`css`)

**Input:** CSS string (stylesheet)
**Output:** `Stylesheet` — list of `Rule`

```cpp
enum class SelectorType { Tag, Class, Id, Attribute, PseudoClass, PseudoElement, Combinator };

struct SelectorComponent {
    SelectorType type;
    std::string value;           // tag name, class name, attr name, etc.
    std::string attr_value;      // for [attr=value]
    SelectorCombinator combinator = Descendant;  // relationship to next component
};

struct Selector {
    std::vector<SelectorComponent> components;
    int specificity = 0;         // (id, class, tag) tuple → single int for sorting
};

struct Declaration {
    std::string property;        // canonical name (kebab-case)
    std::string value;           // raw value string
    bool important = false;
};

struct Rule {
    std::vector<Selector> selectors;
    std::vector<Declaration> declarations;
    std::string source_url;      // for @import resolution, source maps
};

struct Stylesheet {
    std::vector<Rule> rules;
    std::vector<std::string> imports;  // @import urls (resolved externally)
};
```

**Parser contract:**
- Full CSS3 selector parsing (combinators, pseudo-classes, :not, :is, :where)
- Custom properties (`--foo: bar`)
- `@media`, `@supports`, `@layer` — parsed but not evaluated here
- `@import` — collected, not fetched
- Invalid declarations dropped with diagnostic (not fatal)
- No cascade, no inheritance, no computed values

---

## 3. Style Resolver (`style`)

**Input:** `DomDocument` + `Stylesheet[]` (author + user + UA)
**Output:** `StyledDom` — DOM with `ComputedStyle` on each element

```cpp
// All CSS values resolved to concrete types
struct ComputedLength {
    enum class Unit { Px, Em, Rem, Percent, Auto, None } unit;
    float value = 0;
};

struct ComputedColor { uint8_t r, g, b, a; };

struct ComputedStyle {
    // Display & Box
    Display display = Display::Inline;           // Block, Inline, Flex, Grid, None
    BoxSizing box_sizing = BoxSizing::ContentBox;
    
    // Dimensions
    ComputedLength width = {Auto};
    ComputedLength height = {Auto};
    ComputedLength min_width = {Px, 0};
    ComputedLength min_height = {Px, 0};
    ComputedLength max_width = {None};
    ComputedLength max_height = {None};
    
    // Spacing
    ComputedLength margin[4] = {Px, 0};          // T R B L
    ComputedLength padding[4] = {Px, 0};
    ComputedLength border_width[4] = {Px, 0};
    BorderStyle border_style[4] = {None};
    ComputedColor border_color[4] = {0,0,0,255};
    
    // Flexbox
    FlexDirection flex_direction = FlexDirection::Row;
    FlexWrap flex_wrap = FlexWrap::NoWrap;
    JustifyContent justify_content = JustifyContent::FlexStart;
    AlignItems align_items = AlignItems::Stretch;
    AlignContent align_content = AlignContent::Stretch;
    float flex_grow = 0;
    float flex_shrink = 1;
    ComputedLength flex_basis = {Auto};
    
    // Positioning
    Position position = Position::Static;
    ComputedLength inset[4] = {Auto};            // T R B L
    float z_index = 0;
    Float float_ = Float::None;
    
    // Text & Font
    ComputedColor color = {0,0,0,255};
    std::string font_family;
    ComputedLength font_size = {Px, 16};
    int font_weight = 400;
    FontStyle font_style = FontStyle::Normal;
    ComputedLength line_height = {Normal};       // unitless multiplier or length
    TextAlign text_align = TextAlign::Left;
    TextDecoration text_decoration = None;
    WhiteSpace white_space = WhiteSpace::Normal;
    
    // Background
    std::optional<ComputedColor> background_color;
    std::optional<std::string> background_image; // url() — resolved at paint time
    BackgroundRepeat background_repeat = Repeat;
    BackgroundPosition background_position = {0%, 0%};
    BackgroundSize background_size = Auto;
    
    // Replaced content
    std::optional<std::string> content;          // for ::before/::after, or img src
    ObjectFit object_fit = ObjectFit::Fill;
    
    // List
    ListStyleType list_style_type = Disc;
    std::optional<std::string> list_style_image;
    
    // Inheritance marker (for resolver debug)
    bool is_inherited = false;
};

struct StyledNode {
    DomNode* dom_node;                    // back-ref to original
    ComputedStyle style;
    std::vector<std::unique_ptr<StyledNode>> children;
};

struct StyledDom {
    std::unique_ptr<StyledNode> root;
    std::string base_url;                 // for relative URL resolution in layout
};
```

**Resolver contract:**
- Cascade: UA → user → author (with `!important` inversion)
- Specificity: inline style > ID > class/attr > tag
- Inheritance: only inherited properties propagate (color, font, line-height, text-*)
- Initial values for non-inherited
- `em`/`rem` resolved to `px` using parent font-size / root font-size
- Percentages stored as `Percent` unit — resolved in layout against containing block
- `auto`, `none`, `normal` preserved as sentinel units
- Custom properties preserved for `var()` resolution (deferred to layout/paint)
- Pseudo-elements (`::before`, `::after`) materialized as anonymous styled nodes
- `::marker` for list items materialized
- **No layout geometry computed here**

---

## 4. Layout (`layout`)

**Input:** `StyledDom` + `LayoutConstraints`
**Output:** `BoxTree` — immutable geometry tree

```cpp
struct LayoutConstraints {
    int containing_width;
    std::optional<int> containing_height;  // nullopt = unconstrained
    int font_size_px = 16;                 // for rem/em root
};

enum class BoxType { Block, Inline, Flex, Grid, Replaced, Text, Anonymous };

struct BoxGeometry {
    // All in document coordinates (pixels), origin at content box top-left
    Rect content_box;      // inner content area
    Rect padding_box;
    Rect border_box;
    Rect margin_box;
    int baseline = 0;      // distance from content_box.top to alphabetic baseline
};

struct Box {
    BoxType type;
    std::string tag;           // original tag name (empty for anonymous/text)
    std::string text;          // for Text boxes
    std::string href;          // for links (from <a href>)
    std::string src;           // for replaced (img src, resolved URL)
    std::string alt;           // alt text for replaced
    ObjectFit object_fit = ObjectFit::Fill;
    
    BoxGeometry geom;
    ComputedStyle style;       // copy of relevant computed values for paint
    
    // Line boxes for Block/Flex containers with inline content
    std::vector<LineBox> line_boxes;
    
    // Children (owned). Parent NOT stored — tree is downward only.
    std::vector<std::unique_ptr<Box>> children;
};

struct LineBox {
    int y = 0;                 // relative to parent content_box.top
    int height = 0;
    std::vector<InlineRun> runs;
};

struct InlineRun {
    const Box* source_box;     // non-owning ref to originating Box (for style/href)
    std::string text;          // text content (empty for replaced)
    int x = 0;                 // relative to parent content_box.left
    int width = 0;
    bool is_replaced = false;
    int replaced_width = 0;
    int replaced_height = 0;
};

struct BoxTree {
    std::unique_ptr<Box> root;
    int document_height = 0;   // root.margin_box.height
};
```

**Layout contract:**
- **Pure function:** `layout(styled_dom, constraints) → BoxTree`
- No mutation of input `StyledDom`
- **No parent pointers** in `Box` — prevents cycles, enables immutability
- Inline flow: `flow_inline(segments, content_width, metrics) → LineBox[]`
  - `metrics.width(box, text) → px` — font measurement callback
  - `metrics.line_height(box) → px` — line height callback
- Replaced elements: intrinsic size resolved **before** layout via `ImageSizer` callback
  - `ImageSizer = std::function<std::optional<Size>(url)>`
- Flexbox: subset (no wrap-reverse, no column-reverse, no absolute-position children)
- Floats: basic left/right, no clearing context yet
- Margin collapse: adjacent block margins, parent/first-child, parent/last-child
- Text measurement delegated — layout knows nothing about fonts
- Output `BoxTree` is **serializable** (no pointers except `source_box` in runs)

---

## 5. Paint (`paint`)

**Input:** `BoxTree` + `PaintContext`
**Output:** `DisplayList` — serialized draw commands

```cpp
enum class CommandType {
    FillRect,
    StrokeRect,
    DrawText,
    DrawImage,
    PushClip,
    PopClip,
    PushTransform,
    PopTransform,
};

struct DrawCommand {
    CommandType type;
    Rect rect;                 // in document coordinates
    Color color;               // for fill/stroke/text
    float stroke_width = 1;
    
    // DrawText
    std::string text;
    int font_size_px = 16;
    std::string font_family;
    int font_weight = 400;
    TextAlign align = TextAlign::Left;
    int baseline_offset = 0;   // from rect.top
    
    // DrawImage
    std::string image_url;     // key for ImageCache
    Rect source_rect;          // sub-rect of source image
    ObjectFit object_fit = ObjectFit::Fill;
    
    // Clip/Transform
    Rect clip_rect;
    Transform transform;
};

struct DisplayList {
    std::vector<DrawCommand> commands;
    Rect bounds;               // union of all command bounds
};

struct PaintContext {
    Rect viewport;             // visible area in document coordinates
    int scroll_y = 0;
    bool debug_boxes = false;
    bool debug_lines = false;
    // Font measurement for text commands (same as layout metrics)
    FontMetricsCallback measure_text;
    // Image intrinsic size for DrawImage commands (deferred to render)
    ImageSizer image_sizer;
};
```

**Paint contract:**
- **Pure function:** `paint(box_tree, context) → DisplayList`
- Walks `BoxTree` depth-first, emits commands in paint order (background → borders → content → children)
- Inline decorations (underline, strikethrough, background, border) grouped into continuous runs across adjacent inline boxes with matching style
- Replaced elements emit `DrawImage` (or `DrawText` for alt fallback)
- Background-image emits tiled `DrawImage` commands
- `source_box` in `InlineRun` provides `href` for hit-testing (not in DisplayList)
- Debug overlays emit `StrokeRect` for margin/border/padding/content boxes
- **No SDL, no GPU, no async** — just data

---

## 6. Render (`render`)

**Input:** `DisplayList` + `RenderBackend`
**Output:** Pixels on screen

```cpp
class RenderBackend {
public:
    virtual ~RenderBackend() = default;
    
    virtual void clear(Color) = 0;
    virtual void fill_rect(Rect, Color) = 0;
    virtual void stroke_rect(Rect, Color, float width) = 0;
    virtual void draw_text(Rect, std::string_view, FontHandle, Color) = 0;
    virtual void draw_image(TextureHandle, Rect dst, Rect src) = 0;
    virtual void push_clip(Rect) = 0;
    virtual void pop_clip() = 0;
    virtual void push_transform(Transform) = 0;
    virtual void pop_transform() = 0;
    
    // Resource management
    virtual FontHandle load_font(std::string family, int weight, int size_px) = 0;
    virtual TextureHandle load_image(std::string url) = 0;  // async in practice
    virtual std::optional<Size> get_image_size(TextureHandle) = 0;
    
    virtual void present() = 0;
};

void render(const DisplayList&, RenderBackend&);
```

**Render contract:**
- Single-threaded, immediate mode
- `load_image` may return placeholder; real decode async
- `FontHandle` / `TextureHandle` are opaque backend types
- Backend implementations: SDL2, SDL3+GPU, Skia, WebGPU, headless (PDF, PNG)

---

## 7. Hit Testing (separate from paint)

**Input:** `BoxTree` + `point (x, y)` in document coordinates
**Output:** `HitTestResult`

```cpp
struct HitTestResult {
    enum class Type { None, Link, Text, Image, Background };
    Type type = None;
    std::string href;          // for links
    std::string image_url;     // for images
    const Box* target_box = nullptr;
    Rect target_rect;          // in document coordinates
};

HitTestResult hit_test(const BoxTree&, int x, int y);
```

- Walks `BoxTree` using `line_boxes` and `InlineRun` geometry
- For replaced inlines with no href, walks **source_box chain** (not parent!) to find ancestor link
- Returns first hit in paint order (topmost)

---

## Callback Interfaces (Dependency Injection)

```cpp
// Layout → Font measurement
using FontWidthFn = std::function<int(const Box&, std::string_view)>;
using FontLineHeightFn = std::function<int(const Box&)>;

struct InlineMetrics {
    FontWidthFn width;
    FontLineHeightFn line_height;
};

// Layout → Image intrinsic size (sync, before layout)
using ImageSizer = std::function<std::optional<Size>(std::string_view url)>;

// Paint → Font measurement (same signatures)
using PaintFontWidthFn = std::function<int(std::string_view, FontHandle)>;
using PaintFontLineHeightFn = std::function<int(FontHandle)>;

// Render → Async image loading (not in paint!)
using ImageLoader = std::function<void(std::string url, std::function<void(TextureHandle)>)>;
```

---

## Data Flow Summary

```
HTML string
    │
    ▼
[html_parser] ──→ DomDocument
    │
    ▼
CSS strings (UA + author + user)
    │
    ▼
[css_parser] ──→ Stylesheet[]
    │
    ▼
[style_resolver] ──→ StyledDom
    │
    ▼
[layout] (+ InlineMetrics, ImageSizer) ──→ BoxTree
    │
    ▼
[paint] (+ PaintContext) ──→ DisplayList
    │
    ▼
[render] (+ RenderBackend) ──→ Pixels
```

---

## Migration Path (v0.1-proto → v0.2)

| Current | Target | Notes |
|---------|--------|-------|
| `dom::Node` | `DomNode` | Done as `hound_dom` lib; API names pending |
| `css_engine::parser` → `Stylesheet` | `Stylesheet`, `Rule` | **Implemented** (typed values, at-rules); wire into browser (A.2) |
| `css::Rule`, `StyleIndex` (legacy) | — | Delete after A.2; keep rightmost-selector indexing idea |
| `build_boxes` + `compute_style` | `style_resolver` | New crate |
| `layout_boxes` + `flow_inline` | `layout` | New crate, remove parent ptrs |
| `paint_document` + `paint_tree` | `paint` | New crate, emit DisplayList |
| `SdlPlatform` | `RenderBackend` impl | Keep in `platform/sdl/` |
| `g_fonts`, `g_images` | Injected callbacks | Remove globals |

---

## Non-Goals for v0.2

- CSS Grid layout
- CSS Animations/Transitions
- Shadow DOM
- Web Components
- JS execution
- Network stack (keep `net/fetch` separate)
- Multi-threaded layout/paint

---

## Testing Strategy

Each layer gets property tests:

```cpp
// layout: fuzz inline flow with random segments + metrics
// style:  cascade fixtures from WPT (web-platform-tests)
// paint:  DisplayList round-trip serialization
// render: headless backend → PNG comparison
```

---

*End of Protocol v0.1-draft*