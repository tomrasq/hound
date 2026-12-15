#include "layout/document_layout.h"

#include <cctype>
#include <string_view>

#include "css/simple_css.h"

namespace hound::layout {
namespace {

bool is_block(const std::string& name) {
  return name == "html" || name == "body" || name == "main" || name == "section" ||
         name == "article" || name == "header" || name == "footer" || name == "nav" ||
         name == "div" || name == "p" || name == "pre" || name == "ul" || name == "ol" ||
         name == "li" || name == "h1" || name == "h2" || name == "h3" || name == "h4" ||
         name == "h5" || name == "h6" || name == "hr" || name == "br" || name == "title";
}

bool is_heading(const std::string& name) {
  return name == "h1" || name == "h2" || name == "h3" || name == "h4" || name == "h5" ||
         name == "h6";
}

bool is_hidden(const std::string& name) {
  return name == "script" || name == "style" || name == "head" || name == "meta" || name == "link";
}

std::string collapse_whitespace(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  bool last_space = true; // trim leading
  for (char c : input) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isspace(uc)) {
      if (!last_space) {
        out.push_back(' ');
        last_space = true;
      }
      continue;
    }
    out.push_back(c);
    last_space = false;
  }
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

void flush_text(DocumentLayout& layout, std::string& buffer, LineKind kind, int indent,
                 const std::string& href = {}, std::optional<gfx::Color> color = std::nullopt,
                 std::optional<int> font_size_px = std::nullopt) {
  const std::string collapsed = collapse_whitespace(buffer);
  buffer.clear();
  if (collapsed.empty()) {
    return;
  }
  layout.lines.push_back(Line{kind, collapsed, indent, href, color, font_size_px});
}

void collect_title(const dom::Node& node, std::string& title, bool in_title) {
  if (node.type == dom::NodeType::Text && in_title) {
    title += node.text;
    return;
  }
  if (node.type != dom::NodeType::Element && node.type != dom::NodeType::Document) {
    return;
  }
  const bool next_in_title = in_title || node.name == "title";
  for (const auto& child : node.children) {
    collect_title(*child, title, next_in_title);
  }
}

void collect_style_rules(const dom::Node& node, std::vector<css::Rule>& rules) {
  if (node.type == dom::NodeType::Element && node.name == "style") {
    std::string css_text;
    for (const auto& child : node.children) {
      if (child->type == dom::NodeType::Text) {
        css_text += child->text;
      }
    }
    auto parsed = css::parse_stylesheet(css_text);
    rules.insert(rules.end(), parsed.begin(), parsed.end());
  }
  for (const auto& child : node.children) {
    collect_style_rules(*child, rules);
  }
}

css::ComputedStyle compute_style(const dom::Node& node, const std::vector<css::Rule>& rules) {
  css::ComputedStyle style;
  if (node.type != dom::NodeType::Element) {
    return style;
  }

  for (const auto& rule : rules) {
    if (rule.selector == node.name) {
      for (const auto& decl : rule.declarations) {
        if (decl.property == "color") style.color = css::parse_color(decl.value);
        if (decl.property == "font-size") style.font_size_px = css::parse_px(decl.value);
        if (decl.property == "display" && decl.value == "none") style.display_none = true;
      }
    }
  }

  if (const auto* inline_style = dom::find_attr(node, "style")) {
    for (const auto& decl : css::parse_declarations(*inline_style)) {
      if (decl.property == "color") style.color = css::parse_color(decl.value);
      if (decl.property == "font-size") style.font_size_px = css::parse_px(decl.value);
      if (decl.property == "display" && decl.value == "none") style.display_none = true;
    }
  }

  return style;
}

struct WalkState {
  LineKind current_kind = LineKind::Text;
  int indent = 0;
  std::string text_buffer;
  std::string href;
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
};

void emit_spacer(DocumentLayout& layout) {
  if (layout.lines.empty()) {
    return;
  }
  if (layout.lines.back().kind == LineKind::Spacer) {
    return;
  }
  layout.lines.push_back(Line{LineKind::Spacer, {}, 0, {}, std::nullopt, std::nullopt});
}

void walk(const dom::Node& node, DocumentLayout& layout, WalkState& state,
          const std::vector<css::Rule>& rules) {
  if (node.type == dom::NodeType::Text) {
    state.text_buffer += node.text;
    return;
  }
  if (node.type != dom::NodeType::Element && node.type != dom::NodeType::Document) {
    return;
  }
  if (node.type == dom::NodeType::Element && is_hidden(node.name)) {
    // But still collect style rules? no, hidden.
    return;
  }

  const css::ComputedStyle computed = (node.type == dom::NodeType::Element)
                                          ? compute_style(node, rules)
                                          : css::ComputedStyle{};
  // Many sites hide <body> until JS runs; ignore that when JS is not executing.
  const bool allow_display_none = !(node.name == "body" || node.name == "html");
  if (computed.display_none && allow_display_none) {
    return;
  }

  const bool block = (node.type == dom::NodeType::Element) && is_block(node.name);
  const bool heading = (node.type == dom::NodeType::Element) && is_heading(node.name);
  const bool list_item = node.name == "li";
  const bool link = node.name == "a";
  const bool hr = node.name == "hr";
  const bool br = node.name == "br";

  if (block) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.color, state.font_size_px);
  }

  if (hr) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.color, state.font_size_px);
    layout.lines.push_back(Line{LineKind::Rule, {}, 0, {}, std::nullopt, std::nullopt});
    return;
  }
  if (br) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.color, state.font_size_px);
    return;
  }

  WalkState local = state;
  if (computed.color) local.color = computed.color;
  if (computed.font_size_px) local.font_size_px = computed.font_size_px;
  if (heading) {
    local.current_kind = LineKind::Heading;
  } else if (link) {
    local.current_kind = LineKind::Link;
    if (const auto* href = dom::find_attr(node, "href")) {
      local.href = *href;
    }
  }
  if (list_item) {
    local.indent = state.indent + 1;
  }

  if (list_item) {
    // Prefix marker.
    local.text_buffer += "- ";
  }

  for (const auto& child : node.children) {
    walk(*child, layout, local, rules);
  }

  if (block) {
    flush_text(layout, local.text_buffer, local.current_kind, local.indent, local.href,
               local.color, local.font_size_px);
    if (node.name == "p" || heading || node.name == "li" || node.name == "div" ||
        node.name == "section" || node.name == "article") {
      emit_spacer(layout);
    }
    // Do not leak buffered text upward from block containers.
    state.text_buffer.clear();
  } else {
    state.text_buffer = std::move(local.text_buffer);
    state.current_kind = local.current_kind;
    state.href = local.href;
    state.color = local.color;
    state.font_size_px = local.font_size_px;
  }
}

} // namespace

DocumentLayout build(const dom::Node& document) {
  DocumentLayout layout;
  collect_title(document, layout.title, false);
  layout.title = collapse_whitespace(layout.title);

  std::vector<css::Rule> rules;
  collect_style_rules(document, rules);

  WalkState state;
  walk(document, layout, state, rules);
  flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
             state.color, state.font_size_px);

  // Trim trailing spacers.
  while (!layout.lines.empty() && layout.lines.back().kind == LineKind::Spacer) {
    layout.lines.pop_back();
  }
  return layout;
}

} // namespace hound::layout
