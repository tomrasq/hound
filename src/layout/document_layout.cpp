#include "layout/document_layout.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_map>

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

// Resolve the effective display for an element: the CSS `display` value when
// specified, otherwise the tag-name default. `display:none` is intentionally
// treated as "unspecified" so JS-gated wrappers don't blank pages. Flex/Grid
// map to Block and inline-block to Inline until those layout modes mature.
BoxDisplay resolve_display(const css::ComputedStyle& computed, const std::string& tag) {
  if (computed.display) {
    switch (*computed.display) {
      case css::Display::Block:
        return BoxDisplay::Block;
      case css::Display::Inline:
        return BoxDisplay::Inline;
      case css::Display::InlineBlock:
        return BoxDisplay::Inline;
      case css::Display::Flex:
        return BoxDisplay::Block;
      case css::Display::Grid:
        return BoxDisplay::Block;
      case css::Display::None:
        break;
    }
  }
  return is_block(tag) ? BoxDisplay::Block : BoxDisplay::Inline;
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
                 std::optional<gfx::Color> background_color = std::nullopt,
                 Box* box = nullptr) {
  const std::string collapsed = collapse_whitespace(buffer);
  buffer.clear();
  if (collapsed.empty()) {
    return;
  }
  layout.lines.push_back(Line{kind, collapsed, indent, href, color, font_size_px,
                              font_weight, text_decoration_underline, background_color, box});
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

static int resolve_side(const std::optional<gfx::Length>& len, int containing_width, int def) {
  if (!len) return def;
  if (len->is_auto) return def;
  if (len->percent) return static_cast<int>(containing_width * len->value / 100.0);
  return static_cast<int>(len->value);
}

// Resolved content-box width for a block box against its containing width.
// `width` (and % margins/padding/border via resolve_side) resolve against the
// containing block width; `auto` shrink-to-fit uses the remaining space.
static int resolve_content_width(const Box& box, int containing_width) {
  const int ml = resolve_side(box.margin.left, containing_width, 0);
  const int mr = resolve_side(box.margin.right, containing_width, 0);
  const int pl = resolve_side(box.padding.left, containing_width, 0);
  const int pr = resolve_side(box.padding.right, containing_width, 0);
  const int bw = resolve_side(box.border_width, containing_width, 0);
  if (box.width.is_auto) {
    int w = containing_width - ml - mr - pl - pr - bw * 2;
    if (w < 0) w = 0;
    return w;
  }
  if (box.width.percent) {
    return static_cast<int>(containing_width * box.width.value / 100.0);
  }
  return static_cast<int>(box.width.value);
}

// First pass: resolve content-box widths for every block box (widths depend
// only on CSS + containing width, not on text), so text can be measured at the
// correct width before heights are computed.
static void compute_widths(Box& box, int containing_width) {
  if (box.display != BoxDisplay::Block) return;
  box.content_box.w = resolve_content_width(box, containing_width);
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::Block) {
      compute_widths(*child, box.content_box.w);
    }
  }
}

void size_box(Box& box, int containing_width, int content_x, int content_y,
              const std::unordered_map<const Box*, int>& text_height) {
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

  const int content_w = resolve_content_width(box, containing_width);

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
  // Inline children are skipped here; they are positioned during inline layout.
  int cursor_y = content_y;
  int prev_margin_bottom = 0;
  bool first = true;
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::None || child->display == BoxDisplay::Inline) continue;
    const int child_mt = resolve_side(child->margin.top, content_w, 0);
    const int gap = first ? child_mt : std::max(prev_margin_bottom, child_mt);
    size_box(*child, content_w, content_x, cursor_y + gap, text_height);
    prev_margin_bottom = resolve_side(child->margin.bottom, content_w, 0);
    cursor_y = child->content_box.y + child->content_box.h;
    first = false;
  }

  // Height of text directly owned by this box (its own lines), measured at the
  // resolved content width. Children contribute via their own recursion.
  int text_h = 0;
  if (auto it = text_height.find(&box); it != text_height.end()) {
    text_h = it->second;
  }

  int content_h = 0;
  const int natural_h = (cursor_y - content_y) + text_h;
  if (!box.height.is_auto) {
    if (box.height.percent) {
      // A percentage height resolves against the containing block's height;
      // when that is auto (the common case) CSS treats the percentage as auto.
      // Fall back to natural content height so boxes don't collapse to 0.
      content_h = natural_h;
    } else {
      content_h = static_cast<int>(box.height.value);
    }
  } else {
    content_h = natural_h;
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
  Box* current_box = nullptr;
};

void emit_spacer(DocumentLayout& layout) {
  if (layout.lines.empty()) {
    return;
  }
  if (layout.lines.back().kind == LineKind::Spacer) {
    return;
  }
  layout.lines.push_back(Line{LineKind::Spacer, {}, 0, {}, std::nullopt, std::nullopt,
                              std::nullopt, false, std::nullopt, nullptr});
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

  // Resolve the effective display: CSS `display` when specified, else tag default.
  const BoxDisplay box_display = (node.type == dom::NodeType::Element)
                                     ? resolve_display(computed, node.name)
                                     : BoxDisplay::Block;

  // Build a box for this element, linked into the box tree.
  std::shared_ptr<Box> box;
  Box* saved_box = state.current_box;
  if (node.type == dom::NodeType::Element) {
    box = std::make_shared<Box>();
    box->display = box_display;
    box->color = computed.color;
    box->font_size_px = computed.font_size_px;
    box->font_weight = computed.font_weight;
    box->text_decoration_underline = computed.text_decoration_underline;
    box->background_color = computed.background_color;
    box->width = computed.width;
    box->height = computed.height;
    box->margin = computed.margin;
    box->padding = computed.padding;
    box->border_width = computed.border_width;
    box->border_color = computed.border_color;
    box->text_align = computed.text_align;
    box->line_height = computed.line_height;
    box->font_family = computed.font_family;
    box->parent = state.current_box;
    if (node.name == "a") {
      box->text_decoration_underline = true;
      if (const auto* href = dom::find_attr(node, "href")) {
        box->href = *href;
      }
    }
    if (state.current_box) {
      state.current_box->children.push_back(box);
    }
    state.current_box = box.get();
  }

  const bool block = (node.type == dom::NodeType::Element) && (box_display == BoxDisplay::Block);
  const bool heading = (node.type == dom::NodeType::Element) && is_heading(node.name);
  const bool list_item = node.name == "li";
  const bool link = node.name == "a";
  const bool hr = node.name == "hr";
  const bool br = node.name == "br";

  // Pending text accumulated in the parent context belongs to the parent box
  // (saved_box), not the element we are about to descend into.
  if (block) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color,
               saved_box);
  }

  if (hr) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color,
               saved_box);
    layout.lines.push_back(Line{LineKind::Rule, {}, 0, {}, std::nullopt, std::nullopt,
                                std::nullopt, false, std::nullopt, saved_box});
    state.current_box = saved_box;
    return;
  }
  if (br) {
    flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
               state.style.color, state.style.font_size_px, state.style.font_weight,
               state.style.text_decoration_underline, state.style.background_color,
               saved_box);
    state.current_box = saved_box;
    return;
  }

  WalkState local = state;
  local.current_box = state.current_box;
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
               local.style.text_decoration_underline, local.style.background_color,
               local.current_box);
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
  state.current_box = saved_box;
}

} // namespace

DocumentLayout build(const dom::Node& document) {
  DocumentLayout layout;
  collect_title(document, layout.title, false);
  layout.title = collapse_whitespace(layout.title);

  std::vector<css::Rule> rules;
  collect_style_rules(document, rules);

  WalkState state;
  state.current_box = &layout.root;
  walk(document, layout, state, rules);
  flush_text(layout, state.text_buffer, state.current_kind, state.indent, state.href,
             state.style.color, state.style.font_size_px, state.style.font_weight,
             state.style.text_decoration_underline, state.style.background_color,
             state.current_box);

  // Trim trailing spacers.
  while (!layout.lines.empty() && layout.lines.back().kind == LineKind::Spacer) {
    layout.lines.pop_back();
  }

  return layout;
}

void size_boxes(Box& root, int containing_width, const std::vector<Line>& lines,
                const TextMeasurer& measure) {
  // Pass 1: resolve content widths (text-independent).
  compute_widths(root, containing_width);

  // Pass 2: measure each box's own text lines at its resolved content width.
  std::unordered_map<const Box*, int> text_height;
  if (measure) {
    for (const auto& line : lines) {
      if (!line.box) continue;
      int& acc = text_height[line.box];
      acc += measure(line, line.box->content_box.w);
    }
  }

  // Pass 3: position and size, adding measured text height to block heights.
  size_box(root, containing_width, 0, 0, text_height);
}

namespace {

struct FlowToken {
  bool is_break = false;
  bool is_space = false;
  const Box* box = nullptr;
  std::string text;
};

// Split segments into word / space / break tokens, collapsing whitespace runs
// to a single space.
std::vector<FlowToken> tokenize_inline(const std::vector<FlowSegment>& segments) {
  std::vector<FlowToken> toks;
  for (const auto& seg : segments) {
    if (seg.is_break) {
      toks.push_back(FlowToken{true, false, seg.box, {}});
      continue;
    }
    std::size_t i = 0;
    while (i < seg.text.size()) {
      const unsigned char c = static_cast<unsigned char>(seg.text[i]);
      if (std::isspace(c)) {
        while (i < seg.text.size() &&
               std::isspace(static_cast<unsigned char>(seg.text[i]))) {
          ++i;
        }
        toks.push_back(FlowToken{false, true, seg.box, " "});
      } else {
        const std::size_t start = i;
        while (i < seg.text.size() &&
               !std::isspace(static_cast<unsigned char>(seg.text[i]))) {
          ++i;
        }
        toks.push_back(FlowToken{false, false, seg.box, seg.text.substr(start, i - start)});
      }
    }
  }
  return toks;
}

} // namespace

std::vector<LineBox> flow_inline(const Box& block,
                                 const std::vector<FlowSegment>& segments,
                                 const InlineMetrics& metrics) {
  std::vector<LineBox> lines;
  const int content_w = block.content_box.w;
  if (content_w <= 0) return lines;

  auto word_width = [&](const Box& b, std::string_view t) -> int {
    if (metrics.width) return metrics.width(b, t);
    return static_cast<int>(t.size()) * 8;  // fallback estimate
  };
  const int line_h = metrics.line_height ? metrics.line_height(block) : 20;

  const auto toks = tokenize_inline(segments);

  LineBox cur;
  int cur_x = 0;
  int pending_space = 0;  // width of a space passed but not yet committed

  auto flush_line = [&]() {
    if (!cur.runs.empty()) {
      cur.height = line_h;
      lines.push_back(cur);
    }
    cur = LineBox{};
    cur_x = 0;
    pending_space = 0;
  };

  for (const auto& t : toks) {
    if (t.is_break) {
      flush_line();
      continue;
    }
    if (t.is_space) {
      pending_space = word_width(*t.box, " ");
      continue;
    }
    // Word token.
    const int w = word_width(*t.box, t.text);
    if (cur.runs.empty()) {
      pending_space = 0;  // hang leading space on a fresh line
    } else if (cur_x + pending_space + w > content_w) {
      flush_line();  // wrap; the pending space is hung at the line end
    } else if (pending_space > 0) {
      cur_x += pending_space;  // commit the inter-word space
      pending_space = 0;
    }
    InlineRun run;
    run.box = t.box;
    run.text = t.text;
    run.x = cur_x;
    run.width = w;
    cur.runs.push_back(run);
    cur_x += w;
  }
  flush_line();

  // Horizontal alignment within each line.
  for (auto& lb : lines) {
    int right_edge = 0;
    for (const auto& r : lb.runs) right_edge = std::max(right_edge, r.x + r.width);
    int offset = 0;
    if (block.text_align == css::TextAlign::Center) {
      offset = (content_w - right_edge) / 2;
    } else if (block.text_align == css::TextAlign::Right) {
      offset = content_w - right_edge;
    }
    if (offset < 0) offset = 0;
    for (auto& r : lb.runs) r.x += offset;
  }

  // Vertical stacking.
  int y = 0;
  for (auto& lb : lines) {
    lb.y = y;
    y += lb.height;
  }
  return lines;
}

} // namespace hound::layout
