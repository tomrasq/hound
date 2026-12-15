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
                 std::optional<int> font_size_px = std::nullopt,
                 std::optional<int> font_weight = std::nullopt,
                 bool text_decoration_underline = false,
                 std::optional<gfx::Color> background_color = std::nullopt) {
  const std::string collapsed = collapse_whitespace(buffer);
  buffer.clear();
  if (collapsed.empty()) {
    return;
  }
  layout.lines.push_back(Line{kind, collapsed, indent, href, color, font_size_px,
                              font_weight, text_decoration_underline, background_color});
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

void build_box(const dom::Node& node, Box& parent, const std::vector<css::Rule>& rules) {
  if (node.type == dom::NodeType::Text) {
    auto child = std::make_shared<Box>();
    child->display = BoxDisplay::Inline;
    child->text = node.text;
    child->parent = &parent;
    parent.children.push_back(std::move(child));
    return;
  }
  if (node.type != dom::NodeType::Element && node.type != dom::NodeType::Document) {
    return;
  }
  if (node.type == dom::NodeType::Element && is_hidden(node.name)) {
    return;
  }

  const css::ComputedStyle computed = (node.type == dom::NodeType::Element)
                                          ? css::compute_style(node, rules, nullptr)
                                          : css::ComputedStyle{};
  const bool allow_display_none = !(node.name == "body" || node.name == "html");
  if (computed.display_none && allow_display_none) {
    return;
  }

  auto child = std::make_shared<Box>();
  child->display = is_block(node.name) ? BoxDisplay::Block : BoxDisplay::Inline;
  child->color = computed.color;
  child->font_size_px = computed.font_size_px;
  child->font_weight = computed.font_weight;
  child->text_decoration_underline = computed.text_decoration_underline;
  child->background_color = computed.background_color;
  child->parent = &parent;

  if (node.name == "a") {
    child->text_decoration_underline = true;
    if (const auto* href = dom::find_attr(node, "href")) {
      child->href = *href;
    }
  }

  Box* child_ptr = child.get();
  parent.children.push_back(std::move(child));

  for (const auto& ch : node.children) {
    build_box(*ch, *child_ptr, rules);
  }
}

struct WalkState {
  LineKind current_kind = LineKind::Text;
  int indent = 0;
  std::string text_buffer;
  std::string href;
  css::ComputedStyle style;
};

void emit_spacer(DocumentLayout& layout) {
  if (layout.lines.empty()) {
    return;
  }
  if (layout.lines.back().kind == LineKind::Spacer) {
    return;
  }
  layout.lines.push_back(Line{LineKind::Spacer, {}, 0, {}, std::nullopt, std::nullopt,
                              std::nullopt, false, std::nullopt});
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
                                          ? css::compute_style(node, rules, &state.style)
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
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color);
  }

  if (hr) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color);
    layout.lines.push_back(Line{LineKind::Rule, {}, 0, {}, std::nullopt, std::nullopt,
                                std::nullopt, false, std::nullopt});
    return;
  }
  if (br) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color);
    return;
  }

  WalkState local = state;
  local.style = computed;
  if (heading) {
    local.current_kind = LineKind::Heading;
  } else if (link) {
    local.current_kind = LineKind::Link;
    local.style.text_decoration_underline = true;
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
               local.style.color, local.style.font_size_px, local.style.font_weight,
               local.style.text_decoration_underline, local.style.background_color);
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
    state.style = local.style;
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
             state.style.color, state.style.font_size_px, state.style.font_weight,
             state.style.text_decoration_underline, state.style.background_color);

  // Trim trailing spacers.
  while (!layout.lines.empty() && layout.lines.back().kind == LineKind::Spacer) {
    layout.lines.pop_back();
  }

  // Step 1: build the box tree alongside the line list (lines still drive paint).
  build_box(document, layout.root, rules);

  return layout;
}

} // namespace hound::layout
