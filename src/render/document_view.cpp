#include "render/document_view.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "text/bitmap_font.h"

namespace hound::render {
namespace {

struct Style {
  int scale = 2;
  gfx::Color color{0, 0, 0, 255};
  int line_gap = 6;
  bool underline = false;
  std::optional<gfx::Color> background;
  css::TextAlign text_align = css::TextAlign::Left;
  std::optional<gfx::Length> line_height;
  std::string font_family;
  std::optional<int> font_size_px;  // CSS font-size in pixels, for FreeType sizing
  int font_weight = 400;            // CSS font-weight, for FreeType face selection
};

// Build a paint Style from an inline box's resolved style. Links always render
// in the default link blue + underline so they stay recognizable regardless of
// author stylesheet colors.
Style style_for_box(const layout::Box& b) {
  Style s;
  if (!b.href.empty()) {
    s.color = gfx::rgb(0, 102, 204);
    s.underline = true;
  } else {
    if (b.style.color) s.color = *b.style.color;
    s.underline = b.style.text_decoration_underline;
  }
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

void draw_text_any(PaintContext& ctx,
                   std::string_view text,
                   int x,
                   int y,
                   const Style& style) {
  const text::Font* font = ctx.fonts().for_family(style.font_family, style.font_weight,
                                                  style.font_size_px.value_or(16));
  if (font) {
    auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { ctx.platform().fill_rect(rect, c); };
    font->draw(draw_rect, text, x, y, style.color);
    return;
  }
  draw_bitmap_text(ctx.platform(), text, x, y, style.scale, style.color,
                   style.font_weight >= 700);
}

int text_width_any(const FontContext& fonts, std::string_view text, const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family, style.font_weight,
                                            style.font_size_px.value_or(16));
  if (font) {
    return font->measure(text);
  }
  return static_cast<int>(text.size()) * char_advance(style.scale);
}

int line_height_any(const FontContext& fonts, const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family, style.font_weight,
                                            style.font_size_px.value_or(16));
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

void draw_line_background(PaintContext& ctx, int x, int y, int w, int h,
                          const Style& style) {
  if (!style.background) return;
  ctx.fill(gfx::Rect{x, y, w, h}, *style.background);
}

void draw_line_underline(PaintContext& ctx, int x, int y, int h, int w,
                         const Style& style) {
  if (!style.underline || w <= 0) return;
  ctx.fill(gfx::Rect{x, y + h - 3, w, 1}, style.color);
}

// Draw one box's background/border decorations (no recursion).
void paint_box_decorations(PaintContext& ctx, const layout::Box& box) {
  if (box.display == layout::BoxDisplay::None) return;

  if (box.style.background_color) {
    ctx.fill(box.padding_box, *box.style.background_color);
  }

  int bw = 0;
  if (box.style.border_width) {
    const auto& len = *box.style.border_width;
    if (!len.is_auto && !len.percent) bw = static_cast<int>(len.value);
  }
  if (box.style.border_color && bw > 0) {
    const gfx::Rect pb = box.padding_box;
    ctx.fill(gfx::Rect{pb.x - bw, pb.y - bw, pb.w + 2 * bw, bw}, *box.style.border_color);
    ctx.fill(gfx::Rect{pb.x - bw, pb.y + pb.h, pb.w + 2 * bw, bw}, *box.style.border_color);
    ctx.fill(gfx::Rect{pb.x - bw, pb.y, bw, pb.h}, *box.style.border_color);
    ctx.fill(gfx::Rect{pb.x + pb.w, pb.y, bw, pb.h}, *box.style.border_color);
  }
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

// Recursively paint a block box: decorations, its flowed line boxes (text
// runs), <hr> rules, then block children. Inline children are rendered through
// their parent's line boxes, so they are not recursed into here.
void paint_tree(PaintContext& ctx, const layout::Box& box) {
  if (box.display == layout::BoxDisplay::None) return;
  paint_box_decorations(ctx, box);
  // Inline boxes are rendered through their parent block's line-box runs.
  if (box.display == layout::BoxDisplay::Inline) return;

  const int ox = box.content_box.x;
  const int oy = box.content_box.y;

  if (box.tag == "hr") {
    const int ry = oy;
    ctx.fill(gfx::Rect{ox, ry, box.content_box.w, 1}, gfx::rgb(205, 210, 218));
    return;
  }

  for (const auto& lb : box.line_boxes) {
    const int line_top = oy + lb.y;
    // Group consecutive runs that share a box so backgrounds and underlines
    // stay continuous across inter-word spaces (e.g. a multi-word link).
    std::size_t i = 0;
    while (i < lb.runs.size()) {
      std::size_t j = i;
      const layout::Box* run_box = lb.runs[i].box;
      while (j + 1 < lb.runs.size() && lb.runs[j + 1].box == run_box) ++j;
      if (run_box) {
        const Style s = style_for_box(*run_box);
        const int gx = ox + lb.runs[i].x;
        const int gw = (ox + lb.runs[j].x + lb.runs[j].width) - gx;
        draw_line_background(ctx, gx, line_top, gw, lb.height, s);
        draw_line_underline(ctx, gx, line_top, lb.height, gw, s);
      }
      for (std::size_t k = i; k <= j; ++k) {
        const auto& run = lb.runs[k];
        if (!run.box) continue;
        draw_text_any(ctx, run.text, ctx.sx(ox + run.x), ctx.sy(line_top),
                      style_for_box(*run.box));
      }
      i = j + 1;
    }
  }

  for (const auto& child : box.children) {
    if (child->display == layout::BoxDisplay::Block ||
        child->display == layout::BoxDisplay::Flex) {
      paint_tree(ctx, *child);
    }
  }
}

std::string hit_test_box(const layout::Box& box,
                         const gfx::Rect& area,
                         int scroll_y,
                         int x,
                         int y) {
  if (box.display == layout::BoxDisplay::None ||
      box.display == layout::BoxDisplay::Inline) return {};
  const int ox = area.x + kContentPadding + box.content_box.x;
  const int oy = area.y + kContentPadding - scroll_y + box.content_box.y;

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
      if (auto href = hit_test_box(*child, area, scroll_y, x, y); !href.empty()) return href;
    }
  }
  return {};
}

} // namespace

PaintContext::PaintContext(platform::SdlPlatform& platform,
                           const FontContext& fonts,
                           const gfx::Rect& area,
                           int scroll_y,
                           PaintOptions options)
    : platform_(platform),
      fonts_(fonts),
      area_(area),
      scroll_y_(scroll_y),
      options_(options),
      clips_{area} {
  platform_.set_clip(area_);
}

PaintContext::~PaintContext() { platform_.clear_clip(); }

void PaintContext::fill(const gfx::Rect& doc_rect, gfx::Color color) {
  if (doc_rect.w <= 0 || doc_rect.h <= 0) return;
  const gfx::Rect rect = intersect(screen(doc_rect), clips_.back());
  if (rect.w <= 0 || rect.h <= 0) return;
  platform_.fill_rect(rect, color);
}

void PaintContext::push_clip(const gfx::Rect& doc_rect) {
  clips_.push_back(intersect(screen(doc_rect), clips_.back()));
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

int document_height(const layout::DocumentLayout& doc, int /*content_width*/,
                    const FontContext& /*fonts*/) {
  return doc.root.margin_box.h;
}

void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    const FontContext& fonts) {
  PaintContext ctx(platform, fonts, area, scroll_y, paint_options_from_env());
  platform.fill_rect(area, gfx::rgb(250, 250, 248));

  paint_tree(ctx, doc.root);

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
                          int x,
                          int y,
                          const FontContext& /*fonts*/) {
  return hit_test_box(doc.root, area, scroll_y, x, y);
}

} // namespace hound::render
