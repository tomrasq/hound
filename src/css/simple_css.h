#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "gfx/primitives.h"

namespace hound::css {

struct Declaration {
  std::string property;
  std::string value;
};

struct Rule {
  std::string selector; // tag name only for now
  std::vector<Declaration> declarations;
};

struct ComputedStyle {
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  bool display_none = false;
};

std::vector<Declaration> parse_declarations(std::string_view input);
std::vector<Rule> parse_stylesheet(std::string_view input);
std::optional<gfx::Color> parse_color(std::string_view value);
std::optional<int> parse_px(std::string_view value);

} // namespace hound::css
