#include "render/document_view.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "css/simple_css.h"
#include "gfx/image.h"
#include "text/bitmap_font.h"

namespace hound::render {
namespace {

struct Style {
  int scale = 2;
  gfx::Color color{0, 0, 0, 255};
  int line_gap = 0;  // extra leading; 0 = use font metrics / normal rhythm
  bool underline = false;
  bool line_through = false;
  std::optional<gfx::Color> background;
  css::TextAlign text_align = css::TextAlign::Left;
  std::optional<gfx::Length> line_height;
  std::string font_family;
  std::optional<int> font_size_px;  // CSS font-size in pixels, for FreeType sizing
  int font_weight = 400;            // CSS font-weight, for FreeType face selection
};

// Build a paint Style from an inline box's resolved style. Links get the
// default link blue + underline unless the author explicitly styled a
// decoration (including `text-decoration: none`).
Style style_for_box(const layout::Box& b) {
  Style s;
  if (!b.href.empty() && !b.style.color) {
    s.color = gfx::rgb(0, 102, 204);
  }
  if (b.style.color) s.color = *b.style.color;
  if (!b.href.empty() && !b.style.text_decoration_explicit) {
    s.underline = true;
  } else {
    s.underline = b.style.text_decoration_underline;
  }
  s.line_through = b.style.text_decoration_line_through;
  s.font_weight = b.style.font_weight.value_or(400);
  s.background = b.style.background_color;
  s.text_align = b.style.text_align;
  s.line_height = b.style.line_height;
  s.font_family = b.style.font_family;
  s.font_size_px = b.style.font_size_px;
  if (b.style.font_size_px) {
    s.scale = std::max(1, *b.style.font_size_px / 8);  // bitmap fallback scale
  }
  return s;
}

int char_advance(int scale) { return (text::glyph_width + 1) * scale; }

bool env_flag(const char* name) {
  const char* value = std::getenv(name);
  return value && value[0] != '\0' && std::string_view(value) != "0";
}

PaintOptions paint_options_from_env() {
  PaintOptions options;
  options.debug_boxes = env_flag("HOUND_DEBUG_BOXES");
  options.debug_lines = env_flag("HOUND_DEBUG_LINES");
  return options;
}

gfx::Rect intersect(const gfx::Rect& a, const gfx::Rect& b) {
  const int x1 = std::max(a.x, b.x);
  const int y1 = std::max(a.y, b.y);
  const int x2 = std::min(a.x + a.w, b.x + b.w);
  const int y2 = std::min(a.y + a.h, b.y + b.h);
  if (x2 <= x1 || y2 <= y1) return gfx::Rect{};
  return gfx::Rect{x1, y1, x2 - x1, y2 - y1};
}

void draw_bitmap_text(platform::SdlPlatform& platform,
                      std::string_view text,
                      int x,
                      int y,
                      int scale,
                      gfx::Color color,
                      bool bold = false) {
  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { platform.fill_rect(rect, c); };
  hound::text::draw_text(draw_rect, text, x, y, scale, color);
  if (bold) {
    hound::text::draw_text(draw_rect, text, x + 1, y, scale, color);
  }
}

const text::Font* font_for(const FontContext& fonts, const Style& style) {
  return fonts.for_family(style.font_family, style.font_weight,
                          style.font_size_px.value_or(16));
}

void draw_text_any(PaintContext& ctx,
                   std::string_view text,
                   int x,
                   int y,
                   const Style& style) {
  const text::Font* font = font_for(ctx.fonts(), style);
  if (font) {
    auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { ctx.platform().fill_rect(rect, c); };
    font->draw(draw_rect, text, x, y, style.color);
    return;
  }
  draw_bitmap_text(ctx.platform(), text, x, y, style.scale, style.color,
                   style.font_weight >= 700);
}

int text_width_any(const FontContext& fonts, std::string_view text, const Style& style) {
  const text::Font* font = font_for(fonts, style);
  if (font) {
    return font->measure(text);
  }
  return static_cast<int>(text.size()) * char_advance(style.scale);
}

int line_height_any(const FontContext& fonts, const Style& style) {
  const text::Font* font = font_for(fonts, style);
  // Custom line-height overrides font metrics.
  if (style.line_height) {
    const auto& len = *style.line_height;
    const int font_px = font ? font->pixel_size() : style.font_size_px.value_or(16);
    if (len.unitless) {
      return static_cast<int>(font_px * len.value) + style.line_gap;
    }
    if (len.percent) {
      return static_cast<int>(font_px * len.value / 100.0) + style.line_gap;
    }
    if (!len.is_auto) {
      return static_cast<int>(len.value) + style.line_gap;
    }
  }
  if (font) {
    return font->line_height() + style.line_gap;
  }
  return text::glyph_height * style.scale + style.line_gap;
}

struct TextMetrics {
  int baseline = 0;
  int ascent = 0;
  int thickness = 1;
};

TextMetrics text_metrics(const FontContext& fonts, const Style& style, int line_top) {
  const text::Font* font = font_for(fonts, style);
  const int font_px = font ? font->pixel_size() : style.font_size_px.value_or(16);
  const int ascent = font ? font->baseline_offset()
                          : text::glyph_height * std::max(1, font_px / 8);
  // Text decorations scale with font size: 1px at 16px, 2px at 32px, etc.
  const int thickness = std::max(1, font_px / 16);
  return TextMetrics{line_top + ascent, ascent, thickness};
}

void draw_text_decorations(PaintContext& ctx, const gfx::Rect& rect,
                           const Style& style, const TextMetrics& metrics) {
  if (rect.w <= 0) return;
  if (style.underline) {
    const int y = metrics.baseline + std::max(1, metrics.thickness / 2);
    ctx.fill(gfx::Rect{rect.x, y, rect.w, metrics.thickness}, style.color);
  }
  if (style.line_through) {
    const int y = metrics.baseline - metrics.ascent / 2 - metrics.thickness / 2;
    ctx.fill(gfx::Rect{rect.x, y, rect.w, metrics.thickness}, style.color);
  }
}

gfx::Color border_color_for(const css::ComputedStyle& style, css::Side side) {
  if (auto color = css::border_color(style, side)) return *color;
  if (style.color) return *style.color;
  return gfx::rgb(0, 0, 0);
}

void paint_border_dashes(PaintContext& ctx, const gfx::Rect& rect,
                         bool horizontal, bool dotted, gfx::Color color) {
  const int thickness = horizontal ? rect.h : rect.w;
  const int length = horizontal ? rect.w : rect.h;
  const int dash = std::max(1, dotted ? thickness : thickness * 2);
  const int gap = dotted ? dash : std::max(1, thickness);
  for (int pos = 0; pos < length;) {
    const int seg = std::min(dash, length - pos);
    if (horizontal) {
      ctx.fill(gfx::Rect{rect.x + pos, rect.y, seg, rect.h}, color);
    } else {
      ctx.fill(gfx::Rect{rect.x, rect.y + pos, rect.w, seg}, color);
    }
    pos += dash + gap;
  }
}

void paint_border_double(PaintContext& ctx, const gfx::Rect& rect,
                         bool horizontal, gfx::Color color) {
  const int thickness = horizontal ? rect.h : rect.w;
  if (thickness < 3) {
    ctx.fill(rect, color);
    return;
  }
  const int gap = std::max(1, thickness / 3);
  const int lane = (thickness - gap) / 2;
  if (horizontal) {
    ctx.fill(gfx::Rect{rect.x, rect.y, rect.w, lane}, color);
    ctx.fill(gfx::Rect{rect.x, rect.y + rect.h - lane, rect.w, lane}, color);
  } else {
    ctx.fill(gfx::Rect{rect.x, rect.y, lane, rect.h}, color);
    ctx.fill(gfx::Rect{rect.x + rect.w - lane, rect.y, lane, rect.h}, color);
  }
}

void paint_border_side(PaintContext& ctx, const css::ComputedStyle& style,
                       css::Side side, const gfx::Rect& rect, bool horizontal) {
  const int thickness = horizontal ? rect.h : rect.w;
  if (thickness <= 0) return;

  const auto border_style = css::border_style(style, side);
  if (border_style == css::BorderStyle::None) return;
  const gfx::Color color = border_color_for(style, side);

  switch (border_style) {
    case css::BorderStyle::Dashed:
      paint_border_dashes(ctx, rect, horizontal, false, color);
      break;
    case css::BorderStyle::Dotted:
      paint_border_dashes(ctx, rect, horizontal, true, color);
      break;
    case css::BorderStyle::Double:
      paint_border_double(ctx, rect, horizontal, color);
      break;
    case css::BorderStyle::Solid:
    case css::BorderStyle::None:
    default:
      ctx.fill(rect, color);
      break;
  }
}

// Draw one box's background/border decorations (no recursion).
void paint_box_decorations(PaintContext& ctx, const layout::Box& box,
                           const layout::Box* propagated_background) {
  if (box.display == layout::BoxDisplay::None) return;

  if (box.style.background_color && &box != propagated_background) {
    ctx.fill(box.border_box, *box.style.background_color);
  }

  const auto& bb = box.border_box;
  const int bt = css::border_width(box.style, css::Side::Top, bb.w);
  const int br = css::border_width(box.style, css::Side::Right, bb.w);
  const int bottom_width = css::border_width(box.style, css::Side::Bottom, bb.w);
  const int bl = css::border_width(box.style, css::Side::Left, bb.w);
  if (bt + br + bottom_width + bl <= 0) return;

  paint_border_side(ctx, box.style, css::Side::Top,
                    gfx::Rect{bb.x, bb.y, bb.w, bt}, true);
  paint_border_side(ctx, box.style, css::Side::Bottom,
                    gfx::Rect{bb.x, bb.y + bb.h - bottom_width, bb.w, bottom_width}, true);
  paint_border_side(ctx, box.style, css::Side::Left,
                    gfx::Rect{bb.x, bb.y + bt, bl, bb.h - bt - bottom_width}, false);
  paint_border_side(ctx, box.style, css::Side::Right,
                    gfx::Rect{bb.x + bb.w - br, bb.y + bt, br, bb.h - bt - bottom_width},
                    false);
}

// Consecutive runs from different text boxes still belong to the same inline
// decoration when their paint-relevant style matches. Grouping by this key
// keeps multi-word links/spans continuous across inter-word spaces.
struct InlineDecorationKey {
  gfx::Color color{};
  bool underline = false;
  bool line_through = false;
  std::optional<gfx::Color> background;
  std::string font_family;
  std::optional<int> font_size_px;
  int font_weight = 400;
  std::optional<gfx::Length> line_height;
  std::string href;
  css::Edges border_widths;
  css::EdgeValues<gfx::Color> border_colors;
  css::EdgeValues<css::BorderStyle> border_styles;
  std::optional<gfx::Length> border_width;
  std::optional<gfx::Color> border_color;

  bool operator==(const InlineDecorationKey&) const = default;
};

InlineDecorationKey decoration_key(const layout::Box& box) {
  const Style style = style_for_box(box);
  return InlineDecorationKey{
      style.color,      style.underline,       style.line_through,
      style.background, style.font_family,     style.font_size_px,
      style.font_weight, style.line_height,    box.href,
      box.style.border_widths, box.style.border_colors, box.style.border_styles,
      box.style.border_width, box.style.border_color};
}

void paint_inline_decorations(PaintContext& ctx, const layout::Box& box,
                              const Style& style, const gfx::Rect& rect,
                              const TextMetrics& metrics) {
  if (rect.w <= 0 || rect.h <= 0) return;

  const int bt = std::min(css::border_width(box.style, css::Side::Top, rect.w), rect.h);
  const int br = std::min(css::border_width(box.style, css::Side::Right, rect.w), rect.w);
  const int bottom_width =
      std::min(css::border_width(box.style, css::Side::Bottom, rect.w), rect.h);
  const int bl = std::min(css::border_width(box.style, css::Side::Left, rect.w), rect.w);

  if (style.background) {
    const gfx::Rect inner{rect.x + bl, rect.y + bt,
                          std::max(0, rect.w - bl - br),
                          std::max(0, rect.h - bt - bottom_width)};
    ctx.fill(inner, *style.background);
  }

  paint_border_side(ctx, box.style, css::Side::Top,
                    gfx::Rect{rect.x, rect.y, rect.w, bt}, true);
  paint_border_side(ctx, box.style, css::Side::Bottom,
                    gfx::Rect{rect.x, rect.y + rect.h - bottom_width, rect.w, bottom_width},
                    true);
  paint_border_side(ctx, box.style, css::Side::Left,
                    gfx::Rect{rect.x, rect.y + bt, bl,
                              std::max(0, rect.h - bt - bottom_width)}, false);
  paint_border_side(ctx, box.style, css::Side::Right,
                    gfx::Rect{rect.x + rect.w - br, rect.y + bt, br,
                              std::max(0, rect.h - bt - bottom_width)}, false);

  draw_text_decorations(ctx, rect, style, metrics);
}

void outline(PaintContext& ctx, const gfx::Rect& r, gfx::Color color) {
  if (r.w <= 0 || r.h <= 0) return;
  ctx.fill(gfx::Rect{r.x, r.y, r.w, 1}, color);
  ctx.fill(gfx::Rect{r.x, r.y + r.h - 1, r.w, 1}, color);
  ctx.fill(gfx::Rect{r.x, r.y, 1, r.h}, color);
  ctx.fill(gfx::Rect{r.x + r.w - 1, r.y, 1, r.h}, color);
}

void paint_debug_boxes(PaintContext& ctx, const layout::Box& box) {
  if (box.display == layout::BoxDisplay::None ||
      box.display == layout::BoxDisplay::Inline) return;
  outline(ctx, box.margin_box, gfx::rgb(190, 190, 190));
  outline(ctx, box.border_box, gfx::rgb(220, 80, 80));
  outline(ctx, box.padding_box, gfx::rgb(80, 180, 90));
  outline(ctx, box.content_box, gfx::rgb(80, 110, 220));
  for (const auto& child : box.children) paint_debug_boxes(ctx, *child);
}

void paint_debug_lines(PaintContext& ctx, const layout::Box& box) {
  if (box.display == layout::BoxDisplay::None ||
      box.display == layout::BoxDisplay::Inline) return;
  for (const auto& lb : box.line_boxes) {
    const int y = box.content_box.y + lb.y;
    outline(ctx, gfx::Rect{box.content_box.x, y, box.content_box.w, lb.height},
            gfx::rgb(210, 120, 30));
  }
  for (const auto& child : box.children) paint_debug_lines(ctx, *child);
}

const layout::Box* find_box(const layout::Box& box, std::string_view tag) {
  if (box.tag == tag) return &box;
  for (const auto& child : box.children) {
    if (auto* found = find_box(*child, tag)) return found;
  }
  return nullptr;
}

// Recursively paint a block box: decorations, its flowed line boxes (text
// runs), then block children. Inline children are rendered through their
// parent's line boxes, so they are not recursed into here.
void paint_tree(PaintContext& ctx, const layout::Box& box,
                const layout::Box* propagated_background) {
  if (box.display == layout::BoxDisplay::None) return;
  paint_box_decorations(ctx, box, propagated_background);
  // Replaced element image (e.g. ): draw it stretching to fill the content box.
  if (box.image && box.image->loaded) {
    ctx.platform().draw_image(*box.image, ctx.screen(box.content_box));
  } else if (box.tag == "img") {
    // Broken image placeholder: grey square with alt text.
    const auto area = ctx.screen(box.content_box);
    ctx.platform().fill_rect(area, gfx::rgb(220, 220, 220));
    ctx.platform().fill_rect(
        gfx::Rect{area.x + 1, area.y + 1, area.w - 2, area.h - 2}, gfx::rgb(240, 240, 240));
    auto draw_rect = [&](const gfx::Rect& r, gfx::Color c) {
      ctx.platform().fill_rect(r, c);
    };
    hound::text::draw_text(draw_rect, "missing image", area.x + 4, area.y + area.h / 2, 1,
                           gfx::rgb(100, 100, 100));
  }
  // Inline boxes are rendered through their parent block's line-box runs.
  if (box.display == layout::BoxDisplay::Inline) return;

  const int ox = box.content_box.x;
  const int oy = box.content_box.y;

  // Overflow clipping: clip content (text runs + children) to the padding box
  // when overflow is not visible. Background/border paint above is NOT clipped,
  // matching CSS where overflow establishes a clip on the padding edge.
  const bool needs_clip =
      box.style.overflow_x != css::Overflow::Visible ||
      box.style.overflow_y != css::Overflow::Visible;
  if (needs_clip) {
    ctx.push_clip(box.padding_box);
  }

  for (const auto& lb : box.line_boxes) {
    const int line_top = oy + lb.y;
    // Group consecutive runs with matching inline decorations so backgrounds,
    // borders, and text decorations stay continuous across inter-word spaces.
    std::size_t i = 0;
    while (i < lb.runs.size()) {
      std::size_t j = i;
      const layout::Box* run_box = lb.runs[i].box;
      if (run_box) {
        const InlineDecorationKey key = decoration_key(*run_box);
        while (j + 1 < lb.runs.size() && lb.runs[j + 1].box &&
               decoration_key(*lb.runs[j + 1].box) == key) {
          ++j;
        }
        int gx = ox + lb.runs[i].x;
        int right = gx;
        for (std::size_t k = i; k <= j; ++k) {
          gx = std::min(gx, ox + lb.runs[k].x);
          right = std::max(right, ox + lb.runs[k].x + lb.runs[k].width);
        }
        const Style s = style_for_box(*run_box);
        const TextMetrics metrics = text_metrics(ctx.fonts(), s, line_top);
        paint_inline_decorations(ctx, *run_box, s,
                                 gfx::Rect{gx, line_top, right - gx, lb.height}, metrics);
      }
      for (std::size_t k = i; k <= j; ++k) {
        const auto& run = lb.runs[k];
        if (!run.box) continue;
        const Style s = style_for_box(*run.box);
        draw_text_any(ctx, run.text, ctx.sx(ox + run.x), ctx.sy(line_top + run.y), s);
      }
      i = j + 1;
    }
  }

  // D.2b: z-index / stacking paint order.
  // Collect paintable children, then paint in stacking order:
  //   1. Positioned children with z-index < 0   (ascending z-index)
  //   2. Everything else in tree order          (non-positioned, or positioned z-index: auto/0)
  //   3. Positioned children with z-index > 0   (ascending z-index)
  // Within equal z-index values, stable sort preserves DOM tree order.
  {
    std::vector<const layout::Box*> negative, normal, positive;
    for (const auto& child : box.children) {
      if (child->display != layout::BoxDisplay::Block &&
          child->display != layout::BoxDisplay::Flex)
        continue;
      if (child->style.position == css::Position::Static) {
        normal.push_back(child.get());
      } else if (child->style.z_index < 0) {
        negative.push_back(child.get());
      } else if (child->style.z_index > 0) {
        positive.push_back(child.get());
      } else {
        normal.push_back(child.get()); // z-index: auto (0) -> tree order
      }
    }
    auto cmp_z = [](const layout::Box* a, const layout::Box* b) {
      return a->style.z_index < b->style.z_index;
    };
    std::stable_sort(negative.begin(), negative.end(), cmp_z);
    std::stable_sort(positive.begin(), positive.end(), cmp_z);

    auto paint_one = [&](const layout::Box* c) {
      const bool was_viewport_relative = ctx.viewport_relative;
      ctx.viewport_relative = (c->style.position == css::Position::Fixed);
      paint_tree(ctx, *c, propagated_background);
      ctx.viewport_relative = was_viewport_relative;
    };
    for (const auto* c : negative) paint_one(c);
    for (const auto* c : normal) paint_one(c);
    for (const auto* c : positive) paint_one(c);
  }
  if (needs_clip) {
    ctx.pop_clip();
  }
}

std::string hit_test_box(const layout::Box& box,
                         const gfx::Rect& area,
                         int scroll_y,
                         int scroll_x,
                         int x,
                         int y,
                         bool in_fixed_subtree) {
  if (box.display == layout::BoxDisplay::None ||
      box.display == layout::BoxDisplay::Inline) return {};
  const bool fixed = (box.style.position == css::Position::Fixed);
  const bool skip_scroll = fixed || in_fixed_subtree;
  // `position: fixed` boxes are laid out viewport-relative, so they skip the
  // content-padding-relative scroll offset applied to normal-flow boxes.
  const int ox = skip_scroll ? (area.x + box.content_box.x)
                             : (area.x + kContentPadding - scroll_x + box.content_box.x);
  const int oy = skip_scroll ? (area.y + box.content_box.y)
                             : (area.y + kContentPadding - scroll_y + box.content_box.y);

  for (const auto& lb : box.line_boxes) {
    for (const auto& run : lb.runs) {
      if (!run.box || run.box->href.empty()) continue;
      const int rx = ox + run.x;
      const int ry = oy + lb.y;
      if (x >= rx && x < rx + run.width && y >= ry && y < ry + lb.height) {
        return run.box->href;
      }
    }
  }
  for (const auto& child : box.children) {
    if (child->display == layout::BoxDisplay::Block ||
        child->display == layout::BoxDisplay::Flex) {
      if (auto href = hit_test_box(*child, area, scroll_y, scroll_x, x, y, skip_scroll); !href.empty()) return href;
    }
  }
  return {};
}

} // namespace

PaintContext::PaintContext(platform::SdlPlatform& platform,
                           const FontContext& fonts,
                           const gfx::Rect& area,
                           int scroll_y,
                           int scroll_x,
                           PaintOptions options)
    : platform_(platform),
      fonts_(fonts),
      area_(area),
      scroll_y_(scroll_y),
      scroll_x_(scroll_x),
      options_(options),
      clips_{area} {
  platform_.set_clip(area_);
}

PaintContext::~PaintContext() { platform_.clear_clip(); }

void PaintContext::fill(const gfx::Rect& doc_rect, gfx::Color color) {
  if (doc_rect.w <= 0 || doc_rect.h <= 0) return;
  const gfx::Rect rect = intersect(viewport_relative ? gfx::Rect{area_.x + doc_rect.x, area_.y + doc_rect.y, doc_rect.w, doc_rect.h} : screen(doc_rect), clips_.back());
  if (rect.w <= 0 || rect.h <= 0) return;
  platform_.fill_rect(rect, color);
}

void PaintContext::push_clip(const gfx::Rect& doc_rect) {
  clips_.push_back(intersect(viewport_relative ? gfx::Rect{area_.x + doc_rect.x, area_.y + doc_rect.y, doc_rect.w, doc_rect.h} : screen(doc_rect), clips_.back()));
  platform_.set_clip(clips_.back());
}

void PaintContext::pop_clip() {
  if (clips_.size() <= 1) return;
  clips_.pop_back();
  platform_.set_clip(clips_.back());
}

int measure_inline_width(const FontContext& fonts, const layout::Box& box,
                         std::string_view text) {
  return text_width_any(fonts, text, style_for_box(box));
}

int measure_inline_line_height(const FontContext& fonts, const layout::Box& box) {
  return line_height_any(fonts, style_for_box(box));
}

int measure_inline_ascent(const FontContext& fonts, const layout::Box& box) {
  const Style style = style_for_box(box);
  const text::Font* font = font_for(fonts, style);
  if (font) return font->ascent();
  return static_cast<int>(text::glyph_height * style.scale * 0.8);
}

int document_height(const layout::DocumentLayout& doc, int /*content_width*/,
                    const FontContext& /*fonts*/) {
  return doc.root.margin_box.h;
}

// Document width: the rightmost edge of any box's margin box, so that
// horizontally overflowing content (e.g. a 2000px-wide div in an 800px
// viewport) is included in the scrollable area. root.margin_box.w alone only
// covers normal-flow width and misses overflowing descendants.
int document_width(const layout::DocumentLayout& doc) {
  int w = doc.root.margin_box.w;
  std::function<void(const layout::Box&)> scan = [&](const layout::Box& b) {
    w = std::max(w, b.margin_box.x + b.margin_box.w);
    for (const auto& c : b.children) scan(*c);
  };
  scan(doc.root);
  return w;
}

void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    int scroll_x,
                    const FontContext& fonts) {
  PaintContext ctx(platform, fonts, area, scroll_y, scroll_x, paint_options_from_env());

  // CSS background propagation: the root element's background paints the
  // canvas; if it is transparent, fall back to body. The source box's own
  // background is suppressed because the canvas fill already covers it.
  const layout::Box* propagated_background = nullptr;
  if (const auto* html = find_box(doc.root, "html")) {
    if (html->style.background_color) propagated_background = html;
  }
  if (!propagated_background) {
    if (const auto* body = find_box(doc.root, "body")) {
      if (body->style.background_color) propagated_background = body;
    }
  }
  const gfx::Color canvas_color =
      propagated_background && propagated_background->style.background_color
          ? *propagated_background->style.background_color
          : gfx::rgb(250, 250, 248);
  platform.fill_rect(area, canvas_color);

  paint_tree(ctx, doc.root, propagated_background);

  if (doc.root.children.empty() && doc.root.line_boxes.empty()) {
    draw_bitmap_text(platform, "(empty document)", area.x + kContentPadding,
                     area.y + kContentPadding - scroll_y, 2, gfx::rgb(110, 115, 125));
  }

  if (ctx.options().debug_boxes) paint_debug_boxes(ctx, doc.root);
  if (ctx.options().debug_lines) paint_debug_lines(ctx, doc.root);
}

std::string hit_test_link(const layout::DocumentLayout& doc,
                          const gfx::Rect& area,
                          int scroll_y,
                          int scroll_x,
                          int x,
                          int y,
                          const FontContext& /*fonts*/) {
  return hit_test_box(doc.root, area, scroll_y, scroll_x, x, y, false);
}

} // namespace hound::render
