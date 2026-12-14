#pragma once

#include <string>
#include <vector>

#include "dom/node.h"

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
};

struct DocumentLayout {
  std::string title;
  std::vector<Line> lines;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
