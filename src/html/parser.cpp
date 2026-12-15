#include "html/parser.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hound::html {
namespace {

bool starts_with_ci(std::string_view value, std::string_view prefix) {
  if (value.size() < prefix.size()) {
    return false;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    const auto a = static_cast<unsigned char>(value[i]);
    const auto b = static_cast<unsigned char>(prefix[i]);
    if (std::tolower(a) != std::tolower(b)) {
      return false;
    }
  }
  return true;
}

std::string to_lower(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return out;
}

bool is_void_element(const std::string& name) {
  return name == "br" || name == "hr" || name == "img" || name == "meta" || name == "link" ||
         name == "input";
}

bool is_raw_text_element(const std::string& name) {
  return name == "script" || name == "style";
}

std::string decode_entities(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] != '&') {
      out.push_back(input[i]);
      continue;
    }
    const std::size_t semi = input.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 32) {
      out.push_back(input[i]);
      continue;
    }
    const auto ent = input.substr(i + 1, semi - (i + 1));
    if (ent == "amp") { out.push_back('&'); i = semi; continue; }
    if (ent == "lt") { out.push_back('<'); i = semi; continue; }
    if (ent == "gt") { out.push_back('>'); i = semi; continue; }
    if (ent == "quot") { out.push_back('"'); i = semi; continue; }
    if (ent == "apos" || ent == "#39") { out.push_back('\''); i = semi; continue; }
    if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
    if (!ent.empty() && ent[0] == '#') {
      std::uint32_t cp = 0;
      bool ok = false;
      if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
        ok = true;
        for (std::size_t k = 2; k < ent.size(); ++k) {
          char c = ent[k];
          unsigned v;
          if (c >= '0' && c <= '9') v = c - '0';
          else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
          else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
          else { ok = false; break; }
          cp = (cp << 4) | v;
        }
      } else {
        ok = true;
        for (std::size_t k = 1; k < ent.size(); ++k) {
          char c = ent[k];
          if (c < '0' || c > '9') { ok = false; break; }
          cp = cp * 10 + static_cast<unsigned>(c - '0');
        }
      }
      if (ok && cp > 0) {
        // Encode as UTF-8
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
          out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
          out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
          out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
          out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
          out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
          out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
          out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
          out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
          out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        i = semi;
        continue;
      }
    }
    out.push_back(input[i]);
  }
  return out;
}

void append_text(dom::Node& parent, std::string text) {
  if (text.empty()) {
    return;
  }
  text = decode_entities(text);
  if (text.empty()) {
    return;
  }
  if (!parent.children.empty() && parent.children.back()->type == dom::NodeType::Text) {
    parent.children.back()->text += text;
    return;
  }
  parent.children.push_back(dom::make_text_ptr(std::move(text)));
}

std::size_t skip_spaces(std::string_view input, std::size_t pos) {
  while (pos < input.size() && std::isspace(static_cast<unsigned char>(input[pos]))) {
    ++pos;
  }
  return pos;
}

std::size_t parse_name_end(std::string_view input, std::size_t pos) {
  std::size_t end = pos;
  while (end < input.size()) {
    const unsigned char c = static_cast<unsigned char>(input[end]);
    if (std::isalnum(c) || c == '-' || c == '_' || c == ':') {
      ++end;
      continue;
    }
    break;
  }
  return end;
}

std::string parse_attr_value(std::string_view input, std::size_t& pos) {
  if (pos >= input.size()) {
    return {};
  }
  const char quote = input[pos];
  if (quote == '"' || quote == '\'') {
    ++pos;
    const std::size_t start = pos;
    while (pos < input.size() && input[pos] != quote) {
      ++pos;
    }
    std::string value(input.substr(start, pos - start));
    if (pos < input.size()) {
      ++pos;
    }
    return value;
  }

  const std::size_t start = pos;
  while (pos < input.size()) {
    const unsigned char c = static_cast<unsigned char>(input[pos]);
    if (std::isspace(c) || c == '>' || c == '/') {
      break;
    }
    ++pos;
  }
  return std::string(input.substr(start, pos - start));
}

void parse_attributes(std::string_view input, std::size_t& pos, dom::Node& element) {
  while (pos < input.size()) {
    pos = skip_spaces(input, pos);
    if (pos >= input.size()) {
      return;
    }
    if (input[pos] == '>') {
      return;
    }
    if (input[pos] == '/' && pos + 1 < input.size() && input[pos + 1] == '>') {
      return;
    }

    const std::size_t name_end = parse_name_end(input, pos);
    if (name_end == pos) {
      ++pos;
      continue;
    }

    std::string name = to_lower(input.substr(pos, name_end - pos));
    pos = skip_spaces(input, name_end);
    std::string value;
    if (pos < input.size() && input[pos] == '=') {
      ++pos;
      pos = skip_spaces(input, pos);
      value = parse_attr_value(input, pos);
    }
    element.attributes.emplace_back(std::move(name), std::move(value));
  }
}

std::size_t find_tag_end(std::string_view input, std::size_t pos) {
  bool in_quote = false;
  char quote = 0;
  while (pos < input.size()) {
    const char c = input[pos];
    if (in_quote) {
      if (c == quote) {
        in_quote = false;
      }
      ++pos;
      continue;
    }
    if (c == '"' || c == '\'') {
      in_quote = true;
      quote = c;
      ++pos;
      continue;
    }
    if (c == '>') {
      return pos;
    }
    ++pos;
  }
  return std::string_view::npos;
}

std::size_t find_raw_text_end(std::string_view input, std::size_t pos, const std::string& tag_name) {
  const std::string needle = "</" + tag_name;
  for (std::size_t i = pos; i < input.size(); ++i) {
    if (input[i] == '<' && starts_with_ci(input.substr(i), needle)) {
      return i;
    }
  }
  return input.size();
}

struct TagInfo {
  std::string name;
  bool closing = false;
  bool self_closing = false;
  std::vector<std::pair<std::string, std::string>> attributes;
};

TagInfo parse_tag(std::string_view tag_content) {
  TagInfo info;
  std::size_t pos = skip_spaces(tag_content, 0);
  if (pos < tag_content.size() && tag_content[pos] == '/') {
    info.closing = true;
    pos = skip_spaces(tag_content, pos + 1);
  }

  const std::size_t name_end = parse_name_end(tag_content, pos);
  info.name = to_lower(tag_content.substr(pos, name_end - pos));
  pos = name_end;

  if (!info.closing) {
    dom::Node tmp = dom::make_element(info.name);
    parse_attributes(tag_content, pos, tmp);
    info.attributes = std::move(tmp.attributes);
    pos = skip_spaces(tag_content, pos);
    info.self_closing = (pos < tag_content.size() && tag_content[pos] == '/');
  }
  return info;
}

void pop_to_matching(std::vector<dom::Node*>& stack, const std::string& name) {
  for (std::size_t i = stack.size(); i > 1; --i) {
    if (stack[i - 1]->name == name) {
      while (stack.size() >= i) {
        stack.pop_back();
      }
      return;
    }
  }
}

void push_child(std::vector<dom::Node*>& stack, std::unique_ptr<dom::Node> child) {
  child->parent = stack.back();
  stack.back()->children.push_back(std::move(child));
}

} // namespace

dom::Node parse(std::string_view input) {
  dom::Node document = dom::make_document();
  std::vector<dom::Node*> stack;
  stack.push_back(&document);

  std::size_t pos = 0;
  while (pos < input.size()) {
    if (input[pos] != '<') {
      const std::size_t next = input.find('<', pos);
      const auto text = std::string(
          input.substr(pos, next == std::string_view::npos ? input.size() - pos : next - pos));
      append_text(*stack.back(), text);
      if (next == std::string_view::npos) {
        break;
      }
      pos = next;
      continue;
    }

    if (starts_with_ci(input.substr(pos), "<!--")) {
      const std::size_t end = input.find("-->", pos + 4);
      pos = (end == std::string_view::npos) ? input.size() : end + 3;
      continue;
    }
    if (starts_with_ci(input.substr(pos), "<!")) {
      const std::size_t end = input.find('>', pos + 2);
      pos = (end == std::string_view::npos) ? input.size() : end + 1;
      continue;
    }

    const std::size_t tag_end = find_tag_end(input, pos + 1);
    if (tag_end == std::string_view::npos) {
      append_text(*stack.back(), std::string(input.substr(pos)));
      break;
    }

    const TagInfo tag = parse_tag(input.substr(pos + 1, tag_end - (pos + 1)));
    pos = tag_end + 1;

    if (tag.name.empty()) {
      continue;
    }
    if (tag.closing) {
      pop_to_matching(stack, tag.name);
      continue;
    }

    auto element = dom::make_element_ptr(tag.name);
    element->attributes = tag.attributes;

    if (tag.self_closing || is_void_element(tag.name)) {
      push_child(stack, std::move(element));
      continue;
    }

    if (is_raw_text_element(tag.name)) {
      const std::size_t raw_end = find_raw_text_end(input, pos, tag.name);
      if (raw_end > pos) {
        element->children.push_back(
            dom::make_text_ptr(std::string(input.substr(pos, raw_end - pos))));
      }
      pos = raw_end;
      if (pos < input.size() && input[pos] == '<') {
        const std::size_t close_end = find_tag_end(input, pos + 1);
        if (close_end != std::string_view::npos) {
          pos = close_end + 1;
        }
      }
      push_child(stack, std::move(element));
      continue;
    }

    push_child(stack, std::move(element));
    stack.push_back(stack.back()->children.back().get());
  }

  return document;
}

} // namespace hound::html
