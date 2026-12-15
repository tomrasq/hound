#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dom/node.h"
#include "gfx/primitives.h"

namespace hound::layout {

enum class LineKind {
  Text,
  Heading,
  Link,
  Rule,
  Spacer,
};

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
};

enum class BoxDisplay {
  Block,
  Inline,
  None,
};

struct Length {
  double value = 0.0;
  bool percent = false;
  bool is_auto = true;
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

  Length width;
  Length height;

  gfx::Rect content_box{};
  gfx::Rect padding_box{};
  gfx::Rect border_box{};
  gfx::Rect margin_box{};

  std::vector<std::shared_ptr<Box>> children;
  Box* parent = nullptr;
};

struct DocumentLayout {
  std::string title;
  std::vector<Line> lines;
  Box root;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
