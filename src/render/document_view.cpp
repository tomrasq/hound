#include "render/document_view.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

#include "text/bitmap_font.h"

namespace hound::render {
namespace {

struct Style {
  int scale = 2;
  gfx::Color color{0, 0, 0, 255};
  int line_gap = 6;
  bool heading = false;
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

void draw_text_any(platform::SdlPlatform& platform,
                   const FontContext& fonts,
                   std::string_view text,
                   int x,
                   int y,
                   const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family, style.font_weight,
                                            style.font_size_px.value_or(16));
  if (font) {
    auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { platform.fill_rect(rect, c); };
    font->draw(draw_rect, text, x, y, style.color);
    return;
  }
  draw_bitmap_text(platform, text, x, y, style.scale, style.color,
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

void draw_line_background(platform::SdlPlatform& platform, int x, int y, int w, int h,
                          const Style& style) {
  if (!style.background) return;
  platform.fill_rect(gfx::Rect{x, y, w, h}, *style.background);
}

void draw_line_underline(platform::SdlPlatform& platform, int x, int y, int h, int w,
                         const Style& style) {
  if (!style.underline || w <= 0) return;
  platform.fill_rect(gfx::Rect{x, y + h - 3, w, 1}, style.color);
}

// Draw one box's background/border decorations (no recursion).
void paint_box_decorations(platform::SdlPlatform& platform,
                           const layout::Box& box,
                           const gfx::Rect& area,
                           int scroll_y) {
  if (box.display == layout::BoxDisplay::None) return;

  const int ox = area.x + kContentPadding;
  const int oy = area.y + kContentPadding - scroll_y;
  auto screen = [&](const gfx::Rect& r) {
    return gfx::Rect{ox + r.x, oy + r.y, r.w, r.h};
  };

  if (box.style.background_color) {
    platform.fill_rect(screen(box.padding_box), *box.style.background_color);
  }

  int bw = 0;
  if (box.style.border_width) {
    const auto& len = *box.style.border_width;
    if (!len.is_auto && !len.percent) bw = static_cast<int>(len.value);
  }
  if (box.style.border_color && bw > 0) {
    const gfx::Rect pb = screen(box.padding_box);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y - bw, pb.w + 2 * bw, bw}, *box.style.border_color);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y + pb.h, pb.w + 2 * bw, bw}, *box.style.border_color);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y, bw, pb.h}, *box.style.border_color);
    platform.fill_rect(gfx::Rect{pb.x + pb.w, pb.y, bw, pb.h}, *box.style.border_color);
  }
}

// Recursively paint a block box: decorations, its flowed line boxes (text
// runs), <hr> rules, then block children. Inline children are rendered through
// their parent's line boxes, so they are not recursed into here.
void paint_tree(platform::SdlPlatform& platform,
                const layout::Box& box,
                const gfx::Rect& area,
                int scroll_y,
                const FontContext& fonts,
                int clip_top,
                int clip_bottom) {
  if (box.display == layout::BoxDisplay::None) return;
  paint_box_decorations(platform, box, area, scroll_y);
  // Inline boxes are rendered through their parent block's line-box runs.
  if (box.display == layout::BoxDisplay::Inline) return;

  const int ox = area.x + kContentPadding + box.content_box.x;
  const int oy = area.y + kContentPadding - scroll_y + box.content_box.y;

  if (box.tag == "hr") {
    const int ry = oy;
    if (ry + 4 >= clip_top && ry <= clip_bottom) {
      platform.fill_rect(gfx::Rect{ox, ry, box.content_box.w, 1}, gfx::rgb(205, 210, 218));
    }
    return;
  }

  for (const auto& lb : box.line_boxes) {
    const int line_top = oy + lb.y;
    if (line_top + lb.height < clip_top || line_top > clip_bottom) continue;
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
        draw_line_background(platform, gx, line_top, gw, lb.height, s);
        draw_line_underline(platform, gx, line_top, lb.height, gw, s);
      }
      for (std::size_t k = i; k <= j; ++k) {
        const auto& run = lb.runs[k];
        if (!run.box) continue;
        draw_text_any(platform, fonts, run.text, ox + run.x, line_top, style_for_box(*run.box));
      }
      i = j + 1;
    }
  }

  for (const auto& child : box.children) {
    if (child->display == layout::BoxDisplay::Block ||
        child->display == layout::BoxDisplay::Flex) {
      paint_tree(platform, *child, area, scroll_y, fonts, clip_top, clip_bottom);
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
  platform.fill_rect(area, gfx::rgb(250, 250, 248));

  const int clip_top = area.y;
  const int clip_bottom = area.y + area.h;
  paint_tree(platform, doc.root, area, scroll_y, fonts, clip_top, clip_bottom);

  if (doc.root.children.empty() && doc.root.line_boxes.empty()) {
    draw_bitmap_text(platform, "(empty document)", area.x + kContentPadding,
                     area.y + kContentPadding - scroll_y, 2, gfx::rgb(110, 115, 125));
  }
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