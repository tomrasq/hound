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
        return BoxDisplay::Flex;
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
  const int ml = resolve_side(box.style.margin.left, containing_width, 0);
  const int mr = resolve_side(box.style.margin.right, containing_width, 0);
  const int pl = resolve_side(box.style.padding.left, containing_width, 0);
  const int pr = resolve_side(box.style.padding.right, containing_width, 0);
  const int bl = css::border_width(box.style, css::Side::Left, containing_width);
  const int br = css::border_width(box.style, css::Side::Right, containing_width);
  if (box.style.width.is_auto) {
    int w = containing_width - ml - mr - pl - pr - bl - br;
    if (w < 0) w = 0;
    return w;
  }
  if (box.style.width.percent) {
    return static_cast<int>(containing_width * box.style.width.value / 100.0);
  }
  return static_cast<int>(box.style.width.value);
}

// First pass: resolve content-box widths for every block box (widths depend
// only on CSS + containing width, not on text).
static void compute_widths(Box& box, int containing_width) {
  if (box.display != BoxDisplay::Block && box.display != BoxDisplay::Flex) return;
  box.content_box.w = resolve_content_width(box, containing_width);
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::Block || child->display == BoxDisplay::Flex) {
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

// Wrap contiguous runs of inline-level children of a flex container into
// anonymous block-level flex items. CSS blockifies flex items and wraps
// anonymous inline content; without this, text directly inside a flex
// container would never be laid out or painted. Idempotent: after the first
// pass a flex container has no loose inline children to regroup.
void prepare_flex(Box& box) {
  if (box.display == BoxDisplay::Flex) {
    std::vector<std::shared_ptr<Box>> kept;
    std::vector<std::shared_ptr<Box>> run;
    auto flush = [&]() {
      if (run.empty()) return;
      auto anon = std::make_shared<Box>();
      anon->display = BoxDisplay::Block;
      anon->parent = &box;
      // Inherit text-relevant style from the first inline child so the item
      // measures/paints with the content's font.
      const Box& src = *run.front();
      anon->style.color = src.style.color;
      anon->style.font_size_px = src.style.font_size_px;
      anon->style.font_weight = src.style.font_weight;
      anon->style.font_family = src.style.font_family;
      anon->style.line_height = src.style.line_height;
      anon->style.text_align = box.style.text_align;
      anon->style.text_decoration_underline = src.style.text_decoration_underline;
      anon->style.text_decoration_line_through = src.style.text_decoration_line_through;
      anon->style.text_decoration_explicit = src.style.text_decoration_explicit;
      for (auto& c : run) c->parent = anon.get();
      anon->children = std::move(run);
      kept.push_back(std::move(anon));
      run.clear();
    };
    for (auto& child : box.children) {
      if (child->display == BoxDisplay::None) continue;
      if (child->display == BoxDisplay::Inline) {
        run.push_back(std::move(child));
      } else {
        flush();
        kept.push_back(std::move(child));
      }
    }
    flush();
    box.children = std::move(kept);
  }
  for (auto& child : box.children) prepare_flex(*child);
}

// Natural (unwrapped) content width of a box — the base main-axis size for a
// flex item without an explicit width.
int max_content_width(const Box& box, const InlineMetrics& metrics) {
  if (box.display == BoxDisplay::None) return 0;
  if (!box.style.width.is_auto && !box.style.width.percent)
    return static_cast<int>(box.style.width.value);
  if (box.style.width.percent) return 0;  // percentage width needs a containing width

  const int pl = resolve_side(box.style.padding.left, 1000000, 0);
  const int pr = resolve_side(box.style.padding.right, 1000000, 0);
  const int bl = css::border_width(box.style, css::Side::Left, 1000000);
  const int br = css::border_width(box.style, css::Side::Right, 1000000);

  int w = 0;
  // Inline content: flow at an effectively unlimited width, take the line extent.
  std::vector<FlowSegment> segs;
  for (const auto& child : box.children) {
    if (child->display == BoxDisplay::Inline) collect_inline_segments(*child, segs);
  }
  if (!segs.empty()) {
    Box tmp;
    tmp.style.text_align = box.style.text_align;
    tmp.content_box.w = 1000000;
    auto lbs = flow_inline(tmp, segs, metrics);
    if (!lbs.empty()) {
      int ext = 0;
      for (const auto& r : lbs[0].runs) ext = std::max(ext, r.x + r.width);
      w = std::max(w, ext);
    }
  }
  // Block/flex children stack vertically; the widest wins.
  for (const auto& child : box.children) {
    if (child->display == BoxDisplay::Block || child->display == BoxDisplay::Flex) {
      int cw = max_content_width(*child, metrics);
      cw += resolve_side(child->style.margin.left, 1000000, 0);
      cw += resolve_side(child->style.margin.right, 1000000, 0);
      cw += css::border_width(child->style, css::Side::Left, 1000000);
      cw += css::border_width(child->style, css::Side::Right, 1000000);
      cw += resolve_side(child->style.padding.left, 1000000, 0);
      cw += resolve_side(child->style.padding.right, 1000000, 0);
      w = std::max(w, cw);
    }
  }
  return w + pl + pr + bl + br;
}

// Shift a box subtree by (dx, dy) — places flex items at their final positions.
void offset_subtree(Box& box, int dx, int dy) {
  box.content_box.x += dx;
  box.content_box.y += dy;
  box.padding_box.x += dx;
  box.padding_box.y += dy;
  box.border_box.x += dx;
  box.border_box.y += dy;
  box.margin_box.x += dx;
  box.margin_box.y += dy;
  for (auto& child : box.children) offset_subtree(*child, dx, dy);
}

// Position already-laid-out flex items: main axis via justify-content + gap,
// cross axis via align-items. Each item's subtree is offset into place.
void position_flex_items(const Box& box,
                         const std::vector<Box*>& items,
                         const std::vector<int>& main_sz,
                         const std::vector<int>& cross_sz,
                         int container_main,
                         int container_cross,
                         int content_x,
                         int content_y,
                         int main_gap,
                         bool is_row) {
  const int n = static_cast<int>(items.size());
  int item_total = 0;
  for (int b : main_sz) item_total += b;
  const int gaps_total = main_gap * (n - 1);

  int cursor = is_row ? content_x : content_y;  // main-axis origin
  int step = main_gap;
  switch (box.style.justify_content) {
    case css::JustifyContent::Center:
      cursor += (container_main - item_total - gaps_total) / 2;
      break;
    case css::JustifyContent::FlexEnd:
      cursor += (container_main - item_total - gaps_total);
      break;
    case css::JustifyContent::SpaceBetween:
      step = n > 1 ? (container_main - item_total) / (n - 1) : main_gap;
      break;
    case css::JustifyContent::SpaceAround: {
      const int unit = n > 0 ? (container_main - item_total) / n : 0;
      cursor += unit / 2;
      step = main_gap + unit;
      break;
    }
    case css::JustifyContent::FlexStart:
    default:
      break;
  }

  for (int i = 0; i < n; ++i) {
    const int main_pos = cursor;
    int cross_pos = is_row ? content_y : content_x;
    switch (box.style.align_items) {
      case css::AlignItems::Center:
        cross_pos += (container_cross - cross_sz[i]) / 2;
        break;
      case css::AlignItems::FlexEnd:
        cross_pos += (container_cross - cross_sz[i]);
        break;
      case css::AlignItems::Stretch:
      case css::AlignItems::FlexStart:
      default:
        break;
    }
    Box* it = items[i];
    const int dx = is_row ? (main_pos - it->content_box.x) : (cross_pos - it->content_box.x);
    const int dy = is_row ? (cross_pos - it->content_box.y) : (main_pos - it->content_box.y);
    offset_subtree(*it, dx, dy);
    cursor += main_sz[i] + step;
  }
}

// Forward declarations: layout_box and layout_flex call each other.
void layout_box(Box& box, int containing_width, int content_x, int content_y,
                const InlineMetrics& metrics, int override_w);

// Lay out a flex container's block-level children along the main axis and
// return the container's content height. Phase 3 subset: no wrap, no reverse.
int layout_flex(Box& box, int content_w, int content_x, int content_y,
                const InlineMetrics& metrics) {
  std::vector<Box*> items;
  for (auto& child : box.children) {
    if (child->display == BoxDisplay::Block || child->display == BoxDisplay::Flex) {
      items.push_back(child.get());
    }
  }
  const int n = static_cast<int>(items.size());
  if (n == 0) return 0;

  const bool is_row = box.style.flex_direction == css::FlexDirection::Row;
  const int row_gap = box.style.row_gap ? resolve_side(*box.style.row_gap, content_w, 0) : 0;
  const int col_gap = box.style.column_gap ? resolve_side(*box.style.column_gap, content_w, 0) : 0;
  const int main_gap = is_row ? col_gap : row_gap;

  std::vector<int> main_sz(n, 0);   // item size along the main axis
  std::vector<int> cross_sz(n, 0);  // item size along the cross axis
  double total_grow = 0;
  for (int i = 0; i < n; ++i) total_grow += items[i]->style.flex_grow;

  // Base main sizes.
  if (is_row) {
    for (int i = 0; i < n; ++i) {
      main_sz[i] = (!items[i]->style.width.is_auto && !items[i]->style.width.percent)
                       ? resolve_content_width(*items[i], content_w)
                       : max_content_width(*items[i], metrics);
    }
    int used = main_gap * (n - 1);
    for (int b : main_sz) used += b;
    const int free_space = content_w - used;
    if (free_space > 0 && total_grow > 0) {
      for (int i = 0; i < n; ++i) {
        main_sz[i] += static_cast<int>(free_space * items[i]->style.flex_grow / total_grow);
      }
    }
    // Lay items out at their main width; cross size = resulting height.
    int max_cross = 0;
    for (int i = 0; i < n; ++i) {
      layout_box(*items[i], main_sz[i], content_x, content_y, metrics, main_sz[i]);
      cross_sz[i] = items[i]->border_box.h;
      max_cross = std::max(max_cross, cross_sz[i]);
    }
    int container_cross = max_cross;
    if (!box.style.height.is_auto && !box.style.height.percent) {
      container_cross = static_cast<int>(box.style.height.value);
    }
    position_flex_items(box, items, main_sz, cross_sz, content_w, container_cross,
                        content_x, content_y, main_gap, is_row);
    return container_cross;
  }

  // Column: cross axis is horizontal; items stretch to the container width by
  // default, main size = resulting height.
  int max_cross_w = 0;
  for (int i = 0; i < n; ++i) {
    const int item_w = (!items[i]->style.width.is_auto && !items[i]->style.width.percent)
                           ? resolve_content_width(*items[i], content_w)
                           : content_w;
    cross_sz[i] = item_w;
    layout_box(*items[i], item_w, content_x, content_y, metrics, item_w);
    main_sz[i] = items[i]->border_box.h;
    max_cross_w = std::max(max_cross_w, items[i]->margin_box.w);
  }
  int container_main = main_gap * (n - 1);
  for (int b : main_sz) container_main += b;
  if (!box.style.height.is_auto && !box.style.height.percent) {
    const int explicit_h = static_cast<int>(box.style.height.value);
    const int free_space = explicit_h - container_main;
    if (free_space > 0 && total_grow > 0) {
      for (int i = 0; i < n; ++i) {
        main_sz[i] += static_cast<int>(free_space * items[i]->style.flex_grow / total_grow);
      }
      container_main = explicit_h;
    }
  }
  position_flex_items(box, items, main_sz, cross_sz, container_main, max_cross_w,
                      content_x, content_y, main_gap, is_row);
  return container_main;
}

void layout_box(Box& box, int containing_width, int content_x, int content_y,
                const InlineMetrics& metrics, int override_w) {
  if (box.display == BoxDisplay::None) return;
  if (box.display == BoxDisplay::Inline) return;

  const int mt = resolve_side(box.style.margin.top, containing_width, 0);
  const int mr = resolve_side(box.style.margin.right, containing_width, 0);
  const int mb = resolve_side(box.style.margin.bottom, containing_width, 0);
  const int ml = resolve_side(box.style.margin.left, containing_width, 0);
  const int pt = resolve_side(box.style.padding.top, containing_width, 0);
  const int pr = resolve_side(box.style.padding.right, containing_width, 0);
  const int pb = resolve_side(box.style.padding.bottom, containing_width, 0);
  const int pl = resolve_side(box.style.padding.left, containing_width, 0);
  const int bt = css::border_width(box.style, css::Side::Top, containing_width);
  const int br = css::border_width(box.style, css::Side::Right, containing_width);
  const int bb = css::border_width(box.style, css::Side::Bottom, containing_width);
  const int bl = css::border_width(box.style, css::Side::Left, containing_width);

  const int content_w = override_w >= 0 ? override_w
                                        : resolve_content_width(box, containing_width);

  box.content_box = gfx::Rect{content_x, content_y, content_w, 0};
  box.padding_box = gfx::Rect{content_x - pl, content_y - pt, content_w + pl + pr, 0};
  box.border_box = gfx::Rect{content_x - pl - bl, content_y - pt - bt,
                             content_w + pl + pr + bl + br, 0};
  box.margin_box = gfx::Rect{content_x - pl - bl - ml, content_y - pt - bt - mt,
                             content_w + pl + pr + bl + br + ml + mr, 0};

  box.line_boxes.clear();
  int content_h = 0;
  if (box.display == BoxDisplay::Flex) {
    content_h = layout_flex(box, content_w, content_x, content_y, metrics);
  } else {
    // Walk children in order. Consecutive inline-level children accumulate into
    // a group that is flowed into line boxes; block-level children are sized
    // recursively and stacked, collapsing adjacent vertical margins.
    int cursor_y = content_y;
    int prev_margin_bottom = 0;
    bool first = true;
    int last_block_child_mb = 0;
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

      // Floated elements are taken out of normal flow and positioned at the
      // top-left or top-right of the parent's content area. They do not affect
      // the vertical cursor for subsequent block children.
      if (child->style.float_ == css::Float::Left ||
          child->style.float_ == css::Float::Right) {
        int child_mt = resolve_side(child->style.margin.top, content_w, 0);
        int child_mb = resolve_side(child->style.margin.bottom, content_w, 0);
        int child_ml = resolve_side(child->style.margin.left, content_w, 0);
        int child_mr = resolve_side(child->style.margin.right, content_w, 0);
        layout_box(*child, content_w, content_x, cursor_y + child_mt, metrics, -1);
        if (child->style.float_ == css::Float::Left) {
          // Position at left edge of content area
          child->content_box.x = content_x + child_ml;
          child->content_box.y = cursor_y + child_mt;
        } else {
          // Position at right edge of content area
          child->content_box.x = content_x + content_w - child->content_box.w - child_mr;
          child->content_box.y = cursor_y + child_mt;
        }
        // Recompute derived rects after positioning
        const int fpt = resolve_side(child->style.padding.top, content_w, 0);
        const int fpr = resolve_side(child->style.padding.right, content_w, 0);
        const int fpb = resolve_side(child->style.padding.bottom, content_w, 0);
        const int fpl = resolve_side(child->style.padding.left, content_w, 0);
        const int fbt = css::border_width(child->style, css::Side::Top, content_w);
        const int fbr = css::border_width(child->style, css::Side::Right, content_w);
        const int fbb = css::border_width(child->style, css::Side::Bottom, content_w);
        const int fbl = css::border_width(child->style, css::Side::Left, content_w);
        child->padding_box = gfx::Rect{
            child->content_box.x - fpl, child->content_box.y - fpt,
            child->content_box.w + fpl + fpr, child->content_box.h + fpt + fpb};
        child->border_box = gfx::Rect{
            child->padding_box.x - fbl, child->padding_box.y - fbt,
            child->padding_box.w + fbl + fbr, child->padding_box.h + fbt + fbb};
        child->margin_box = gfx::Rect{
            child->border_box.x - child_ml, child->border_box.y - child_mt,
            child->border_box.w + child_ml + child_mr,
            child->border_box.h + child_mt + child_mb};
        continue;
      }

      const int child_mt = resolve_side(child->style.margin.top, content_w, 0);
      const int child_mb = resolve_side(child->style.margin.bottom, content_w, 0);
      const int child_ml = resolve_side(child->style.margin.left, content_w, 0);
      const int child_mr = resolve_side(child->style.margin.right, content_w, 0);

      // Auto horizontal margins for centering (margin: auto)
      bool ml_auto = child->style.margin.left && child->style.margin.left->is_auto;
      bool mr_auto = child->style.margin.right && child->style.margin.right->is_auto;

      // Parent-first-child margin collapse: first block child's top margin
      // collapses with parent's top margin when parent has no padding-top,
      // border-top, or inline content before this child.
      int gap;
      if (first && resolve_side(box.style.padding.top, content_w, 0) == 0 &&
          css::border_width(box.style, css::Side::Top, content_w) == 0) {
        int box_mt = resolve_side(box.style.margin.top, content_w, 0);
        gap = std::max(child_mt, box_mt) - box_mt;
      } else {
        gap = first ? child_mt : std::max(prev_margin_bottom, child_mt);
      }

      layout_box(*child, content_w, content_x, cursor_y + gap, metrics, -1);

      // Auto horizontal margins: center the child within parent's content area
      if (ml_auto && mr_auto) {
        int available_width = content_w - child->content_box.w;
        child->content_box.x = content_x + available_width / 2;
      } else if (ml_auto) {
        child->content_box.x = content_x;
      } else if (mr_auto) {
        child->content_box.x = content_x + content_w - child->content_box.w - child_mr;
      }

      // Recompute derived rects after potential repositioning
      int child_pl = resolve_side(child->style.padding.left, content_w, 0);
      int child_bl = css::border_width(child->style, css::Side::Left, content_w);
      child->padding_box.x = child->content_box.x - child_pl;
      child->border_box.x = child->padding_box.x - child_bl;
      child->margin_box.x = child->border_box.x - child_ml;

      prev_margin_bottom = child_mb;
      last_block_child_mb = child_mb;
      cursor_y = child->content_box.y + child->content_box.h;
      first = false;
    }
    flush_group();
    content_h = cursor_y - content_y;

    // Last-child margin collapse: last block child's bottom margin collapses
    // with parent's bottom margin when parent has no padding-bottom/border-bottom
    if (!first) {
      int box_mb = resolve_side(box.style.margin.bottom, content_w, 0);
      int box_pb = resolve_side(box.style.padding.bottom, content_w, 0);
      int box_bb = css::border_width(box.style, css::Side::Bottom, content_w);
      if (box_pb == 0 && box_bb == 0) {
        content_h += std::max(last_block_child_mb - box_mb, 0);
      }
    }
  }
  if (!box.style.height.is_auto) {
    if (!box.style.height.percent) {
      content_h = static_cast<int>(box.style.height.value);
    }
    // percent height against an auto containing block stays natural (deferred).
  }

  box.content_box.h = content_h;
  box.padding_box.h = content_h + pt + pb;
  box.border_box.h = content_h + pt + pb + bt + bb;
  box.margin_box.h = mt + content_h + pt + pb + bt + bb + mb;
}

struct BuildState {
  css::ComputedStyle style;  // current style context (inherited/applied)
  std::string href;          // enclosing link href, stamped onto text boxes
  Box* current_box = nullptr;
};

// Style pass: walk the DOM tree, compute each element's style, and build the
// styled box tree. No geometry is computed here — content_box and line_boxes
// are left empty; layout_box() fills them in pass 2.
void build_boxes(const dom::Node& node, DocumentLayout& layout, BuildState& state,
                 const css::StyleIndex& styles) {
  if (node.type == dom::NodeType::Text) {
    // Text becomes an anonymous inline box carrying the current style + href.
    auto tb = std::make_shared<Box>();
    tb->display = BoxDisplay::Inline;
    tb->text = node.text;
    tb->href = state.href;
    tb->style = state.style;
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
                                          ? styles.compute(node, &state.style)
                                          : css::ComputedStyle{};
  const BoxDisplay box_display = (node.type == dom::NodeType::Element)
                                     ? resolve_display(computed, node.name)
                                     : BoxDisplay::Block;

  BuildState local = state;
  local.style = computed;

  std::shared_ptr<Box> box;
  Box* saved_box = state.current_box;
  if (node.type == dom::NodeType::Element) {
    box = std::make_shared<Box>();
    box->display = box_display;
    box->tag = node.name;
    box->style = computed;
    box->parent = state.current_box;
    if (node.name == "a") {
      // Link default decoration is applied at paint time so an author's
      // explicit `text-decoration: none` can cancel it.
      // Use string_view to avoid copying the full attribute before capping —
      // a huge href would otherwise throw bad_alloc during the copy.
      constexpr std::size_t kMaxHrefLength = 16 * 1024;
      if (const auto* href = dom::find_attr(node, "href")) {
        std::string_view href_view = *href;
        if (href_view.size() > kMaxHrefLength) {
          href_view = href_view.substr(0, kMaxHrefLength);
        }
        box->href = std::string(href_view);
        local.href = box->href;  // text inside this link carries the href
      }
    }
    if (node.name == "hr") {
      // UA-style default spacing/rule. Author borders take precedence.
      box->style.margin.top = gfx::Length{8.0, false, false};
      box->style.margin.bottom = gfx::Length{8.0, false, false};
      if (!computed.border_widths.top && !computed.border_width) {
        box->style.border_widths.top = gfx::Length{1.0, false, false};
      }
      if (!computed.border_colors.top && !computed.border_color) {
        box->style.border_colors.top = gfx::rgb(185, 190, 198);
      }
      if (!computed.border_styles.top) {
        box->style.border_styles.top = css::BorderStyle::Solid;
      }
    }
    if (node.name == "li") {
      // Approximate ::marker with a text run so it participates in normal
      // inline layout. CSS list-style-type is inherited; fall back to the
      // containing list element's tag.
      const auto type = computed.list_style_type.value_or(
          state.current_box && state.current_box->tag == "ol"
              ? css::ListStyleType::Decimal
              : css::ListStyleType::Disc);
      if (type != css::ListStyleType::None) {
        box->style.margin.left = gfx::Length{40.0, false, false};
        int ordinal = 1;
        if (state.current_box) {
          for (const auto& sibling : state.current_box->children) {
            if (sibling->tag == "li") ++ordinal;
          }
        }
        auto marker = std::make_shared<Box>();
        marker->display = BoxDisplay::Inline;
        switch (type) {
          case css::ListStyleType::Circle: marker->text = "○ "; break;
          case css::ListStyleType::Square: marker->text = "▪ "; break;
          case css::ListStyleType::Decimal: marker->text = std::to_string(ordinal) + ". "; break;
          case css::ListStyleType::None: break;
          case css::ListStyleType::Disc:
          default: marker->text = "• "; break;
        }
        marker->style = computed;
        marker->parent = box.get();
        box->children.push_back(marker);
      }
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
    build_boxes(*child, layout, local, styles);
  }
  state.current_box = saved_box;
}

} // namespace

DocumentLayout build(const dom::Node& document,
                     const std::vector<std::string>& extra_css) {
  DocumentLayout layout;
  collect_title(document, layout.title, false);
  layout.title = collapse_whitespace(layout.title);

  std::vector<css::Rule> rules;
  collect_style_rules(document, rules);
  // External stylesheets cascade after inline <style> blocks but before
  // inline style attributes (which are applied in compute_style).
  for (const auto& css_text : extra_css) {
    auto parsed = css::parse_stylesheet(css_text);
    rules.insert(rules.end(), parsed.begin(), parsed.end());
  }

  const css::StyleIndex styles(rules);
  BuildState state;
  state.current_box = &layout.root;
  build_boxes(document, layout, state, styles);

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
    if (block.style.text_align == css::TextAlign::Center) {
      offset = (content_w - right_edge) / 2;
    } else if (block.style.text_align == css::TextAlign::Right) {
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

void layout_boxes(Box& root, int containing_width, const InlineMetrics& metrics) {
  prepare_flex(root);
  compute_widths(root, containing_width);
  layout_box(root, containing_width, 0, 0, metrics, -1);
}

} // namespace hound::layout