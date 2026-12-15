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
         name == "h5" || name == "h6" || name == "hr" || name == "title";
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
// only on CSS + containing width, not on text).
static void compute_widths(Box& box, int containing_width) {
  if (box.display != BoxDisplay::Block) return;
  box.content_box.w = resolve_content_width(box, containing_width);
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::Block) {
      compute_widths(*child, box.content_box.w);
    }
  }
}

// Recursively collect the inline flow segments (text runs and <br> breaks)
// owned by an inline-level subtree, in document order.
void collect_inline_segments(const Box& inline_box, std::vector<FlowSegment>& out) {
  if (inline_box.tag == "br") {
    out.push_back(FlowSegment{&inline_box, {}, true});
    return;
  }
  if (!inline_box.text.empty()) {
    out.push_back(FlowSegment{&inline_box, inline_box.text, false});
  }
  for (const auto& child : inline_box.children) {
    if (child->display == BoxDisplay::Inline) {
      collect_inline_segments(*child, out);
    }
  }
}

void size_box(Box& box, int containing_width, int content_x, int content_y,
              const InlineMetrics& metrics) {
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
  box.padding_box = gfx::Rect{content_x - pl, content_y - pt, content_w + pl + pr, 0};
  box.border_box = gfx::Rect{content_x - pl - bw, content_y - pt - bw,
                             content_w + pl + pr + bw * 2, 0};
  box.margin_box = gfx::Rect{content_x - pl - bw - ml, content_y - pt - bw - mt,
                             content_w + pl + pr + bw * 2 + ml + mr, 0};

  // Walk children in order. Consecutive inline-level children accumulate into a
  // group that is flowed into line boxes; block-level children are sized
  // recursively and stacked, collapsing adjacent vertical margins.
  box.line_boxes.clear();
  int cursor_y = content_y;
  int prev_margin_bottom = 0;
  bool first = true;
  std::vector<FlowSegment> group;

  auto flush_group = [&]() {
    if (group.empty()) return;
    auto lbs = flow_inline(box, group, metrics);
    const int base = cursor_y - content_y;
    int group_h = 0;
    if (!lbs.empty()) {
      group_h = lbs.back().y + lbs.back().height - base;
    }
    for (auto& lb : lbs) {
      lb.y += base;
      box.line_boxes.push_back(std::move(lb));
    }
    cursor_y += group_h;
    group.clear();
  };

  for (auto& child : box.children) {
    if (child->display == BoxDisplay::None) continue;
    if (child->display == BoxDisplay::Inline) {
      collect_inline_segments(*child, group);
      continue;
    }
    // Block-level child: flush any pending inline group first.
    flush_group();
    const int child_mt = resolve_side(child->margin.top, content_w, 0);
    const int gap = first ? child_mt : std::max(prev_margin_bottom, child_mt);
    size_box(*child, content_w, content_x, cursor_y + gap, metrics);
    prev_margin_bottom = resolve_side(child->margin.bottom, content_w, 0);
    cursor_y = child->content_box.y + child->content_box.h;
    first = false;
  }
  flush_group();

  int content_h = cursor_y - content_y;
  if (!box.height.is_auto) {
    if (!box.height.percent) {
      content_h = static_cast<int>(box.height.value);
    }
    // percent height against an auto containing block stays natural (deferred).
  }

  box.content_box.h = content_h;
  box.padding_box.h = content_h + pt + pb;
  box.border_box.h = content_h + pt + pb + bw * 2;
  box.margin_box.h = mt + content_h + pt + pb + bw * 2 + mb;
}

struct WalkState {
  css::ComputedStyle style;  // current style context (inherited/applied)
  std::string href;          // enclosing link href, stamped onto text boxes
  Box* current_box = nullptr;
};

void walk(const dom::Node& node, DocumentLayout& layout, WalkState& state,
          const std::vector<css::Rule>& rules) {
  if (node.type == dom::NodeType::Text) {
    // Text becomes an anonymous inline box carrying the current style + href.
    auto tb = std::make_shared<Box>();
    tb->display = BoxDisplay::Inline;
    tb->text = node.text;
    tb->href = state.href;
    tb->color = state.style.color;
    tb->font_size_px = state.style.font_size_px;
    tb->font_weight = state.style.font_weight;
    tb->text_decoration_underline = state.style.text_decoration_underline;
    tb->background_color = state.style.background_color;
    tb->font_family = state.style.font_family;
    tb->line_height = state.style.line_height;
    tb->parent = state.current_box;
    if (state.current_box) {
      state.current_box->children.push_back(tb);
    }
    return;
  }
  if (node.type != dom::NodeType::Element && node.type != dom::NodeType::Document) {
    return;
  }
  if (node.type == dom::NodeType::Element && is_hidden(node.name)) {
    return;
  }

  const css::ComputedStyle computed = (node.type == dom::NodeType::Element)
                                          ? css::compute_style(node, rules, &state.style)
                                          : css::ComputedStyle{};
  const BoxDisplay box_display = (node.type == dom::NodeType::Element)
                                     ? resolve_display(computed, node.name)
                                     : BoxDisplay::Block;

  WalkState local = state;
  local.style = computed;

  std::shared_ptr<Box> box;
  Box* saved_box = state.current_box;
  if (node.type == dom::NodeType::Element) {
    box = std::make_shared<Box>();
    box->display = box_display;
    box->tag = node.name;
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
    box->flex_direction = computed.flex_direction;
    box->justify_content = computed.justify_content;
    box->align_items = computed.align_items;
    box->row_gap = computed.row_gap;
    box->column_gap = computed.column_gap;
    box->flex_grow = computed.flex_grow;
    box->parent = state.current_box;
    if (node.name == "a") {
      box->text_decoration_underline = true;
      if (const auto* href = dom::find_attr(node, "href")) {
        box->href = *href;
        local.href = *href;  // text inside this link carries the href
      }
    }
    if (node.name == "hr") {
      // Default spacing so the rule isn't flush against neighbors.
      box->margin.top = gfx::Length{8.0, false, false};
      box->margin.bottom = gfx::Length{8.0, false, false};
    }
    if (node.name == "li") {
      // Simple list marker + indent (Phase 2 approximation of ::marker).
      box->margin.left = gfx::Length{40.0, false, false};
      auto marker = std::make_shared<Box>();
      marker->display = BoxDisplay::Inline;
      marker->text = "- ";
      marker->color = computed.color;
      marker->font_size_px = computed.font_size_px;
      marker->font_weight = computed.font_weight;
      marker->font_family = computed.font_family;
      marker->line_height = computed.line_height;
      marker->parent = box.get();
      box->children.push_back(marker);
    }
    if (state.current_box) {
      state.current_box->children.push_back(box);
    }
    state.current_box = box.get();
  }
  // Children must nest inside this element's box (state.current_box), not the
  // parent's — `local` was copied before the box was created.
  local.current_box = state.current_box;

  for (const auto& child : node.children) {
    walk(*child, layout, local, rules);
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

  return layout;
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

void size_boxes(Box& root, int containing_width, const InlineMetrics& metrics) {
  compute_widths(root, containing_width);
  size_box(root, containing_width, 0, 0, metrics);
}

} // namespace hound::layout