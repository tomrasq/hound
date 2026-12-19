#include "layout/document_layout.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <numeric>
#include <string_view>
#include <unordered_map>

#include "css/simple_css.h"
#include "css_engine/parser/parser.h"
#include "css_engine/resolver/resolver.h"
#include "gfx/image.h"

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

// Collect the raw CSS text of every <style> element, in document order.
void collect_style_texts(const dom::Node& node, std::vector<std::string>& out) {
  if (node.type == dom::NodeType::Element && node.name == "style") {
    std::string css_text;
    for (const auto& child : node.children) {
      if (child->type == dom::NodeType::Text) {
        css_text += child->text;
      }
    }
    if (!css_text.empty()) {
      out.push_back(std::move(css_text));
    }
  }
  for (const auto& child : node.children) {
    collect_style_texts(*child, out);
  }
}

static int resolve_side(const std::optional<gfx::Length>& len, int containing_width, int def) {
  if (!len) return def;
  if (len->is_auto) return def;
  if (len->percent) return static_cast<int>(containing_width * len->value / 100.0);
  return static_cast<int>(len->value);
}

// Resolve an inset (top/right/bottom/left) length to pixels. `reference` is
// the containing width (horizontal insets) or height (vertical insets).
static int inset_px(const gfx::Length& l, int reference) {
  if (l.is_auto) return 0;
  if (l.percent) return static_cast<int>(reference * l.value / 100.0);
  return static_cast<int>(l.value);
}

// Resolve a resource URL (e.g.  src) against a base file:// URL.
// Relative paths are resolved against the base URL's directory.
static std::string resolve_resource_url(std::string_view base_url,
                                         std::string_view resource) {
  // Already absolute.
  if (!resource.empty() && resource[0] == '/')
    return std::string(resource);
  // file:// scheme — strip it and treat the rest as a path.
  if (resource.rfind("file://", 0) == 0)
    return std::string(resource.substr(7));
  // Relative to the base URL's directory.
  std::string base(base_url);
  // Strip file:// scheme if present.
  if (base.rfind("file://", 0) == 0)
    base = base.substr(7);
  // Keep only the directory part.
  std::size_t slash = base.find_last_of('/');
  if (slash != std::string::npos)
    base = base.substr(0, slash + 1);
  else
    base = "./";
  return base + std::string(resource);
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
    // Auto width fills the containing block identically under both box-sizing
    // models, so no border-box adjustment here.
    int w = containing_width - ml - mr - pl - pr - bl - br;
    if (w < 0) w = 0;
    return w;
  }
  int w;
  if (box.style.width.percent) {
    w = static_cast<int>(containing_width * box.style.width.value / 100.0);
  } else {
    w = static_cast<int>(box.style.width.value);
  }
  // box-sizing: border-box — the specified width *includes* padding and
  // border, so the content width is that value minus them. (Under the default
  // content-box, width is already the content width.)
  if (box.style.box_sizing == css::BoxSizing::BorderBox) {
    w -= pl + pr + bl + br;
    if (w < 0) w = 0;
  }
  return w;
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
    auto lbs = flow_inline(tmp, segs, metrics, {}, {});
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
    // Apply margin-left like block children do.
    const int child_ml = is_row ? resolve_side(items[i]->style.margin.left, content_x, 0)
                                : resolve_side(items[i]->style.margin.top, content_x, 0);
    const int main_pos = cursor + child_ml;
    int cross_pos = is_row ? content_y : content_x;
    // align-self overrides the container's align-items for this item.
    const css::AlignItems item_align = [&]() {
        if (items[i]->style.align_self == css::AlignSelf::Auto) return box.style.align_items;
        switch (items[i]->style.align_self) {
          case css::AlignSelf::FlexStart: return css::AlignItems::FlexStart;
          case css::AlignSelf::FlexEnd: return css::AlignItems::FlexEnd;
          case css::AlignSelf::Center: return css::AlignItems::Center;
          case css::AlignSelf::Baseline: return css::AlignItems::Baseline;
          case css::AlignSelf::Stretch: return css::AlignItems::Stretch;
          default: return box.style.align_items;
        }
    }();
    switch (item_align) {
      case css::AlignItems::Center:
        cross_pos += (container_cross - cross_sz[i]) / 2;
        break;
      case css::AlignItems::FlexEnd:
        cross_pos += (container_cross - cross_sz[i]);
        break;
      case css::AlignItems::Stretch:
      case css::AlignItems::FlexStart:
      case css::AlignItems::Baseline:
      default:
        break;
    }
    Box* it = items[i];
    const int dx = is_row ? (main_pos - it->content_box.x) : (cross_pos - it->content_box.x);
    const int dy = is_row ? (cross_pos - it->content_box.y) : (main_pos - it->content_box.y);
    offset_subtree(*it, dx, dy);
    const int child_mr = is_row ? resolve_side(items[i]->style.margin.right, content_x, 0)
                                : resolve_side(items[i]->style.margin.bottom, content_x, 0);
    cursor += main_sz[i] + child_mr + step;
  }
}

// Forward declarations: layout_box and layout_flex call each other.
void layout_box(Box& box, int containing_width, int content_x, int content_y,
                const InlineMetrics& metrics, int override_w,
                int viewport_width, int viewport_height,
                const std::vector<gfx::Rect>& left_floats = {},
                const std::vector<gfx::Rect>& right_floats = {});
// Positions an absolutely/fixed-positioned child out of flow, relative to its
// containing block (defined after layout_box).
void layout_absolute_child(Box& child, const InlineMetrics& metrics,
                           int viewport_width, int viewport_height);

// Lay out a flex container's block-level children along the main axis and
// return the container's content height. Phase 3 subset: no wrap, no reverse.
int layout_flex(Box& box, int content_w, int content_x, int content_y,
                const InlineMetrics& metrics, int viewport_width,
                int viewport_height,
                const std::vector<gfx::Rect>& left_floats = {},
                const std::vector<gfx::Rect>& right_floats = {}) {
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

  // Base main sizes. flex-basis (when not auto) overrides width as the
  // starting main size; otherwise fall back to width / content width.
  if (is_row) {
    for (int i = 0; i < n; ++i) {
      const auto& basis = items[i]->style.flex_basis;
      std::optional<gfx::Length> fb = basis.is_auto ? std::nullopt
                                                    : std::optional<gfx::Length>(basis);
      if (fb) {
        main_sz[i] = resolve_side(*fb, content_w, 0);
      } else {
        main_sz[i] = (!items[i]->style.width.is_auto && !items[i]->style.width.percent)
                         ? resolve_content_width(*items[i], content_w)
                         : max_content_width(*items[i], metrics);
      }
    }

    if (box.style.flex_wrap == css::FlexWrap::NoWrap) {
      int used = main_gap * (n - 1);
      for (int b : main_sz) used += b;
      const int free_space = content_w - used;
      if (free_space > 0 && total_grow > 0) {
        for (int i = 0; i < n; ++i) {
          main_sz[i] += static_cast<int>(free_space * items[i]->style.flex_grow / total_grow);
        }
      } else if (free_space < 0) {
        // flex-shrink: proportionally reduce items that allow shrinking.
        double total_shrink = 0;
        for (int i = 0; i < n; ++i) {
          if (items[i]->style.flex_shrink > 0) {
            total_shrink += items[i]->style.flex_shrink * main_sz[i];
          }
        }
        if (total_shrink > 0) {
          for (int i = 0; i < n; ++i) {
            if (items[i]->style.flex_shrink > 0) {
              const int shrink = static_cast<int>(
                  free_space * items[i]->style.flex_shrink * main_sz[i] / total_shrink);
              main_sz[i] += shrink;
              if (main_sz[i] < 0) main_sz[i] = 0;
            }
          }
        }
      }
      // Lay items out at their main width; cross size = resulting height.
      int max_cross = 0;
      for (int i = 0; i < n; ++i) {
        layout_box(*items[i], main_sz[i], content_x, content_y, metrics, main_sz[i],
                   viewport_width, viewport_height, left_floats, right_floats);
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

    // flex-wrap: wrap — greedily break items into lines that fit content_w,
    // then lay out and position each line, stacking the lines on the cross
    // axis. (Row direction only; column wrap is a follow-up.)
    std::vector<std::vector<int>> lines;
    {
      std::vector<int> cur;
      int cur_used = 0;
      for (int i = 0; i < n; ++i) {
        const int ml = resolve_side(items[i]->style.margin.left, content_w, 0);
        const int mr = resolve_side(items[i]->style.margin.right, content_w, 0);
        const int footprint = main_sz[i] + ml + mr;
        const int needed = cur.empty() ? footprint : cur_used + main_gap + footprint;
        if (!cur.empty() && needed > content_w) {
          lines.push_back(cur);
          cur.clear();
          cur_used = 0;
        }
        cur.push_back(i);
        cur_used += (cur.size() > 1 ? main_gap : 0) + footprint;
      }
      if (!cur.empty()) lines.push_back(cur);
    }

    int line_cross = content_y;
    for (auto& line : lines) {
      // Distribute free space within this line via flex-grow.
      double line_grow = 0;
      int line_used = main_gap * (static_cast<int>(line.size()) - 1);
      for (int idx : line) {
        line_grow += items[idx]->style.flex_grow;
        line_used += main_sz[idx];
      }
      const int line_free = content_w - line_used;
      if (line_free > 0 && line_grow > 0) {
        for (int idx : line) {
          main_sz[idx] +=
              static_cast<int>(line_free * items[idx]->style.flex_grow / line_grow);
        }
      } else if (line_free < 0) {
        // flex-shrink within the line.
        double line_shrink = 0;
        for (int idx : line) {
          if (items[idx]->style.flex_shrink > 0) {
            line_shrink += items[idx]->style.flex_shrink * main_sz[idx];
          }
        }
        if (line_shrink > 0) {
          for (int idx : line) {
            if (items[idx]->style.flex_shrink > 0) {
              const int shrink = static_cast<int>(
                  line_free * items[idx]->style.flex_shrink * main_sz[idx] / line_shrink);
              main_sz[idx] += shrink;
              if (main_sz[idx] < 0) main_sz[idx] = 0;
            }
          }
        }
      }
      // Lay out this line's items at the line's cross offset.
      int line_max_cross = 0;
      for (int idx : line) {
        layout_box(*items[idx], main_sz[idx], content_x, line_cross, metrics, main_sz[idx],
                   viewport_width, viewport_height, left_floats, right_floats);
        cross_sz[idx] = items[idx]->border_box.h;
        line_max_cross = std::max(line_max_cross, cross_sz[idx]);
      }
      // Position items within the line (justify-content on main, align-items
      // on cross) — reuses the single-line placer.
      std::vector<Box*> line_items;
      std::vector<int> line_main, line_crossv;
      line_items.reserve(line.size());
      for (int idx : line) {
        line_items.push_back(items[idx]);
        line_main.push_back(main_sz[idx]);
        line_crossv.push_back(cross_sz[idx]);
      }
      position_flex_items(box, line_items, line_main, line_crossv, content_w,
                          line_max_cross, content_x, line_cross, main_gap, is_row);
      line_cross += line_max_cross;
    }

    int container_cross = line_cross - content_y;
    if (!box.style.height.is_auto && !box.style.height.percent) {
      container_cross = static_cast<int>(box.style.height.value);
      if (box.style.box_sizing == css::BoxSizing::BorderBox) {
        const int cpt = resolve_side(box.style.padding.top, content_w, 0);
        const int cpb = resolve_side(box.style.padding.bottom, content_w, 0);
        const int cbt = css::border_width(box.style, css::Side::Top, content_w);
        const int cbb = css::border_width(box.style, css::Side::Bottom, content_w);
        container_cross -= cpt + cpb + cbt + cbb;
        if (container_cross < 0) container_cross = 0;
      }
    }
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
    layout_box(*items[i], item_w, content_x, content_y, metrics, item_w,
               viewport_width, viewport_height, left_floats, right_floats);
    main_sz[i] = items[i]->border_box.h;
    max_cross_w = std::max(max_cross_w, items[i]->margin_box.w);
  }
  int container_main = main_gap * (n - 1);
  for (int b : main_sz) container_main += b;
  if (!box.style.height.is_auto && !box.style.height.percent) {
    int explicit_h = static_cast<int>(box.style.height.value);
    if (box.style.box_sizing == css::BoxSizing::BorderBox) {
      const int cpt = resolve_side(box.style.padding.top, content_w, 0);
      const int cpb = resolve_side(box.style.padding.bottom, content_w, 0);
      const int cbt = css::border_width(box.style, css::Side::Top, content_w);
      const int cbb = css::border_width(box.style, css::Side::Bottom, content_w);
      explicit_h -= cpt + cpb + cbt + cbb;
      if (explicit_h < 0) explicit_h = 0;
    }
    const int free_space = explicit_h - container_main;
    if (free_space > 0 && total_grow > 0) {
      for (int i = 0; i < n; ++i) {
        main_sz[i] += static_cast<int>(free_space * items[i]->style.flex_grow / total_grow);
      }
      container_main = explicit_h;
    } else if (free_space < 0) {
      double total_shrink = 0;
      for (int i = 0; i < n; ++i) {
        if (items[i]->style.flex_shrink > 0) {
          total_shrink += items[i]->style.flex_shrink * main_sz[i];
        }
      }
      if (total_shrink > 0) {
        for (int i = 0; i < n; ++i) {
          if (items[i]->style.flex_shrink > 0) {
            const int shrink = static_cast<int>(
                free_space * items[i]->style.flex_shrink * main_sz[i] / total_shrink);
            main_sz[i] += shrink;
            if (main_sz[i] < 0) main_sz[i] = 0;
          }
        }
      }
    }
  }
  position_flex_items(box, items, main_sz, cross_sz, container_main, max_cross_w,
                      content_x, content_y, main_gap, is_row);
  return container_main;
}

void layout_box(Box& box, int containing_width, int content_x, int content_y,
                const InlineMetrics& metrics, int override_w,
                int viewport_width, int viewport_height,
                const std::vector<gfx::Rect>& parent_left_floats,
                const std::vector<gfx::Rect>& parent_right_floats) {
  if (box.display == BoxDisplay::None) return;
  if (box.display == BoxDisplay::Inline) return;

  // Floats laid out so far (border_box in content-box coordinates).
  // Start with floats from the parent (siblings of this box), then add floats
  // from this box's own children as they are laid out.
  std::vector<gfx::Rect> left_floats = parent_left_floats;
  std::vector<gfx::Rect> right_floats = parent_right_floats;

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

  // Collapsed margins are applied to this box's own margin edge after its
  // children are laid out; keep mutable copies of the originating values.
  int box_content_y = content_y;
  int effective_mt = mt;
  int effective_mb = mb;

  box.content_box = gfx::Rect{content_x, content_y, content_w, 0};
  box.padding_box = gfx::Rect{content_x - pl, content_y - pt, content_w + pl + pr, 0};
  box.border_box = gfx::Rect{content_x - pl - bl, content_y - pt - bt,
                             content_w + pl + pr + bl + br, 0};
  box.margin_box = gfx::Rect{content_x - pl - bl - ml, content_y - pt - bt - mt,
                             content_w + pl + pr + bl + br + ml + mr, 0};

  box.line_boxes.clear();
  int content_h = 0;
  if (box.display == BoxDisplay::Flex) {
    content_h = layout_flex(box, content_w, content_x, content_y, metrics,
                            viewport_width, viewport_height);
  } else {
    // Walk children in order. Consecutive inline-level children accumulate into
    // a group that is flowed into line boxes; block-level children are sized
    // recursively and stacked, collapsing adjacent vertical margins.
    int cursor_y = content_y;
    int prev_margin_bottom = 0;
    bool first = true;
    bool inline_before_first = false;  // collapsible whitespace has no line runs
    bool collapse_top = false;
    int first_child_mt = 0;
    int last_block_child_mb = 0;
    bool last_was_block = false;
    std::vector<FlowSegment> group;
    auto flush_group = [&]() {
      if (group.empty()) return;
      auto lbs = flow_inline(box, group, metrics, left_floats, right_floats);
      const int base = cursor_y - content_y;
      int group_h = 0;
      bool has_inline = false;
      for (auto& lb : lbs) {
        if (!lb.runs.empty()) has_inline = true;
        lb.y += base;
        box.line_boxes.push_back(std::move(lb));
      }
      if (!lbs.empty()) {
        group_h = lbs.back().y + lbs.back().height - base;
      }
      if (has_inline) {
        if (first) inline_before_first = true;
        last_was_block = false;
      }
      cursor_y += group_h;
      group.clear();
    };

    for (auto& child : box.children) {
      if (child->display == BoxDisplay::None) continue;
      // Absolutely/fixed positioned children are out of normal flow: they are
      // placed relative to their containing block and affect neither siblings
      // nor the parent's height. (Flex containers with positioned children are
      // a deferred edge case.)
      if (child->style.position == css::Position::Absolute ||
          child->style.position == css::Position::Fixed) {
        flush_group();
        layout_absolute_child(*child, metrics, viewport_width, viewport_height);
        continue;
      }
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
        const int fpt = resolve_side(child->style.padding.top, content_w, 0);
        const int fpr = resolve_side(child->style.padding.right, content_w, 0);
        const int fpb = resolve_side(child->style.padding.bottom, content_w, 0);
        const int fpl = resolve_side(child->style.padding.left, content_w, 0);
        const int fbt = css::border_width(child->style, css::Side::Top, content_w);
        const int fbr = css::border_width(child->style, css::Side::Right, content_w);
        const int fbb = css::border_width(child->style, css::Side::Bottom, content_w);
        const int fbl = css::border_width(child->style, css::Side::Left, content_w);
        // A float clears the preceding block's margin-bottom, so its margin top
        // aligns with the first line box of the following inline content.
        // layout_box takes the content-box top, so add margin+border+padding.
        const int float_top = cursor_y + std::max(child_mt, prev_margin_bottom);
        layout_box(*child, content_w, content_x,
                   float_top + child_mt + fbt + fpt, metrics, -1,
                   viewport_width, viewport_height, {}, {});

        // Anchor left/right floats. Start at float_top; if previous floats
        // occupy that edge, place next to them when they overlap vertically and
        // there is room, otherwise drop below the lowest overlapping float.
        const int margin_w = child->content_box.w + fpl + fpr + fbl + fbr + child_ml + child_mr;
        const int margin_h = child->content_box.h + fpt + fpb + fbt + fbb + child_mt + child_mb;
        const int box_x = box.content_box.x;
        const int box_y = box.content_box.y;
        int place_y = float_top;
        int place_x = (child->style.float_ == css::Float::Left)
                          ? content_x
                          : content_x + content_w - margin_w;
        bool placed = false;
        for (int tries = 0; tries < 64 && !placed; ++tries) {
          int left_edge = 0;
          int right_edge = content_w;
          for (const auto& f : left_floats) {
            const int fy = f.y - box_y;
            if (fy < place_y + margin_h && fy + f.h > place_y)
              left_edge = std::max(left_edge, static_cast<int>((f.x - box_x) + f.w));
          }
          for (const auto& f : right_floats) {
            const int fy = f.y - box_y;
            if (fy < place_y + margin_h && fy + f.h > place_y)
              right_edge = std::min(right_edge, static_cast<int>(f.x - box_x));
          }
          const int cand_x = (child->style.float_ == css::Float::Left)
                                 ? content_x + left_edge
                                 : content_x + right_edge - margin_w;
          const bool fits = (child->style.float_ == css::Float::Left)
                                ? (left_edge + margin_w <= right_edge)
                                : (left_edge <= right_edge - margin_w);
          if (fits) {
            place_x = cand_x;
            placed = true;
            break;
          }
          int next_y = place_y + 1;
          for (const auto& f : left_floats) {
            const int fy = f.y - box_y;
            if (fy < place_y + margin_h && fy + f.h > place_y) next_y = std::max(next_y, fy + f.h);
          }
          for (const auto& f : right_floats) {
            const int fy = f.y - box_y;
            if (fy < place_y + margin_h && fy + f.h > place_y) next_y = std::max(next_y, fy + f.h);
          }
          if (next_y <= place_y) break;
          place_y = next_y;
        }
        if (!placed) place_x = (child->style.float_ == css::Float::Left) ? content_x : content_x + content_w - margin_w;
        const int dy = place_y - child->margin_box.y;
        const int dx = place_x - child->margin_box.x;
        // layout_box positioned the float as if at content_x; shift subtree so
        // the float's own children move with it.
        if (dx != 0 || dy != 0) offset_subtree(*child, dx, dy);
        // Record float margin box in absolute (document) coordinates for inline
        // wrap-around. Text flows around the float's margin box, not just its
        // border box, so there's always margin space between float and text.
        // flow_inline converts from absolute to the block's content-box coordinates.
        gfx::Rect float_box{
            child->margin_box.x,
            child->margin_box.y,
            child->margin_box.w,
            child->margin_box.h};
        if (child->style.float_ == css::Float::Left) {
          left_floats.push_back(float_box);
        } else {
          right_floats.push_back(float_box);
        }
        continue;
      }

      const int child_mt = resolve_side(child->style.margin.top, content_w, 0);
      const int child_ml = resolve_side(child->style.margin.left, content_w, 0);
      const int child_mr = resolve_side(child->style.margin.right, content_w, 0);
      const int child_pl = resolve_side(child->style.padding.left, content_w, 0);
      const int child_pr = resolve_side(child->style.padding.right, content_w, 0);
      const int child_bl = css::border_width(child->style, css::Side::Left, content_w);
      const int child_br = css::border_width(child->style, css::Side::Right, content_w);
      const int child_frame_w = child_pl + child_pr + child_bl + child_br;

      // Auto horizontal margins for centering (margin: auto)
      bool ml_auto = child->style.margin.left && child->style.margin.left->is_auto;
      bool mr_auto = child->style.margin.right && child->style.margin.right->is_auto;

      // Parent-first-child margin collapse: first block child's top margin
      // collapses with parent's top margin when parent has no padding-top,
      // border-top, or inline content before this child.
      int gap;
      if (first) {
        collapse_top = !inline_before_first && pt == 0 && bt == 0;
        first_child_mt = child_mt;
        // The child's border box starts after the larger of the two margins;
        // the parent's own box is moved down below to match it.
        gap = collapse_top ? std::max(child_mt, mt) - mt : child_mt;
      } else {
        gap = std::max(prev_margin_bottom, child_mt);
      }

      // layout_box takes the *content* origin; shift by margin + padding +
      // border so the child's border box starts where flow says it should.
      layout_box(*child, content_w,
                 content_x + child_ml + child_pl + child_bl,
                 cursor_y + gap + resolve_side(child->style.padding.top, content_w, 0) +
                     css::border_width(child->style, css::Side::Top, content_w),
                 metrics, -1, viewport_width, viewport_height,
                 left_floats, right_floats);

      // Auto horizontal margins: center the child within parent's content area
      const int auto_space =
          std::max(0, content_w - child_frame_w - child->content_box.w);
      if (ml_auto && mr_auto) {
        child->content_box.x = content_x + child_pl + child_bl + auto_space / 2;
      } else if (ml_auto) {
        child->content_box.x = content_x + child_pl + child_bl + auto_space;
      } else if (mr_auto) {
        child->content_box.x = content_x + child_ml + child_pl + child_bl;
      }

      // Recompute derived rects after potential repositioning
      child->padding_box.x = child->content_box.x - child_pl;
      child->border_box.x = child->padding_box.x - child_bl;
      child->margin_box.x = child->border_box.x - child_ml;
      child->margin_box.w = child->border_box.w + child_ml + child_mr;

      // A child's own padding/bottom border does not stop its bottom margin
      // from collapsing with a sibling or with this parent's bottom margin.
      // Use the child's *computed* margin edge: its own bottom margin may have
      // collapsed with its last descendant.
      const int child_eff_mb = child->margin_box.y + child->margin_box.h -
                               (child->border_box.y + child->border_box.h);
      prev_margin_bottom = child_eff_mb;
      last_block_child_mb = child_eff_mb;
      last_was_block = true;
      cursor_y = child->border_box.y + child->border_box.h;
      // position: relative or sticky — a visual offset from the normal flow
      // position. cursor_y above already used the un-offset position, so later
      // siblings are unaffected (the box still occupies its original slot).
      // Sticky elements are treated like relative here; true sticking to the
      // viewport during scroll requires scroll-aware layout (deferred).
      if (child->style.position == css::Position::Relative ||
          child->style.position == css::Position::Sticky) {
        int rdx = 0, rdy = 0;
        if (!child->style.inset[3].is_auto) {
          rdx = inset_px(child->style.inset[3], content_w);   // left
        } else if (!child->style.inset[1].is_auto) {
          rdx = -inset_px(child->style.inset[1], content_w);  // right
        }
        if (!child->style.inset[0].is_auto) {
          rdy = inset_px(child->style.inset[0], content_w);   // top
        } else if (!child->style.inset[2].is_auto) {
          rdy = -inset_px(child->style.inset[2], content_w);  // bottom
        }
        if (rdx != 0 || rdy != 0) offset_subtree(*child, rdx, rdy);
      }
      first = false;
    }
    flush_group();
    content_h = cursor_y - content_y;

    // Last-child margin collapse: the last in-flow block child's bottom margin
    // becomes this parent's bottom margin, and the parent's border box ends at
    // the child's border edge (no duplicated margin inside the content height).
    if (last_was_block && pb == 0 && bb == 0) {
      effective_mb = std::max(mb, last_block_child_mb);
    }
    // First-child collapse moves the parent's border box down to the child's
    // border edge; shorten the content by the same amount so the bottom edge
    // stays put. The margin box keeps its original top edge.
    if (collapse_top && first_child_mt > mt) {
      const int delta = first_child_mt - mt;
      box_content_y += delta;
      content_h -= delta;
      effective_mt = first_child_mt;
    }
  }
  if (!box.style.height.is_auto) {
    if (!box.style.height.percent) {
      content_h = static_cast<int>(box.style.height.value);
      if (box.style.box_sizing == css::BoxSizing::BorderBox) {
        content_h -= pt + pb + bt + bb;
        if (content_h < 0) content_h = 0;
      }
    }
    // percent height against an auto containing block stays natural (deferred).
  }

  box.content_box = gfx::Rect{content_x, box_content_y, content_w, content_h};
  box.padding_box = gfx::Rect{content_x - pl, box_content_y - pt,
                              content_w + pl + pr, content_h + pt + pb};
  box.border_box = gfx::Rect{content_x - pl - bl, box_content_y - pt - bt,
                             content_w + pl + pr + bl + br,
                             content_h + pt + pb + bt + bb};
  box.margin_box = gfx::Rect{box.border_box.x - ml, box.border_box.y - effective_mt,
                             box.border_box.w + ml + mr,
                             box.border_box.h + effective_mt + effective_mb};
}

// Lay out an absolutely/fixed positioned box out of flow, relative to its
// containing block. Insets position the border box; width is explicit or a
// percentage, stretched between left+right when both are set, else
// shrink-to-fit; height is explicit (honored by layout_box) or content-based.
//
// Limitations (D.2a): `fixed` is positioned against the document root rather
// than a scrolling viewport; shrink-to-fit uses natural content width; an
// all-`auto` inset pair falls back to the containing-block edge (not the exact
// static position). z-index paint ordering is a separate step (D.2b).
void layout_absolute_child(Box& child, const InlineMetrics& metrics,
                           int viewport_width, int viewport_height) {
  const Box* cb = nullptr;
  // `position: fixed` positions against the viewport (the window), not the
  // document root. `layout_boxes` passes the real viewport dimensions which
  // are wider than the document content width (which excludes padding).
  int cb_x = 0, cb_y = 0;
  int cb_w = 0, cb_h = 0;
  if (child.style.position == css::Position::Fixed && viewport_width > 0) {
    cb_w = viewport_width;
    cb_h = viewport_height;
  } else {
    // absolute: nearest positioned ancestor, else the root.
    cb = nullptr;
    for (const Box* p = child.parent; p; p = p->parent) {
      if (p->style.position != css::Position::Static) {
        cb = p;
        break;
      }
    }
    if (!cb) {
      const Box* r = &child;
      while (r->parent) r = r->parent;
      cb = r;
    }
    cb_x = cb->padding_box.x;
    cb_y = cb->padding_box.y;
    cb_w = cb->padding_box.w;
    cb_h = cb->padding_box.h;
  }

  // Padding + border of the child (border-box <-> content-box math).
  const int pl = resolve_side(child.style.padding.left, cb_w, 0);
  const int pr = resolve_side(child.style.padding.right, cb_w, 0);
  const int pt = resolve_side(child.style.padding.top, cb_w, 0);
  const int pbm = resolve_side(child.style.padding.bottom, cb_w, 0);
  const int bl = css::border_width(child.style, css::Side::Left, cb_w);
  const int br = css::border_width(child.style, css::Side::Right, cb_w);
  const int bt = css::border_width(child.style, css::Side::Top, cb_w);
  const int bbm = css::border_width(child.style, css::Side::Bottom, cb_w);
  const int horiz_extra = pl + pr + bl + br;
  (void)pbm;
  (void)bbm;

  const bool top_set = !child.style.inset[0].is_auto;
  const bool right_set = !child.style.inset[1].is_auto;
  const bool bottom_set = !child.style.inset[2].is_auto;
  const bool left_set = !child.style.inset[3].is_auto;

  // Content width.
  int w_content;
  if (left_set && right_set) {
    w_content = cb_w - inset_px(child.style.inset[3], cb_w)
                - inset_px(child.style.inset[1], cb_w) - horiz_extra;
  } else if (!child.style.width.is_auto && !child.style.width.percent) {
    w_content = resolve_content_width(child, cb_w);
  } else if (child.style.width.percent) {
    w_content = static_cast<int>(cb_w * child.style.width.value / 100.0);
  } else {
    w_content = max_content_width(child, metrics) - horiz_extra;  // shrink-to-fit
  }
  if (w_content < 0) w_content = 0;

  // Lay out at the origin first so the height is known (bottom inset needs it).
  layout_box(child, cb_w, 0, 0, metrics, w_content, viewport_width, viewport_height,
             {}, {});
  const int h_border = child.border_box.h;

  // Target border-box position from the insets.
  int target_x, target_y;
  if (left_set) {
    target_x = cb_x + inset_px(child.style.inset[3], cb_w);
  } else if (right_set) {
    target_x = cb_x + cb_w - inset_px(child.style.inset[1], cb_w) - (w_content + horiz_extra);
  } else {
    target_x = cb_x;
  }
  if (top_set) {
    target_y = cb_y + inset_px(child.style.inset[0], cb_h);
  } else if (bottom_set) {
    target_y = cb_y + cb_h - inset_px(child.style.inset[2], cb_h) - h_border;
  } else {
    target_y = cb_y;
  }

  // layout_box placed the content box at (0,0); shift so the border box lands
  // at (target_x, target_y).
  const int content_x = target_x + bl + pl;
  const int content_y = target_y + bt + pt;
  offset_subtree(child, content_x - child.content_box.x,
                 content_y - child.content_box.y);
}

struct BuildState {
  css::ComputedStyle style;  // current style context (inherited/applied)
  std::string href;          // enclosing link href, stamped onto text boxes
  Box* current_box = nullptr;
  std::string base_url;      // base URL of the document, for resolving relative
                             // resource URLs (e.g.  src)
};

// --- Bridge: css_engine resolver output -> legacy layout style DTO ----------
//
// Layout/paint consume css::ComputedStyle (an optional-based DTO). The
// css_engine resolver produces resolver::ComputedStyle (always-set values
// with sentinel units). This adapter maps between them; wherever the legacy
// DTO used nullopt for "unspecified", the resolver's initial/sentinel values
// map back to nullopt so tag-based defaults (resolve_display, link color,
// list markers, hr styling) keep working exactly as before.

static std::optional<gfx::Length> opt_len(const css::Length& l) {
  if (l.unit == css::LengthUnit::Auto) return std::nullopt;
  if (l.unit == css::LengthUnit::Percent) {
    return gfx::Length{static_cast<double>(l.value), true, false};
  }
  return gfx::Length{static_cast<double>(l.value), false, false};
}

static gfx::Length len(const css::Length& l) {
  if (auto o = opt_len(l)) return *o;
  return gfx::Length{0.0, false, true};  // auto
}

static std::optional<gfx::Color> opt_color(const css::Color& c) {
  // Sentinel: the resolver's initial black maps back to "unspecified" so
  // link-blue and other tag defaults still apply.
  if (c.a == 255 && c.r == 0 && c.g == 0 && c.b == 0) return std::nullopt;
  return gfx::Color{c.r, c.g, c.b, c.a};
}

static std::optional<gfx::Color> color_from(const css::Color& c) {
  return gfx::Color{c.r, c.g, c.b, c.a};
}

static css::Display display_from(css::Display d) {
  switch (d) {
    case css::Display::Inline:
    case css::Display::InlineFlex:
    case css::Display::RunIn:
      return css::Display::Inline;
    case css::Display::Flex:
      return css::Display::Flex;
    case css::Display::Grid:
    case css::Display::InlineGrid:
      return css::Display::Grid;
    case css::Display::None:
      return css::Display::None;  // resolve_display treats this as unspecified
    default:
      // Block-like and (unsupported) table displays
      return css::Display::Block;
  }
}

static int weight_from(css::FontWeight w) {
  switch (w) {
    case css::FontWeight::Normal: return 400;   // == W400
    case css::FontWeight::Bold: return 700;     // == W700
    case css::FontWeight::Bolder: return 700;
    case css::FontWeight::Lighter: return 400;
    case css::FontWeight::W100: return 100;
    case css::FontWeight::W200: return 200;
    case css::FontWeight::W300: return 300;
    case css::FontWeight::W500: return 500;
    case css::FontWeight::W600: return 600;
    case css::FontWeight::W800: return 800;
    case css::FontWeight::W900: return 900;
  }
  return 400;
}

static css::ListStyleType list_style_from(css::ListStyleType t) {
  switch (t) {
    case css::ListStyleType::None: return css::ListStyleType::None;
    case css::ListStyleType::Circle: return css::ListStyleType::Circle;
    case css::ListStyleType::Square: return css::ListStyleType::Square;
    case css::ListStyleType::Decimal: return css::ListStyleType::Decimal;
    case css::ListStyleType::Disc: return css::ListStyleType::Disc;  // mapped to nullopt below
    default: return css::ListStyleType::Decimal;  // alpha/roman/greek: approximated
  }
}

static css::BorderStyle border_style_from(css::BorderStyle b) {
  switch (b) {
    case css::BorderStyle::Solid: return css::BorderStyle::Solid;
    case css::BorderStyle::Dashed: return css::BorderStyle::Dashed;
    case css::BorderStyle::Dotted: return css::BorderStyle::Dotted;
    case css::BorderStyle::Double: return css::BorderStyle::Double;
    default: return css::BorderStyle::Solid;  // groove/ridge/inset/outset approximated
  }
}

static css::ComputedStyle css_style_from_resolver(
    const hound::css::resolver::ComputedStyle& s) {
  css::ComputedStyle out;
  
  // Display: the legacy nullopt means "tag default"; resolver None maps to
  // css::Display::None which resolve_display already treats as unspecified.
  out.display = display_from(s.display);
  
  out.color = opt_color(s.color);
  
  // Font size: sentinel 16px maps back to nullopt (paint defaults to 16).
  if (s.font_size.unit == css::LengthUnit::Px && s.font_size.value != 16.0f) {
    out.font_size_px = static_cast<int>(s.font_size.value);
  } else if (s.font_size.unit == css::LengthUnit::Percent) {
    out.font_size_px = static_cast<int>(s.font_size.value / 100.0f * 16.0f);
  }
  out.font_weight = weight_from(s.font_weight);
  out.font_family = s.font_family;
  
  // Text decoration (bit flags in the engine, bools in the DTO)
  using TDL = css::TextDecorationLine;
  out.text_decoration_underline =
      (static_cast<int>(s.text_decoration_line) & static_cast<int>(TDL::Underline)) != 0;
  out.text_decoration_line_through =
      (static_cast<int>(s.text_decoration_line) & static_cast<int>(TDL::LineThrough)) != 0;
  out.text_decoration_explicit = s.text_decoration_line != TDL::None;
  
  if (s.background_color) {
    out.background_color = color_from(*s.background_color);
  }
  
  switch (s.text_align) {
    case css::TextAlign::Center: out.text_align = css::TextAlign::Center; break;
    case css::TextAlign::Right:
    case css::TextAlign::End: out.text_align = css::TextAlign::Right; break;
    default: out.text_align = css::TextAlign::Left; break;  // Justify: not laid out yet
  }
  
  // Line height: resolver keeps `Normal` as a sentinel; paint maps nullopt
  // to the font's default.
  if (s.line_height.unit != css::LengthUnit::Normal) {
    out.line_height = opt_len(s.line_height);
  }
  
  out.width = len(s.width);
  out.height = len(s.height);
  out.box_sizing = s.box_sizing;
  out.position = s.position;
  out.z_index = static_cast<int>(s.z_index);
  for (int i = 0; i < 4; ++i) out.inset[i] = len(s.inset[i]);
  
  // Edge order in the engine and the DTO: top, right, bottom, left
  static const css::Side sides[4] = {css::Side::Top, css::Side::Right,
                                     css::Side::Bottom, css::Side::Left};
  auto set_edge = [](auto& edges, css::Side side, auto value) {
    switch (side) {
      case css::Side::Top: edges.top = std::move(value); break;
      case css::Side::Right: edges.right = std::move(value); break;
      case css::Side::Bottom: edges.bottom = std::move(value); break;
      case css::Side::Left: edges.left = std::move(value); break;
    }
  };
  
  for (int i = 0; i < 4; ++i) {
    // Keep an explicit `auto` margin distinguishable from "unspecified":
    // the layout layer uses it for horizontal centering.
    if (s.margin[i].unit == css::LengthUnit::Auto) {
      set_edge(out.margin, sides[i], gfx::Length{0.0, false, true, false});
    } else {
      set_edge(out.margin, sides[i], opt_len(s.margin[i]));
    }
    set_edge(out.padding, sides[i], opt_len(s.padding[i]));
    // Border width: 0 means "unspecified" (keeps the hr hack and the
    // uniform-shorthand fallback in css::border_width working).
    if (s.border_width[i].unit == css::LengthUnit::Px && s.border_width[i].value > 0) {
      set_edge(out.border_widths, sides[i],
               gfx::Length{static_cast<double>(s.border_width[i].value), false, false});
    }
    if (s.border_style[i] != css::BorderStyle::None &&
        s.border_style[i] != css::BorderStyle::Hidden) {
      set_edge(out.border_styles, sides[i], border_style_from(s.border_style[i]));
    }
    set_edge(out.border_colors, sides[i], color_from(s.border_color[i]));
  }
  
  // List markers: the resolver's initial Disc maps back to nullopt so the
  // layout's <ol>-vs-<ul> fallback still fires.
  auto lst = list_style_from(s.list_style_type);
  if (lst != css::ListStyleType::Disc) {
    out.list_style_type = lst;
  }
  
  // Flexbox
  out.flex_direction = (s.flex_direction == css::FlexDirection::Column ||
                        s.flex_direction == css::FlexDirection::ColumnReverse)
                           ? css::FlexDirection::Column
                           : css::FlexDirection::Row;
  switch (s.justify_content) {
    case css::JustifyContent::Center: out.justify_content = css::JustifyContent::Center; break;
    case css::JustifyContent::FlexEnd: out.justify_content = css::JustifyContent::FlexEnd; break;
    case css::JustifyContent::SpaceBetween: out.justify_content = css::JustifyContent::SpaceBetween; break;
    case css::JustifyContent::SpaceAround: out.justify_content = css::JustifyContent::SpaceAround; break;
    default: out.justify_content = css::JustifyContent::FlexStart; break;
  }
  switch (s.align_items) {
    case css::AlignItems::FlexStart: out.align_items = css::AlignItems::FlexStart; break;
    case css::AlignItems::Center: out.align_items = css::AlignItems::Center; break;
    case css::AlignItems::FlexEnd: out.align_items = css::AlignItems::FlexEnd; break;
    default: out.align_items = css::AlignItems::Stretch; break;
  }
  if (s.row_gap.unit == css::LengthUnit::Px && s.row_gap.value > 0) {
    out.row_gap = gfx::Length{static_cast<double>(s.row_gap.value), false, false};
  }
  if (s.column_gap.unit == css::LengthUnit::Px && s.column_gap.value > 0) {
    out.column_gap = gfx::Length{static_cast<double>(s.column_gap.value), false, false};
  }
  out.flex_grow = s.flex_grow;
  out.flex_shrink = s.flex_shrink;
  out.flex_basis = len(s.flex_basis);
  out.flex_wrap = s.flex_wrap;
  switch (s.align_self) {
    case css::AlignSelf::Auto: out.align_self = css::AlignSelf::Auto; break;
    case css::AlignSelf::FlexStart: out.align_self = css::AlignSelf::FlexStart; break;
    case css::AlignSelf::FlexEnd: out.align_self = css::AlignSelf::FlexEnd; break;
    case css::AlignSelf::Center: out.align_self = css::AlignSelf::Center; break;
    case css::AlignSelf::Baseline: out.align_self = css::AlignSelf::Baseline; break;
    case css::AlignSelf::Stretch: out.align_self = css::AlignSelf::Stretch; break;
  }
  out.order = s.order;
  
  out.float_ = (s.float_ == css::Float::Left) ? css::Float::Left
              : (s.float_ == css::Float::Right) ? css::Float::Right
              : css::Float::None;

  // Overflow: bridge from engine enum to DTO enum (same underlying values).
  out.overflow_x = s.overflow_x;
  out.overflow_y = s.overflow_y;

  return out;
}

// Index computed styles by DOM node from the resolved styled tree.
void collect_resolved_styles(
    const hound::css::resolver::StyledNode* node,
    std::unordered_map<const dom::Node*,
                       const hound::css::resolver::ComputedStyle*>& out) {
  if (!node) return;
  if (node->dom_node && node->pseudo_type.empty()) {
    out[node->dom_node] = &node->style;
  }
  for (const auto& child : node->children) {
    collect_resolved_styles(child.get(), out);
  }
}

// Style pass: walk the DOM tree, compute each element's style, and build the
// styled box tree. No geometry is computed here — content_box and line_boxes
// are left empty; layout_box() fills them in pass 2.
void build_boxes(const dom::Node& node, DocumentLayout& layout, BuildState& state,
                 const std::unordered_map<const dom::Node*,
                                          const hound::css::resolver::ComputedStyle*>& style_map,
                 const std::string& base_url) {
  if (node.type == dom::NodeType::Text) {
    // Text becomes an anonymous inline box carrying the current text style.
    // Border/background belong to the element box, not to each text run.
    // Only strip decorations when the text is directly inside a block
    // container; inline-element decorations (e.g. <span style="border">) are
    // carried on their text runs in this simplified layout model.
    auto tb = std::make_shared<Box>();
    tb->display = BoxDisplay::Inline;
    tb->text = node.text;
    tb->href = state.href;
    tb->style = state.style;
    // Text runs are anonymous inline boxes. `position` and `float` are NOT
    // inherited CSS properties, but copying the parent style would make the
    // text child of an absolutely/fixed positioned block leave normal inline
    // flow (dropped from line boxes, misplaced). Reset them so text stays in
    // the parent's inline flow.
    tb->style.position = css::Position::Static;
    tb->style.float_ = css::Float::None;
    const bool parent_is_inline =
        state.current_box && state.current_box->display == BoxDisplay::Inline;
    if (!parent_is_inline) {
      tb->style.border_widths = {};
      tb->style.border_width = std::nullopt;
      tb->style.border_styles = {};
      tb->style.border_colors = {};
      tb->style.border_color = std::nullopt;
      tb->style.background_color = std::nullopt;
    }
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

  css::ComputedStyle computed;
  if (node.type == dom::NodeType::Element) {
    if (auto it = style_map.find(&node); it != style_map.end()) {
      computed = css_style_from_resolver(*it->second);
    }
  }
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
      // Minimal fallback only when UA/author rules produced no border.
      // Spacing comes from UA stylesheet (margin: 0.5em auto) so it follows
      // normal margin collapsing and vertical rhythm.
      if (!computed.border_widths.top && !computed.border_width) {
        box->style.border_widths.top = gfx::Length{1.0, false, false};
      }
      if (!computed.border_widths.bottom && !computed.border_width) {
        box->style.border_widths.bottom = gfx::Length{1.0, false, false};
      }
      if (!computed.border_colors.top && !computed.border_color) {
        box->style.border_colors.top = gfx::rgb(128, 128, 128);
        box->style.border_colors.bottom = gfx::rgb(192, 192, 192);
      }
      if (!computed.border_styles.top) {
        box->style.border_styles.top = css::BorderStyle::Solid;
        box->style.border_styles.bottom = css::BorderStyle::Solid;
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
        // Indent comes from UA ul/ol padding-left (40px). Do not add extra
        // li margin here or lists become double-indented.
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
    if (node.name == "img") {
      // Replaced element: load the image from `src` and use its intrinsic
      // dimensions as the box size. Resolve relative URLs against the document
      // base URL.
      if (const auto* src = dom::find_attr(node, "src")) {
        std::string resolved_src = resolve_resource_url(state.base_url, *src);
        if (auto loaded = gfx::load_image(resolved_src)) {
          box->image = std::make_shared<gfx::Image>(std::move(*loaded));
          box->style.width =
              gfx::Length{static_cast<double>(box->image->width), false, false};
          box->style.height =
              gfx::Length{static_cast<double>(box->image->height), false, false};
        }
      }
      box->display = BoxDisplay::Block;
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
    build_boxes(*child, layout, local, style_map, base_url);
  }
  state.current_box = saved_box;
}

} // namespace

DocumentLayout build(const dom::Node& document,
                     const std::vector<std::string>& extra_css,
                     int viewport_width,
                     int viewport_height,
                     std::string base_url) {
  DocumentLayout layout;
  collect_title(document, layout.title, false);
  layout.title = collapse_whitespace(layout.title);

  // Collect CSS text: inline <style> blocks first, then external stylesheets.
  std::vector<std::string> css_texts;
  collect_style_texts(document, css_texts);
  css_texts.insert(css_texts.end(), extra_css.begin(), extra_css.end());

  // Parse with the strict css_engine tokenizer/parser.
  std::vector<hound::css::Stylesheet> sheets;
  sheets.reserve(css_texts.size());
  for (const auto& css_text : css_texts) {
    hound::css::parser::Parser parser(css_text, "document://");
    sheets.push_back(parser.parse().stylesheet);
  }

  // Cascade + inheritance via the css_engine resolver. The resolver only
  // reads the DOM, so the const-cast is safe.
  hound::css::resolver::ResolverConfig config;
  config.viewport_width = viewport_width;
  config.viewport_height = viewport_height;
  hound::css::resolver::StyleResolver resolver(config);
  auto styled = resolver.resolve(const_cast<dom::Node*>(&document), sheets, "");

  // Index computed styles by DOM node for the box-building pass.
  std::unordered_map<const dom::Node*,
                     const hound::css::resolver::ComputedStyle*> style_map;
  collect_resolved_styles(styled.root.get(), style_map);

  BuildState state;
  state.current_box = &layout.root;
  state.base_url = base_url;
  build_boxes(document, layout, state, style_map, base_url);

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
                                 const InlineMetrics& metrics,
                                 const std::vector<gfx::Rect>& left_floats,
                                 const std::vector<gfx::Rect>& right_floats) {
  std::vector<LineBox> lines;
  const int content_w = block.content_box.w;
  if (content_w <= 0) return lines;

  auto word_width = [&](const Box& b, std::string_view t) -> int {
    if (metrics.width) return metrics.width(b, t);
    return static_cast<int>(t.size()) * 8;  // fallback estimate
  };
  auto run_line_h = [&](const Box& b) -> int {
    if (metrics.line_height) return metrics.line_height(b);
    return 20;
  };
  auto run_ascent = [&](const Box& b) -> int {
    if (metrics.ascent) return metrics.ascent(b);
    return run_line_h(b); // fallback: top-align (legacy)
  };
  const int block_line_h = run_line_h(block);

  const auto toks = tokenize_inline(segments);

  LineBox cur;
  int cur_x = 0;
  int pending_space = 0;  // width of a space passed but not yet committed
  int cur_line_h = block_line_h;
  int cur_ascent = 0;
  int cur_descent = 0;
  int cur_y = 0;  // y position of current line being built (content-box relative)

  // Compute available horizontal space for a line at vertical position `y`,
  // accounting for left/right floats that overlap the line's vertical range.
  // Floats are stored in absolute coordinates; convert to content-box relative.
  const int box_x = block.content_box.x;
  const int box_y = block.content_box.y;
  auto avail_width_at = [&](int y) -> std::pair<int, int> {
    // Returns {left_margin, right_margin} in content-box coordinates.
    int left_margin = 0;
    int right_margin = 0;
    const int line_bottom = y + block_line_h;
    for (const auto& f : left_floats) {
      const int fy = f.y - box_y;
      if (fy < line_bottom && fy + f.h > y) {
        const int fx = f.x - box_x;
        left_margin = std::max(left_margin, static_cast<int>(fx + f.w));
      }
    }
    for (const auto& f : right_floats) {
      const int fy = f.y - box_y;
      if (fy < line_bottom && fy + f.h > y) {
        const int fx = f.x - box_x;
        right_margin = std::max(right_margin,
                                static_cast<int>(content_w - fx));
      }
    }
    return {left_margin, right_margin};
  };

  auto flush_line = [&]() {
    if (!cur.runs.empty()) {
      // Baseline alignment: compute line height from max ascent+descent, then
      // shift runs so their baselines share a common line.
      const int baseline = cur_ascent;
      const int line_h = std::max(cur_line_h, baseline + cur_descent);
      for (auto& r : cur.runs) {
        if (!r.box) continue;
        const int ra = run_ascent(*r.box);
        const int rh = run_line_h(*r.box);
        (void)rh;
        r.y = baseline - ra;
      }
      cur.height = line_h;
      lines.push_back(cur);
      cur_y += line_h;  // advance vertical cursor
    }
    cur = LineBox{};
    cur_x = 0;
    pending_space = 0;
    cur_line_h = block_line_h;
    cur_ascent = 0;
    cur_descent = 0;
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
    const int rh = run_line_h(*t.box);
    const int ra = run_ascent(*t.box);
    const int rd = std::max(0, rh - ra);

    // Compute available width for this line based on float overlap.
    const auto [lm, rm] = avail_width_at(cur_y);
    const int start_x = lm;
    const int max_x = content_w - rm;

    // If starting a fresh line, position after left floats.
    if (cur.runs.empty()) {
      pending_space = 0;  // hang leading space on a fresh line
      cur_x = start_x;
    }
    // Wrap if the word doesn't fit in the available width.
    else if (cur_x + pending_space + w > max_x) {
      flush_line();
      // flush_line advanced cur_y; recompute margins for the new line.
      auto [lm2, rm2] = avail_width_at(cur_y);
      int max_x2 = content_w - rm2;
      cur_x = lm2;
      pending_space = 0;
      // If floats leave too little horizontal room, drop below them.
      while (cur_x + w > max_x2 && (lm2 > 0 || rm2 > 0)) {
        int next_y = cur_y + block_line_h;
        for (const auto& f : left_floats) {
          const int fy = f.y - box_y;
          if (fy < cur_y + block_line_h && fy + f.h > cur_y)
            next_y = std::max(next_y, fy + f.h);
        }
        for (const auto& f : right_floats) {
          const int fy = f.y - box_y;
          if (fy < cur_y + block_line_h && fy + f.h > cur_y)
            next_y = std::max(next_y, fy + f.h);
        }
        if (next_y <= cur_y) break;
        cur_y = next_y;
        std::tie(lm2, rm2) = avail_width_at(cur_y);
        max_x2 = content_w - rm2;
        cur_x = lm2;
      }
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
    if (rh > cur_line_h) cur_line_h = rh;
    if (ra > cur_ascent) cur_ascent = ra;
    if (rd > cur_descent) cur_descent = rd;
  }
  flush_line();

  // Horizontal alignment within each line (respects float margins).
  for (auto& lb : lines) {
    int right_edge = 0;
    for (const auto& r : lb.runs) right_edge = std::max(right_edge, r.x + r.width);
    int offset = 0;
    if (block.style.text_align == css::TextAlign::Center) {
      // Center within the *available* width (excluding floats at this line's y).
      const auto [lm, rm] = avail_width_at(lb.y);
      const int avail_w = content_w - lm - rm;
      offset = lm + std::max(0, avail_w - right_edge) / 2;
    } else if (block.style.text_align == css::TextAlign::Right) {
      const auto [lm, rm] = avail_width_at(lb.y);
      offset = content_w - rm - right_edge;
    }
    if (offset < 0) offset = 0;
    for (auto& r : lb.runs) r.x += offset;
  }

  // Vertical stacking (y values are relative to content box).
  // cur_y already tracks this during the loop, but lines were flushed with
  // y positions relative to their own cur_y. Reset them here for clarity.
  int y = 0;
  for (auto& lb : lines) {
    lb.y = y;
    y += lb.height;
  }
  return lines;
}

void layout_boxes(Box& root, int containing_width, const InlineMetrics& metrics,
                  int viewport_width, int viewport_height) {
  prepare_flex(root);
  compute_widths(root, containing_width);
  layout_box(root, containing_width, 0, 0, metrics, -1, viewport_width, viewport_height,
             {}, {});
}

} // namespace hound::layout