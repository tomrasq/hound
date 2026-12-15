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
  while (pos < input.size()) {
    const auto open = input.find('{', pos);
    if (open == std::string_view::npos) break;
    const auto close = input.find('}', open + 1);
    if (close == std::string_view::npos) break;

    Rule rule;
    rule.selector = lower(trim(input.substr(pos, open - pos)));
    rule.declarations = parse_declarations(input.substr(open + 1, close - (open + 1)));
    if (!rule.selector.empty() && !rule.declarations.empty()) {
      rules.push_back(std::move(rule));
    }
    pos = close + 1;
  }
  return rules;
}

} // namespace hound::css
