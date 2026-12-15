#include "css/simple_css.h"

#include <algorithm>
#include <cctype>

namespace hound::css {
namespace {

std::string trim(std::string_view s) {
  std::size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  std::size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

std::string lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

std::optional<int> parse_hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return std::nullopt;
}

// Split a selector string on whitespace into descendant parts.
std::vector<std::string_view> split_selector_parts(std::string_view s) {
  std::vector<std::string_view> parts;
  std::size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    if (i >= s.size()) break;
    std::size_t start = i;
    while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    parts.push_back(s.substr(start, i - start));
  }
  return parts;
}

bool is_selector_name_char(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ':';
}

// Parse one compound selector segment, e.g. "div.foo#bar".
void parse_simple_selector(std::string_view part, SimpleSelector& out) {
  std::size_t i = 0;
  while (i < part.size()) {
    const char c = part[i];
    if (c == '#') {
      ++i;
      const std::size_t start = i;
      while (i < part.size() && is_selector_name_char(part[i])) ++i;
      out.id = lower(part.substr(start, i - start));
    } else if (c == '.') {
      ++i;
      const std::size_t start = i;
      while (i < part.size() && is_selector_name_char(part[i])) ++i;
      out.class_ = lower(part.substr(start, i - start));
    } else if (is_selector_name_char(c)) {
      const std::size_t start = i;
      while (i < part.size() && is_selector_name_char(part[i])) ++i;
      out.tag = lower(part.substr(start, i - start));
    } else {
      // Combinator or unsupported char (>, +, ~, *, [, etc.) — consume and skip.
      ++i;
    }
  }
}

bool simple_matches(const SimpleSelector& s, const dom::Node& node) {
  if (node.type != dom::NodeType::Element) return false;
  if (!s.tag.empty() && s.tag != node.name) return false;
  if (!s.id.empty()) {
    if (const auto* id = dom::find_attr(node, "id")) {
      if (lower(*id) != s.id) return false;
    } else {
      return false;
    }
  }
  if (!s.class_.empty()) {
    if (const auto* cls = dom::find_attr(node, "class")) {
      // A node may have multiple space-separated classes.
      std::string_view remaining(*cls);
      bool found = false;
      while (!remaining.empty()) {
        const std::size_t sp = remaining.find(' ');
        const std::string_view tok =
            sp == std::string_view::npos ? remaining : remaining.substr(0, sp);
        if (lower(tok) == s.class_) {
          found = true;
          break;
        }
        if (sp == std::string_view::npos) break;
        remaining.remove_prefix(sp + 1);
      }
      if (!found) return false;
    } else {
      return false;
    }
  }
  return true;
}

} // namespace

std::optional<gfx::Color> parse_color(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v.empty()) return std::nullopt;
  if (v == "black") return gfx::rgb(0, 0, 0);
  if (v == "white") return gfx::rgb(255, 255, 255);
  if (v == "red") return gfx::rgb(220, 40, 40);
  if (v == "green") return gfx::rgb(40, 160, 60);
  if (v == "blue") return gfx::rgb(30, 95, 200);
  if (v == "gray" || v == "grey") return gfx::rgb(120, 120, 120);
  if (v == "transparent") return std::nullopt;

  if (v[0] == '#' && (v.size() == 7 || v.size() == 4)) {
    auto hex = [&](char c) -> int { return parse_hex_digit(c).value_or(0); };
    if (v.size() == 7) {
      return gfx::rgb(static_cast<std::uint8_t>(hex(v[1]) * 16 + hex(v[2])),
                      static_cast<std::uint8_t>(hex(v[3]) * 16 + hex(v[4])),
                      static_cast<std::uint8_t>(hex(v[5]) * 16 + hex(v[6])));
    }
    return gfx::rgb(static_cast<std::uint8_t>(hex(v[1]) * 17),
                    static_cast<std::uint8_t>(hex(v[2]) * 17),
                    static_cast<std::uint8_t>(hex(v[3]) * 17));
  }
  return std::nullopt;
}

std::optional<int> parse_px(std::string_view value) {
  std::string v = trim(value);
  if (v.size() > 2 && v.substr(v.size() - 2) == "px") {
    v = trim(v.substr(0, v.size() - 2));
  }
  if (v.empty()) return std::nullopt;
  for (char c : v) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
  }
  return std::stoi(v);
}

std::optional<int> parse_font_weight(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "normal") return 400;
  if (v == "bold") return 700;
  if (v == "bolder") return 700;
  if (v == "lighter") return 400;
  if (!v.empty() && std::all_of(v.begin(), v.end(),
                                [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
    return std::stoi(v);
  }
  return std::nullopt;
}

std::optional<gfx::Length> parse_length(std::string_view value) {
  const std::string v = trim(value);
  if (v.empty()) return std::nullopt;
  const std::string lv = lower(v);
  if (lv == "auto") {
    return gfx::Length{0.0, false, true};
  }
  bool percent = false;
  std::string num = lv;
  if (!num.empty() && num.back() == '%') {
    percent = true;
    num.pop_back();
  } else if (num.size() > 2 && num.substr(num.size() - 2) == "px") {
    num = num.substr(0, num.size() - 2);
  }
  if (num.empty()) return std::nullopt;
  for (char c : num) {
    if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.') return std::nullopt;
  }
  try {
    return gfx::Length{std::stod(num), percent, false};
  } catch (...) {
    return std::nullopt;
  }
}

Edges parse_edge_lengths(std::string_view value) {
  Edges e;
  std::vector<std::string_view> tokens;
  std::size_t pos = 0;
  while (pos < value.size()) {
    while (pos < value.size() && std::isspace(static_cast<unsigned char>(value[pos]))) ++pos;
    if (pos >= value.size()) break;
    const std::size_t start = pos;
    while (pos < value.size() && !std::isspace(static_cast<unsigned char>(value[pos]))) ++pos;
    tokens.push_back(value.substr(start, pos - start));
  }
  if (tokens.empty()) return e;
  auto one = [&](std::string_view tok) { return parse_length(tok); };
  switch (tokens.size()) {
    case 1: {
      auto l = one(tokens[0]);
      if (l) {
        e.top = *l;
        e.right = *l;
        e.bottom = *l;
        e.left = *l;
      }
      break;
    }
    case 2: {
      auto t = one(tokens[0]);
      auto b = one(tokens[1]);
      if (t && b) {
        e.top = *t;
        e.bottom = *t;
        e.right = *b;
        e.left = *b;
      }
      break;
    }
    case 3: {
      auto t = one(tokens[0]);
      auto lr = one(tokens[1]);
      auto b = one(tokens[2]);
      if (t && lr && b) {
        e.top = *t;
        e.right = *lr;
        e.left = *lr;
        e.bottom = *b;
      }
      break;
    }
    case 4: {
      auto t = one(tokens[0]);
      auto r = one(tokens[1]);
      auto b = one(tokens[2]);
      auto l = one(tokens[3]);
      if (t && r && b && l) {
        e.top = *t;
        e.right = *r;
        e.bottom = *b;
        e.left = *l;
      }
      break;
    }
  }
  return e;
}

std::optional<TextAlign> parse_text_align(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "left") return TextAlign::Left;
  if (v == "center") return TextAlign::Center;
  if (v == "right") return TextAlign::Right;
  return std::nullopt;
}

std::optional<gfx::Length> parse_line_height(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "normal") return std::nullopt;
  auto len = parse_length(v);
  if (!len) return std::nullopt;
  // A bare number (no px/% suffix) is a unitless multiplier of font size,
  // e.g. `line-height: 1.5`. parse_length would otherwise treat it as px.
  if (!len->percent && !len->is_auto && v.find("px") == std::string::npos &&
      v.find('%') == std::string::npos) {
    len->unitless = true;
  }
  return len;
}

std::string parse_font_family(std::string_view value) {
  const std::string v = trim(value);
  // Take the first family name, strip quotes.
  std::string out;
  for (char c : v) {
    if (c == ',' || c == ';') break;
    if (c == '"' || c == '\'') continue;
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

std::optional<Display> parse_display(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "block") return Display::Block;
  if (v == "inline") return Display::Inline;
  if (v == "inline-block") return Display::InlineBlock;
  if (v == "flex") return Display::Flex;
  if (v == "grid") return Display::Grid;
  if (v == "none") return Display::None;
  return std::nullopt;
}

std::optional<FlexDirection> parse_flex_direction(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "row") return FlexDirection::Row;
  if (v == "column") return FlexDirection::Column;
  // Reverse directions are parsed but treated as their non-reverse form.
  if (v == "row-reverse") return FlexDirection::Row;
  if (v == "column-reverse") return FlexDirection::Column;
  return std::nullopt;
}

std::optional<JustifyContent> parse_justify_content(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "flex-start" || v == "start" || v == "normal") return JustifyContent::FlexStart;
  if (v == "center") return JustifyContent::Center;
  if (v == "flex-end" || v == "end") return JustifyContent::FlexEnd;
  if (v == "space-between") return JustifyContent::SpaceBetween;
  if (v == "space-around" || v == "space-evenly") return JustifyContent::SpaceAround;
  return std::nullopt;
}

std::optional<AlignItems> parse_align_items(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "stretch" || v == "normal") return AlignItems::Stretch;
  if (v == "flex-start" || v == "start" || v == "self-start") return AlignItems::FlexStart;
  if (v == "center") return AlignItems::Center;
  if (v == "flex-end" || v == "end" || v == "self-end") return AlignItems::FlexEnd;
  return std::nullopt;  // baseline and others => stretch
}

std::optional<double> parse_number(std::string_view value) {
  const std::string v = trim(value);
  if (v.empty()) return std::nullopt;
  for (char c : v) {
    if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '+') {
      return std::nullopt;
    }
  }
  try {
    return std::stod(v);
  } catch (...) {
    return std::nullopt;
  }
}

std::optional<Float> parse_float(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "left") return Float::Left;
  if (v == "right") return Float::Right;
  if (v == "none" || v == "inherit" || v == "initial") return Float::None;
  return std::nullopt;
}

std::vector<Declaration> parse_declarations(std::string_view input) {
  std::vector<Declaration> out;
  std::size_t pos = 0;
  while (pos < input.size()) {
    const std::size_t end = input.find(';', pos);
    const auto part = input.substr(pos, end == std::string_view::npos ? input.size() - pos : end - pos);
    const auto colon = part.find(':');
    if (colon != std::string_view::npos) {
      Declaration d;
      d.property = lower(trim(part.substr(0, colon)));
      d.value = trim(part.substr(colon + 1));
      if (!d.property.empty()) out.push_back(std::move(d));
    }
    if (end == std::string_view::npos) break;
    pos = end + 1;
  }
  return out;
}

std::vector<Rule> parse_stylesheet(std::string_view input) {
  std::vector<Rule> rules;
  std::size_t pos = 0;
  int order = 0;
  while (pos < input.size()) {
    const auto open = input.find('{', pos);
    if (open == std::string_view::npos) break;
    const auto close = input.find('}', open + 1);
    if (close == std::string_view::npos) break;

    Rule rule;
    rule.order = order++;
    const auto parts = split_selector_parts(input.substr(pos, open - pos));
    for (const auto& part : parts) {
      SimpleSelector s;
      parse_simple_selector(part, s);
      if (!s.id.empty()) ++rule.selector.specificity_a;
      if (!s.class_.empty()) ++rule.selector.specificity_b;
      if (!s.tag.empty()) ++rule.selector.specificity_c;
      rule.selector.parts.push_back(std::move(s));
    }
    rule.declarations = parse_declarations(input.substr(open + 1, close - (open + 1)));
    if (!rule.selector.parts.empty() && !rule.declarations.empty()) {
      rules.push_back(std::move(rule));
    }
    pos = close + 1;
  }
  return rules;
}

bool selector_matches(const Selector& sel, const dom::Node& node) {
  if (sel.parts.empty()) return false;
  // The rightmost part must match the node itself.
  if (!simple_matches(sel.parts.back(), node)) return false;
  // Any remaining (ancestor) parts must match ancestors, right-to-left.
  const dom::Node* cur = node.parent;
  int idx = static_cast<int>(sel.parts.size()) - 2;
  while (cur && idx >= 0) {
    if (simple_matches(sel.parts[idx], *cur)) --idx;
    cur = cur->parent;
  }
  return idx < 0;
}

void apply_declaration(ComputedStyle& out, const Declaration& decl) {
  if (decl.property == "color") {
    if (auto c = parse_color(decl.value)) out.color = *c;
  } else if (decl.property == "font-size") {
    if (auto sz = parse_px(decl.value)) out.font_size_px = *sz;
  } else if (decl.property == "font-weight") {
    if (auto w = parse_font_weight(decl.value)) out.font_weight = *w;
  } else if (decl.property == "text-decoration") {
    const std::string v = lower(trim(decl.value));
    out.text_decoration_underline = (v == "underline");
  } else if (decl.property == "background-color") {
    if (auto c = parse_color(decl.value)) out.background_color = *c;
  } else if (decl.property == "width") {
    if (auto w = parse_length(decl.value)) out.width = *w;
  } else if (decl.property == "height") {
    if (auto h = parse_length(decl.value)) out.height = *h;
  } else if (decl.property == "margin") {
    out.margin = parse_edge_lengths(decl.value);
  } else if (decl.property == "margin-top") {
    if (auto v = parse_length(decl.value)) out.margin.top = *v;
  } else if (decl.property == "margin-right") {
    if (auto v = parse_length(decl.value)) out.margin.right = *v;
  } else if (decl.property == "margin-bottom") {
    if (auto v = parse_length(decl.value)) out.margin.bottom = *v;
  } else if (decl.property == "margin-left") {
    if (auto v = parse_length(decl.value)) out.margin.left = *v;
  } else if (decl.property == "padding") {
    out.padding = parse_edge_lengths(decl.value);
  } else if (decl.property == "padding-top") {
    if (auto v = parse_length(decl.value)) out.padding.top = *v;
  } else if (decl.property == "padding-right") {
    if (auto v = parse_length(decl.value)) out.padding.right = *v;
  } else if (decl.property == "padding-bottom") {
    if (auto v = parse_length(decl.value)) out.padding.bottom = *v;
  } else if (decl.property == "padding-left") {
    if (auto v = parse_length(decl.value)) out.padding.left = *v;
  } else if (decl.property == "border-width") {
    if (auto bw = parse_length(decl.value)) out.border_width = *bw;
  } else if (decl.property == "border-color") {
    if (auto c = parse_color(decl.value)) out.border_color = *c;
  } else if (decl.property == "text-align") {
    if (auto ta = parse_text_align(decl.value)) out.text_align = *ta;
  } else if (decl.property == "line-height") {
    out.line_height = parse_line_height(decl.value);
  } else if (decl.property == "font-family") {
    out.font_family = parse_font_family(decl.value);
  } else if (decl.property == "display") {
    if (auto d = parse_display(decl.value)) out.display = *d;
  } else if (decl.property == "flex-direction") {
    if (auto d = parse_flex_direction(decl.value)) out.flex_direction = *d;
  } else if (decl.property == "justify-content") {
    if (auto j = parse_justify_content(decl.value)) out.justify_content = *j;
  } else if (decl.property == "align-items") {
    if (auto a = parse_align_items(decl.value)) out.align_items = *a;
  } else if (decl.property == "gap") {
    // gap: <row> <column>?  — one value sets both axes.
    std::vector<std::string_view> parts;
    std::string_view v = decl.value;
    std::size_t i = 0;
    while (i < v.size()) {
      while (i < v.size() && std::isspace(static_cast<unsigned char>(v[i]))) ++i;
      if (i >= v.size()) break;
      const std::size_t start = i;
      while (i < v.size() && !std::isspace(static_cast<unsigned char>(v[i]))) ++i;
      parts.push_back(v.substr(start, i - start));
    }
    if (!parts.empty()) {
      if (auto g = parse_length(parts[0])) {
        out.row_gap = *g;
        out.column_gap = *g;
      }
      if (parts.size() >= 2) {
        if (auto g = parse_length(parts[1])) out.column_gap = *g;
      }
    }
  } else if (decl.property == "row-gap") {
    if (auto g = parse_length(decl.value)) out.row_gap = *g;
  } else if (decl.property == "column-gap") {
    if (auto g = parse_length(decl.value)) out.column_gap = *g;
  } else if (decl.property == "flex-grow") {
    if (auto n = parse_number(decl.value)) out.flex_grow = *n;
  } else if (decl.property == "flex") {
    // Shorthand `flex: <grow> <shrink> <basis>` — only grow is consumed here.
    std::string_view v = trim(decl.value);
    const std::size_t sp = v.find(' ');
    const std::string_view grow_tok = sp == std::string_view::npos ? v : v.substr(0, sp);
    if (auto n = parse_number(grow_tok)) out.flex_grow = *n;
  } else if (decl.property == "float") {
    if (auto f = parse_float(decl.value)) out.float_ = *f;
  }
  // NOTE: display:none is parsed but intentionally not honored from author
  // stylesheets: many sites hide content behind JS with display:none on
  // wrappers, and hound has no JS engine, so honoring it would blank pages.
}

ComputedStyle compute_style(const dom::Node& node,
                            const std::vector<Rule>& rules,
                            const ComputedStyle* parent) {
  ComputedStyle style;
  if (node.type != dom::NodeType::Element) {
    return style;
  }

  // Collect matching author rules.
  struct Match {
    int a, b, c, order;
    const Rule* rule;
  };
  std::vector<Match> matches;
  for (const auto& rule : rules) {
    if (selector_matches(rule.selector, node)) {
      matches.push_back({rule.selector.specificity_a, rule.selector.specificity_b,
                         rule.selector.specificity_c, rule.order, &rule});
    }
  }

  // Sort by specificity (desc) then document order (asc). Stable so ties keep
  // document order; later/higher specificity declarations overwrite earlier ones
  // when applied in sorted order.
  std::sort(matches.begin(), matches.end(),
            [](const Match& x, const Match& y) {
              if (x.a != y.a) return x.a > y.a;
              if (x.b != y.b) return x.b > y.b;
              if (x.c != y.c) return x.c > y.c;
              return x.order < y.order;
            });

  for (const auto& m : matches) {
    for (const auto& decl : m.rule->declarations) {
      apply_declaration(style, decl);
    }
  }

  // Inline style attribute has highest priority.
  if (const auto* inline_style = dom::find_attr(node, "style")) {
    for (const auto& decl : parse_declarations(*inline_style)) {
      apply_declaration(style, decl);
    }
  }

  // Inherit unset inheritable properties from parent.
  if (parent) {
    if (!style.color && parent->color) style.color = parent->color;
    if (!style.font_size_px && parent->font_size_px) style.font_size_px = parent->font_size_px;
    if (!style.font_weight && parent->font_weight) style.font_weight = parent->font_weight;
  }

  return style;
}

} // namespace hound::css
