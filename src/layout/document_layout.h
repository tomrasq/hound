#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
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
