#pragma once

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

struct DocumentLayout {
  std::string title;
  std::vector<Line> lines;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
