#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dom/node.h"
#include "gfx/primitives.h"

namespace hound::css {

struct Declaration {
  std::string property;
  std::string value;
};

// One simple (compound) selector segment, e.g. "div.foo#bar".
struct SimpleSelector {
  std::string tag;    // empty => matches any tag
  std::string id;
  std::string class_;
};

// A full selector, possibly descendant-separated (e.g. "div p", ".foo .bar").
// parts[0] is the outermost ancestor, parts.back() is the node itself.
struct Selector {
  std::vector<SimpleSelector> parts;
  int specificity_a = 0; // # IDs
  int specificity_b = 0; // .classes / attributes
  int specificity_c = 0; // elements
};

struct Rule {
  Selector selector;
  int order = 0; // document order, used to break specificity ties
  std::vector<Declaration> declarations;
};

struct ComputedStyle {
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  std::optional<int> font_weight;   // 400 normal / 700 bold
  bool text_decoration_underline = false;
  std::optional<gfx::Color> background_color;
  bool display_none = false;
};

std::vector<Declaration> parse_declarations(std::string_view input);
std::vector<Rule> parse_stylesheet(std::string_view input);
std::optional<gfx::Color> parse_color(std::string_view value);
std::optional<int> parse_px(std::string_view value);
std::optional<int> parse_font_weight(std::string_view value);

// Selector matching (supports descendant combinators).
bool selector_matches(const Selector& sel, const dom::Node& node);

// Cascade: author rules by specificity + document order, then inline styles
// (highest priority), then inherit unset inheritable properties from parent.
ComputedStyle compute_style(const dom::Node& node,
                            const std::vector<Rule>& rules,
                            const ComputedStyle* parent = nullptr);

} // namespace hound::css
