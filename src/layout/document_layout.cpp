#include "layout/document_layout.h"

#include <cctype>
#include <string_view>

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

void flush_text(DocumentLayout& layout, std::string& buffer, LineKind kind, int indent) {
  const std::string collapsed = collapse_whitespace(buffer);
  buffer.clear();
  if (collapsed.empty()) {
    return;
  }
  layout.lines.push_back(Line{kind, collapsed, indent});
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

struct WalkState {
  LineKind current_kind = LineKind::Text;
  int indent = 0;
  std::string text_buffer;
};

void emit_spacer(DocumentLayout& layout) {
  if (layout.lines.empty()) {
    return;
  }
  if (layout.lines.back().kind == LineKind::Spacer) {
    return;
  }
  layout.lines.push_back(Line{LineKind::Spacer, {}, 0});
}

void walk(const dom::Node& node, DocumentLayout& layout, WalkState& state) {
  if (node.type == dom::NodeType::Text) {
    state.text_buffer += node.text;
    return;
  }
  if (node.type != dom::NodeType::Element && node.type != dom::NodeType::Document) {
    return;
  }
  if (node.type == dom::NodeType::Element && is_hidden(node.name)) {
    return;
  }

  const bool block = (node.type == dom::NodeType::Element) && is_block(node.name);
  const bool heading = (node.type == dom::NodeType::Element) && is_heading(node.name);
  const bool list_item = node.name == "li";
  const bool link = node.name == "a";
  const bool hr = node.name == "hr";
  const bool br = node.name == "br";

  if (block) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent);
  }

  if (hr) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent);
    layout.lines.push_back(Line{LineKind::Rule, {}, 0});
    return;
  }
  if (br) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent);
    return;
  }

  WalkState local = state;
  if (heading) {
    local.current_kind = LineKind::Heading;
  } else if (link) {
    local.current_kind = LineKind::Link;
  }
  if (list_item) {
    local.indent = state.indent + 1;
  }

  if (list_item) {
    // Prefix marker.
    local.text_buffer += "- ";
  }

  for (const auto& child : node.children) {
    walk(*child, layout, local);
  }

  if (block) {
    flush_text(layout, local.text_buffer, local.current_kind, local.indent);
    if (node.name == "p" || heading || node.name == "li" || node.name == "div" ||
        node.name == "section" || node.name == "article") {
      emit_spacer(layout);
    }
    // Do not leak buffered text upward from block containers.
    state.text_buffer.clear();
  } else {
    state.text_buffer = std::move(local.text_buffer);
  }
}

} // namespace

DocumentLayout build(const dom::Node& document) {
  DocumentLayout layout;
  collect_title(document, layout.title, false);
  layout.title = collapse_whitespace(layout.title);

  WalkState state;
  walk(document, layout, state);
  flush_text(layout, state.text_buffer, state.current_kind, state.indent);

  // Trim trailing spacers.
  while (!layout.lines.empty() && layout.lines.back().kind == LineKind::Spacer) {
    layout.lines.pop_back();
  }
  return layout;
}

} // namespace hound::layout
