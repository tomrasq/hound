#pragma once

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

void size_boxes(Box& root, int containing_width);

struct DocumentLayout {
  std::string title;
  std::vector<Line> lines;
  Box root;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
