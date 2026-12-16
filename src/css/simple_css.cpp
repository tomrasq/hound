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
    } else if (c == '*') {
      out.universal = true;
      ++i;
    } else if (is_selector_name_char(c)) {
      const std::size_t start = i;
      while (i < part.size() && is_selector_name_char(part[i])) ++i;
      out.tag = lower(part.substr(start, i - start));
    } else {
      // Combinator or unsupported char (>, +, ~, [, etc.) — consume and skip.
      ++i;
    }
  }
}

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto ca = static_cast<unsigned char>(a[i]);
    const auto cb = static_cast<unsigned char>(b[i]);
    if (std::tolower(ca) != std::tolower(cb)) return false;
  }
  return true;
}

bool has_class(std::string_view class_attr, std::string_view wanted) {
  std::size_t pos = 0;
  while (pos <= class_attr.size()) {
    while (pos < class_attr.size() && std::isspace(static_cast<unsigned char>(class_attr[pos]))) ++pos;
    if (pos >= class_attr.size()) return false;
    std::size_t end = pos;
    while (end < class_attr.size() && !std::isspace(static_cast<unsigned char>(class_attr[end]))) ++end;
    if (iequals(class_attr.substr(pos, end - pos), wanted)) return true;
    pos = end + 1;
  }
  return false;
}

bool simple_matches(const SimpleSelector& s, const dom::Node& node) {
  if (node.type != dom::NodeType::Element) return false;
  if (!s.tag.empty() && s.tag != node.name) return false;
  if (!s.id.empty()) {
    const auto* id = dom::find_attr(node, "id");
    if (!id || !iequals(*id, s.id)) return false;
  }
  if (!s.class_.empty()) {
    const auto* cls = dom::find_attr(node, "class");
    if (!cls || !has_class(*cls, s.class_)) return false;
  }
  return true;
}

} // namespace

static std::optional<std::uint8_t> parse_color_component(std::string_view tok) {
  std::string t = trim(tok);
  if (t.empty()) return std::nullopt;
  bool percent = false;
  if (t.back() == '%') { percent = true; t.pop_back(); }
  try {
    double v = std::stod(t);
    if (percent) v = v * 255.0 / 100.0;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return static_cast<std::uint8_t>(v);
  } catch (...) {
    return std::nullopt;
  }
}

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
  // Common named colors seen on real pages.
  if (v == "silver") return gfx::rgb(192, 192, 192);
  if (v == "lightgray" || v == "lightgrey") return gfx::rgb(211, 211, 211);
  if (v == "darkgray" || v == "darkgrey") return gfx::rgb(169, 169, 169);
  if (v == "navy") return gfx::rgb(0, 0, 128);
  if (v == "teal") return gfx::rgb(0, 128, 128);
  if (v == "orange") return gfx::rgb(255, 165, 0);
  if (v == "yellow") return gfx::rgb(255, 255, 0);
  if (v == "purple") return gfx::rgb(128, 0, 128);
  if (v == "maroon") return gfx::rgb(128, 0, 0);
  if (v == "olive") return gfx::rgb(128, 128, 0);
  if (v == "aqua" || v == "cyan") return gfx::rgb(0, 255, 255);
  if (v == "fuchsia" || v == "magenta") return gfx::rgb(255, 0, 255);
  if (v == "inherit" || v == "initial" || v == "unset" || v == "currentcolor") return std::nullopt;

  if (v[0] == '#' && (v.size() == 7 || v.size() == 4 || v.size() == 9 || v.size() == 5)) {
    auto hex = [&](char c) -> int { return parse_hex_digit(c).value_or(0); };
    if (v.size() == 7) {
      return gfx::rgb(static_cast<std::uint8_t>(hex(v[1]) * 16 + hex(v[2])),
                      static_cast<std::uint8_t>(hex(v[3]) * 16 + hex(v[4])),
                      static_cast<std::uint8_t>(hex(v[5]) * 16 + hex(v[6])));
    }
    if (v.size() == 9) { // #RRGGBBAA
      return gfx::Color{static_cast<std::uint8_t>(hex(v[1]) * 16 + hex(v[2])),
                        static_cast<std::uint8_t>(hex(v[3]) * 16 + hex(v[4])),
                        static_cast<std::uint8_t>(hex(v[5]) * 16 + hex(v[6])),
                        static_cast<std::uint8_t>(hex(v[7]) * 16 + hex(v[8]))};
    }
    if (v.size() == 5) { // #RGBA
      return gfx::Color{static_cast<std::uint8_t>(hex(v[1]) * 17),
                        static_cast<std::uint8_t>(hex(v[2]) * 17),
                        static_cast<std::uint8_t>(hex(v[3]) * 17),
                        static_cast<std::uint8_t>(hex(v[4]) * 17)};
    }
    return gfx::rgb(static_cast<std::uint8_t>(hex(v[1]) * 17),
                    static_cast<std::uint8_t>(hex(v[2]) * 17),
                    static_cast<std::uint8_t>(hex(v[3]) * 17));
  }

  // rgb() / rgba()
  if ((v.rfind("rgb(", 0) == 0 || v.rfind("rgba(", 0) == 0) && v.back() == ')') {
    const auto lp = v.find('(');
    std::string inner = v.substr(lp + 1, v.size() - lp - 2);
    // Support both comma and space separated forms.
    for (auto& c : inner) if (c == ',' || c == '/') c = ' ';
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < inner.size()) {
      while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
      if (i >= inner.size()) break;
      std::size_t start = i;
      while (i < inner.size() && !std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
      parts.push_back(inner.substr(start, i - start));
    }
    if (parts.size() >= 3) {
      auto r = parse_color_component(parts[0]);
      auto g = parse_color_component(parts[1]);
      auto b = parse_color_component(parts[2]);
      if (r && g && b) {
        std::uint8_t a = 255;
        if (parts.size() >= 4) {
          try {
            double av = std::stod(parts[3]);
            if (av <= 1.0) av = av * 255.0; // alpha as 0..1
            if (av < 0) av = 0;
            if (av > 255) av = 255;
            a = static_cast<std::uint8_t>(av);
          } catch (...) {}
        }
        return gfx::Color{*r, *g, *b, a};
      }
    }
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

std::optional<BorderStyle> parse_border_style(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "solid") return BorderStyle::Solid;
  if (v == "dashed") return BorderStyle::Dashed;
  if (v == "dotted") return BorderStyle::Dotted;
  if (v == "double") return BorderStyle::Double;
  if (v == "none" || v == "hidden") return BorderStyle::None;
  return std::nullopt;
}

std::optional<ListStyleType> parse_list_style_type(std::string_view value) {
  const std::string v = lower(trim(value));
  if (v == "none") return ListStyleType::None;
  if (v == "disc") return ListStyleType::Disc;
  if (v == "circle") return ListStyleType::Circle;
  if (v == "square") return ListStyleType::Square;
  if (v == "decimal" || v == "decimal-leading-zero") return ListStyleType::Decimal;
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

    // Skip @-rules (e.g. @media, @keyframes) by dropping their block for now.
    std::string_view prelude = input.substr(pos, open - pos);
    std::string_view prelude_trimmed = prelude;
    while (!prelude_trimmed.empty() && std::isspace(static_cast<unsigned char>(prelude_trimmed.front())))
      prelude_trimmed.remove_prefix(1);
    if (!prelude_trimmed.empty() && prelude_trimmed.front() == '@') {
      // Naive skip: for @media/@supports we should parse inner rules, but we
      // don't support them yet. Skip the whole block.
      // Try to handle nested braces for @media.
      int depth = 1;
      std::size_t p = open + 1;
      while (p < input.size() && depth > 0) {
        if (input[p] == '{') ++depth;
        else if (input[p] == '}') --depth;
        ++p;
      }
      pos = p;
      continue;
    }

    const auto decls = parse_declarations(input.substr(open + 1, close - (open + 1)));
    if (!decls.empty()) {
      // Split selectors by comma.
      std::size_t start = 0;
      while (start <= prelude.size()) {
        std::size_t comma = prelude.find(',', start);
        std::string_view sel_str = (comma == std::string_view::npos)
                                       ? prelude.substr(start)
                                       : prelude.substr(start, comma - start);
        Rule rule;
        rule.order = order++;
        const auto parts = split_selector_parts(sel_str);
        for (const auto& part : parts) {
          SimpleSelector s;
          parse_simple_selector(part, s);
          // Skip empty selectors (can happen from malformed CSS)
          if (s.tag.empty() && s.id.empty() && s.class_.empty() && !s.universal) continue;
          if (!s.id.empty()) ++rule.selector.specificity_a;
          if (!s.class_.empty()) ++rule.selector.specificity_b;
          if (!s.tag.empty()) ++rule.selector.specificity_c;
          rule.selector.parts.push_back(std::move(s));
        }
        rule.declarations = decls;
        if (!rule.selector.parts.empty()) {
          rules.push_back(std::move(rule));
        }
        if (comma == std::string_view::npos) break;
        start = comma + 1;
      }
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

std::vector<std::string_view> split_ws(std::string_view value) {
  std::vector<std::string_view> out;
  std::size_t i = 0;
  while (i < value.size()) {
    while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i]))) ++i;
    if (i >= value.size()) break;
    const std::size_t start = i;
    while (i < value.size() && !std::isspace(static_cast<unsigned char>(value[i]))) ++i;
    out.push_back(value.substr(start, i - start));
  }
  return out;
}

template <typename EdgeSet, typename Parse>
void assign_edges(EdgeSet& out, std::string_view value, Parse parse) {
  const auto parts = split_ws(value);
  if (parts.empty()) return;
  if (parts.size() == 1) {
    if (auto v = parse(parts[0])) {
      out.top = out.right = out.bottom = out.left = *v;
    }
    return;
  }
  if (auto top = parse(parts[0])) out.top = *top;
  if (parts.size() >= 2) {
    if (auto lr = parse(parts[1])) out.right = out.left = *lr;
  }
  if (parts.size() >= 3) {
    if (auto bottom = parse(parts[2])) out.bottom = *bottom;
  }
  if (parts.size() >= 4) {
    if (auto left = parse(parts[3])) out.left = *left;
  }
}

EdgeValues<gfx::Color> parse_edge_colors(std::string_view value) {
  EdgeValues<gfx::Color> e;
  assign_edges(e, value, [](std::string_view tok) { return parse_color(tok); });
  return e;
}

EdgeValues<BorderStyle> parse_edge_styles(std::string_view value) {
  EdgeValues<BorderStyle> e;
  assign_edges(e, value, [](std::string_view tok) { return parse_border_style(tok); });
  return e;
}

void apply_declaration(ComputedStyle& out, const Declaration& decl) {
  if (decl.property == "color") {
    if (auto c = parse_color(decl.value)) out.color = *c;
  } else if (decl.property == "font-size") {
    if (auto sz = parse_px(decl.value)) out.font_size_px = *sz;
  } else if (decl.property == "font-weight") {
    if (auto w = parse_font_weight(decl.value)) out.font_weight = *w;
  } else if (decl.property == "text-decoration" || decl.property == "text-decoration-line") {
    const std::string v = lower(trim(decl.value));
    out.text_decoration_explicit = true;
    out.text_decoration_underline = false;
    out.text_decoration_line_through = false;
    if (v.find("none") != std::string::npos) {
      // Explicit none cancels decorations inherited from ancestors.
    } else {
      out.text_decoration_underline = v.find("underline") != std::string::npos;
      out.text_decoration_line_through = v.find("line-through") != std::string::npos;
    }
  } else if (decl.property == "background-color") {
    if (auto c = parse_color(decl.value)) out.background_color = *c;
  } else if (decl.property == "background") {
    // Shorthand: try to extract a color. Ignore images/gradients for now.
    const std::string v = lower(trim(decl.value));
    if (auto c = parse_color(v)) {
      out.background_color = *c;
    } else {
      // Scan tokens for a color (handles "background: #fff url(...)" etc.)
      std::size_t i = 0;
      while (i < v.size()) {
        while (i < v.size() && std::isspace(static_cast<unsigned char>(v[i]))) ++i;
        if (i >= v.size()) break;
        std::size_t start = i;
        // skip url(...)
        if (v.compare(i, 4, "url(") == 0) {
          auto close = v.find(')', i);
          i = (close == std::string::npos) ? v.size() : close + 1;
          continue;
        }
        while (i < v.size() && !std::isspace(static_cast<unsigned char>(v[i]))) ++i;
        auto tok = v.substr(start, i - start);
        if (auto c = parse_color(tok)) { out.background_color = *c; break; }
      }
    }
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
    const Edges e = parse_edge_lengths(decl.value);
    out.border_widths = e;
    if (e.top) out.border_width = *e.top;
  } else if (decl.property == "border-top-width" ||
             decl.property == "border-right-width" ||
             decl.property == "border-bottom-width" ||
             decl.property == "border-left-width") {
    if (auto w = parse_length(decl.value)) {
      if (decl.property == "border-top-width") out.border_widths.top = *w;
      else if (decl.property == "border-right-width") out.border_widths.right = *w;
      else if (decl.property == "border-bottom-width") out.border_widths.bottom = *w;
      else out.border_widths.left = *w;
    }
  } else if (decl.property == "border-color") {
    const auto e = parse_edge_colors(decl.value);
    out.border_colors = e;
    if (e.top) out.border_color = *e.top;
  } else if (decl.property == "border-top-color" ||
             decl.property == "border-right-color" ||
             decl.property == "border-bottom-color" ||
             decl.property == "border-left-color") {
    if (auto c = parse_color(decl.value)) {
      if (decl.property == "border-top-color") out.border_colors.top = *c;
      else if (decl.property == "border-right-color") out.border_colors.right = *c;
      else if (decl.property == "border-bottom-color") out.border_colors.bottom = *c;
      else out.border_colors.left = *c;
    }
  } else if (decl.property == "border-style") {
    out.border_styles = parse_edge_styles(decl.value);
  } else if (decl.property == "border-top-style" ||
             decl.property == "border-right-style" ||
             decl.property == "border-bottom-style" ||
             decl.property == "border-left-style") {
    if (auto st = parse_border_style(decl.value)) {
      if (decl.property == "border-top-style") out.border_styles.top = *st;
      else if (decl.property == "border-right-style") out.border_styles.right = *st;
      else if (decl.property == "border-bottom-style") out.border_styles.bottom = *st;
      else out.border_styles.left = *st;
    }
  } else if (decl.property == "border" || decl.property == "border-top" ||
             decl.property == "border-right" || decl.property == "border-bottom" ||
             decl.property == "border-left") {
    // Shorthand: <width> <style> <color> in any order.
    const std::string v = lower(trim(decl.value));
    std::optional<gfx::Length> width;
    std::optional<BorderStyle> style;
    std::optional<gfx::Color> color;
    if (v == "none" || v == "hidden") {
      width = gfx::Length{0.0, false, false};
      style = BorderStyle::None;
    } else if (v != "0") {
      for (const auto& tok : split_ws(v)) {
        if (auto st = parse_border_style(tok)) { style = *st; continue; }
        if (auto c = parse_color(tok)) { color = *c; continue; }
        if (auto w = parse_length(tok)) {
          if (!w->is_auto) width = *w;
        }
      }
      if (style && *style != BorderStyle::None && !width) {
        width = gfx::Length{1.0, false, false};
      }
    } else {
      width = gfx::Length{0.0, false, false};
    }

    auto apply_side = [&](Side side) {
      auto& w = side == Side::Top ? out.border_widths.top
              : side == Side::Right ? out.border_widths.right
              : side == Side::Bottom ? out.border_widths.bottom
                                     : out.border_widths.left;
      auto& c = side == Side::Top ? out.border_colors.top
              : side == Side::Right ? out.border_colors.right
              : side == Side::Bottom ? out.border_colors.bottom
                                     : out.border_colors.left;
      auto& st = side == Side::Top ? out.border_styles.top
               : side == Side::Right ? out.border_styles.right
               : side == Side::Bottom ? out.border_styles.bottom
                                      : out.border_styles.left;
      if (width) w = *width;
      if (color) c = *color;
      if (style) st = *style;
    };
    if (decl.property == "border") {
      apply_side(Side::Top);
      apply_side(Side::Right);
      apply_side(Side::Bottom);
      apply_side(Side::Left);
      if (width) out.border_width = *width;
      if (color) out.border_color = *color;
    } else if (decl.property == "border-top") apply_side(Side::Top);
    else if (decl.property == "border-right") apply_side(Side::Right);
    else if (decl.property == "border-bottom") apply_side(Side::Bottom);
    else apply_side(Side::Left);
  } else if (decl.property == "list-style-type") {
    if (auto type = parse_list_style_type(decl.value)) out.list_style_type = *type;
  } else if (decl.property == "list-style") {
    // Shorthand: accept a recognized type token; image/position are deferred.
    for (const auto& tok : split_ws(decl.value)) {
      if (auto type = parse_list_style_type(tok)) {
        out.list_style_type = *type;
        break;
      }
    }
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

const std::optional<gfx::Length>* side_length(const Edges& edges, Side side) {
  switch (side) {
    case Side::Top: return &edges.top;
    case Side::Right: return &edges.right;
    case Side::Bottom: return &edges.bottom;
    case Side::Left: return &edges.left;
  }
  return nullptr;
}

template <typename T>
const std::optional<T>* side_value(const EdgeValues<T>& edges, Side side) {
  switch (side) {
    case Side::Top: return &edges.top;
    case Side::Right: return &edges.right;
    case Side::Bottom: return &edges.bottom;
    case Side::Left: return &edges.left;
  }
  return nullptr;
}

int border_width(const ComputedStyle& style, Side side, int containing_width,
                 int fallback) {
  const auto* edge = side_length(style.border_widths, side);
  const auto* len = (edge && *edge) ? edge : &style.border_width;
  if (!len || !*len || (*len)->is_auto) return fallback;
  if ((*len)->percent) return static_cast<int>(containing_width * (*len)->value / 100.0);
  return static_cast<int>((*len)->value);
}

std::optional<gfx::Color> border_color(const ComputedStyle& style, Side side) {
  const auto* edge = side_value(style.border_colors, side);
  if (edge && *edge) return *edge;
  return style.border_color;
}

BorderStyle border_style(const ComputedStyle& style, Side side) {
  const auto* edge = side_value(style.border_styles, side);
  if (edge && *edge) return **edge;
  return BorderStyle::Solid;
}

StyleIndex::StyleIndex(const std::vector<Rule>& rules) : rules_(&rules) {
  for (std::size_t i = 0; i < rules.size(); ++i) {
    const auto& parts = rules[i].selector.parts;
    if (parts.empty()) continue;
    const auto& sel = parts.back();
    bool indexed = false;
    if (!sel.tag.empty()) { by_tag_[sel.tag].push_back(i); indexed = true; }
    if (!sel.id.empty()) { by_id_[sel.id].push_back(i); indexed = true; }
    if (!sel.class_.empty()) { by_class_[sel.class_].push_back(i); indexed = true; }
    if (!indexed || sel.universal) universal_.push_back(i);
  }
}

ComputedStyle StyleIndex::compute(const dom::Node& node,
                                  const ComputedStyle* parent) const {
  ComputedStyle style;
  if (node.type != dom::NodeType::Element) {
    return style;
  }

  // Candidate rules are indexed by the rightmost compound selector, which
  // must match the node itself. This avoids scanning every rule for every
  // element on real pages with thousands of CSS rules.
  std::vector<std::size_t> candidates;
  auto add = [&](const auto& map, const std::string& key) {
    auto it = map.find(key);
    if (it != map.end()) {
      candidates.insert(candidates.end(), it->second.begin(), it->second.end());
    }
  };
  add(by_tag_, node.name);
  if (const auto* id = dom::find_attr(node, "id")) add(by_id_, lower(*id));
  if (const auto* cls = dom::find_attr(node, "class")) {
    std::string_view remaining(*cls);
    while (!remaining.empty()) {
      const std::size_t sp = remaining.find(' ');
      const std::string_view tok =
          sp == std::string_view::npos ? remaining : remaining.substr(0, sp);
      if (!tok.empty()) add(by_class_, lower(tok));
      if (sp == std::string_view::npos) break;
      remaining.remove_prefix(sp + 1);
    }
  }
  candidates.insert(candidates.end(), universal_.begin(), universal_.end());
  std::sort(candidates.begin(), candidates.end());
  candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

  // Collect matching author rules.
  struct Match {
    int a, b, c, order;
    const Rule* rule;
  };
  std::vector<Match> matches;
  for (std::size_t idx : candidates) {
    const auto& rule = (*rules_)[idx];
    if (!selector_matches(rule.selector, node)) continue;
    matches.push_back({rule.selector.specificity_a, rule.selector.specificity_b,
                       rule.selector.specificity_c, rule.order, &rule});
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
    if (!style.list_style_type && parent->list_style_type)
      style.list_style_type = parent->list_style_type;
    if (!style.text_decoration_explicit && parent->text_decoration_explicit) {
      style.text_decoration_underline = parent->text_decoration_underline;
      style.text_decoration_line_through = parent->text_decoration_line_through;
      style.text_decoration_explicit = true;
    }
  }

  return style;
}

ComputedStyle compute_style(const dom::Node& node,
                            const std::vector<Rule>& rules,
                            const ComputedStyle* parent) {
  return StyleIndex(rules).compute(node, parent);
}

} // namespace hound::css
