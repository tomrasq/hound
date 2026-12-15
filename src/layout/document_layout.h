#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dom/node.h"
#include "gfx/primitives.h"
#include "css/simple_css.h"

namespace hound::layout {

enum class LineKind {
  Text,
  Heading,
  Link,
  Rule,
  Spacer,
};

struct Box;

struct Line {
  LineKind kind = LineKind::Text;
  std::string text;
  int indent = 0;
  std::string href;
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  std::optional<int> font_weight;
  bool text_decoration_underline = false;
  std::optional<gfx::Color> background_color;
  Box* box = nullptr;  // owning block box, or nullptr for top-level lines
};

enum class BoxDisplay {
  Block,
  Inline,
  None,
};

// --- Inline layout (line boxes) -------------------------------------------

// A placed text run on a line: the inline box that owns the text (carrying
// style + href), the rendered text, and its horizontal position/width.
struct InlineRun {
  const Box* box = nullptr;
  std::string text;
  int x = 0;
  int width = 0;
};

// One visual line within a block box.
struct LineBox {
  int y = 0;      // top, relative to the block's content origin
  int height = 0; // line box height
  std::vector<InlineRun> runs;
};

// An input atom for inline flow: text styled by `box`, or a forced <br> break.
struct FlowSegment {
  const Box* box = nullptr;
  std::string text;
  bool is_break = false;
};

// Font/style measurement provided by the render layer so layout stays
// font-agnostic. `width` measures text with `box`'s font; `line_height` returns
// the line height for `box`'s font (honoring its CSS line-height).
struct InlineMetrics {
  std::function<int(const Box& box, std::string_view text)> width;
  std::function<int(const Box& box)> line_height;
};

// Flow inline segments into line boxes: word-wrap at `block.content_box.w`,
// apply `block.text_align`, honor <br> breaks. Pure layout, no painting.
std::vector<LineBox> flow_inline(const Box& block,
                                 const std::vector<FlowSegment>& segments,
                                 const InlineMetrics& metrics);

struct Box {
  BoxDisplay display = BoxDisplay::Block;
  std::string text;
  std::string href;
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  std::optional<int> font_weight;
  bool text_decoration_underline = false;
  std::optional<gfx::Color> background_color;
  css::TextAlign text_align = css::TextAlign::Left;
  std::optional<gfx::Length> line_height;
  std::string font_family;

  gfx::Length width{0.0, false, true};
  gfx::Length height{0.0, false, true};
  css::Edges margin;
  css::Edges padding;
  std::optional<gfx::Length> border_width;
  std::optional<gfx::Color> border_color;

  gfx::Rect content_box{};
  gfx::Rect padding_box{};
  gfx::Rect border_box{};
  gfx::Rect margin_box{};

  // For block boxes: the visual lines produced by flowing their inline content.
  std::vector<LineBox> line_boxes;

  std::vector<std::shared_ptr<Box>> children;
  Box* parent = nullptr;
};

// Measures the wrapped pixel height of a line at a given content width.
// Provided by the caller (render layer) so layout stays font/render agnostic.
using TextMeasurer = std::function<int(const Line& line, int content_width)>;

// Sizes the box tree: resolves widths, measures each box's text via `measure`
// at that width, then stacks block children and text to compute heights.
void size_boxes(Box& root, int containing_width,
                const std::vector<Line>& lines,
                const TextMeasurer& measure);

struct DocumentLayout {
  std::string title;
  std::vector<Line> lines;
  Box root;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
