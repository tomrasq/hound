#include "layout/document_layout.h"

#include <algorithm>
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
  child->width = computed.width;
  child->height = computed.height;
  child->margin = computed.margin;
  child->padding = computed.padding;
  child->border_width = computed.border_width;
  child->border_color = computed.border_color;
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

static int resolve_side(const std::optional<gfx::Length>& len, int containing_width, int def) {
  if (!len) return def;
  if (len->is_auto) return def;
  if (len->percent) return static_cast<int>(containing_width * len->value / 100.0);
  return static_cast<int>(len->value);
}

void size_box(Box& box, int containing_width, int content_x, int content_y) {
  if (box.display == BoxDisplay::None) return;
  if (box.display == BoxDisplay::Inline) return;

  const int mt = resolve_side(box.margin.top, containing_width, 0);
  const int mr = resolve_side(box.margin.right, containing_width, 0);
  const int mb = resolve_side(box.margin.bottom, containing_width, 0);
  const int ml = resolve_side(box.margin.left, containing_width, 0);
  const int pt = resolve_side(box.padding.top, containing_width, 0);
  const int pr = resolve_side(box.padding.right, containing_width, 0);
  const int pb = resolve_side(box.padding.bottom, containing_width, 0);
  const int pl = resolve_side(box.padding.left, containing_width, 0);
  const int bw = resolve_side(box.border_width, containing_width, 0);

  int content_w;
  // `width` (and % margins/padding/border via resolve_side) resolve against the
  // containing block width; `auto` shrink-to-fit uses the remaining space.
  if (box.width.is_auto) {
    content_w = containing_width - ml - mr - pl - pr - bw * 2;
    if (content_w < 0) content_w = 0;
  } else if (box.width.percent) {
    content_w = static_cast<int>(containing_width * box.width.value / 100.0);
  } else {
    content_w = static_cast<int>(box.width.value);
  }

  box.content_box = gfx::Rect{content_x, content_y, content_w, 0};
  box.padding_box = gfx::Rect{content_x - pl, content_y - pt,
                              content_w + pl + pr, 0};
  box.border_box = gfx::Rect{content_x - pl - bw, content_y - pt - bw,
                             content_w + pl + pr + bw * 2, 0};
  box.margin_box = gfx::Rect{content_x - pl - bw - ml, content_y - pt - bw - mt,
                             content_w + pl + pr + bw * 2 + ml + mr, 0};

  // Lay out block children in the content area, collapsing adjacent vertical
  // margins: the gap between two siblings is the larger of the upper child's
  // bottom margin and the lower child's top margin (not the sum).
  int cursor_y = content_y;
  int prev_margin_bottom = 0;
  bool first = true;
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::None) continue;
    const int child_mt = resolve_side(child->margin.top, content_w, 0);
    const int gap = first ? child_mt : std::max(prev_margin_bottom, child_mt);
    size_box(*child, content_w, content_x, cursor_y + gap);
    prev_margin_bottom = resolve_side(child->margin.bottom, content_w, 0);
    cursor_y = child->content_box.y + child->content_box.h;
    first = false;
  }

  int content_h = 0;
  if (!box.height.is_auto) {
    if (box.height.percent) {
      // Percent height needs the parent's height; deferred for now.
      content_h = 0;
    } else {
      content_h = static_cast<int>(box.height.value);
    }
  } else {
    content_h = cursor_y - content_y;
  }

  box.content_box.h = content_h;
  box.padding_box.h = content_h + pt + pb;
  box.border_box.h = content_h + pt + pb + bw * 2;
  box.margin_box.h = mt + content_h + pt + pb + bw * 2 + mb;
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

void size_boxes(Box& root, int containing_width) {
  size_box(root, containing_width, 0, 0);
}

} // namespace hound::layout
