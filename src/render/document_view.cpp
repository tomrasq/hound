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
  std::optional<int> font_weight;
  bool underline = false;
  std::optional<gfx::Color> background;
  css::TextAlign text_align = css::TextAlign::Left;
  std::optional<gfx::Length> line_height;
  std::string font_family;
};

Style style_for(layout::LineKind kind) {
  switch (kind) {
  case layout::LineKind::Heading:
    return Style{3, gfx::rgb(20, 22, 28), 10, true};
  case layout::LineKind::Link:
    return Style{2, gfx::rgb(0, 102, 204), 6, false};
  case layout::LineKind::Rule:
    return Style{2, gfx::rgb(170, 175, 185), 8, false};
  case layout::LineKind::Spacer:
    return Style{2, gfx::rgb(0, 0, 0), 6, false};
  case layout::LineKind::Text:
  default:
    return Style{2, gfx::rgb(0, 0, 0), 6, false};
  }
}

void apply_line_style(Style& style, const layout::Line& line) {
  // Links always render in the default link blue so they stay recognizable
  // regardless of author stylesheet colors.
  if (line.color && line.kind != layout::LineKind::Link) {
    style.color = *line.color;
  }
  style.font_weight = line.font_weight;
  style.underline = line.text_decoration_underline;
  style.background = line.background_color;
  if (line.box) {
    style.text_align = line.box->text_align;
    style.line_height = line.box->line_height;
    style.font_family = line.box->font_family;
  }
  if (line.font_size_px) {
    if (*line.font_size_px <= 10) style.scale = 1;
    else if (*line.font_size_px <= 18) style.scale = 2;
    else style.scale = 3;
  }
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
    // Fake bold by stamping a second copy offset by one pixel.
    hound::text::draw_text(draw_rect, text, x + 1, y, scale, color);
  }
}

void draw_text_any(platform::SdlPlatform& platform,
                   const FontContext& fonts,
                   std::string_view text,
                   int x,
                   int y,
                   const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family);
  if (font) {
    auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { platform.fill_rect(rect, c); };
    font->draw(draw_rect, text, x, y, style.color);
    return;
  }
  draw_bitmap_text(platform, text, x, y, style.scale, style.color,
                   style.font_weight && *style.font_weight >= 700);
}

int text_width_any(const FontContext& fonts, std::string_view text, const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family);
  if (font) {
    return font->measure(text);
  }
  return static_cast<int>(text.size()) * char_advance(style.scale);
}

int line_height_any(const FontContext& fonts, const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family);
  // Custom line-height overrides font metrics.
  if (style.line_height) {
    const auto& len = *style.line_height;
    const int font_px = font ? font->pixel_size() : 16;
    if (len.unitless) {
      // Unitless value is a multiplier of font size (e.g. line-height: 1.5).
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
  // Draw below the text line, close to the text baseline.
  platform.fill_rect(gfx::Rect{x, y + h - 3, w, 1}, style.color);
}

// Advance `pos` to the start of the next UTF-8 glyph.
std::size_t utf8_next(std::string_view text, std::size_t pos) {
  if (pos >= text.size()) return pos;
  const unsigned char c = static_cast<unsigned char>(text[pos]);
  if ((c & 0x80) == 0) return pos + 1;
  if ((c >> 5) == 0x6 && pos + 2 <= text.size()) return pos + 2;
  if ((c >> 4) == 0xE && pos + 3 <= text.size()) return pos + 3;
  if ((c >> 3) == 0x1E && pos + 4 <= text.size()) return pos + 4;
  return pos + 1;
}

// Width of a single glyph, measured by the font (glyph advance) when
// available, otherwise the fixed bitmap advance.
int glyph_width_any(const FontContext& fonts, std::string_view glyph, const Style& style) {
  const text::Font* font = fonts.for_family(style.font_family);
  if (font) return font->measure(glyph);
  return char_advance(style.scale);
}

std::size_t wrap_end_any(const FontContext& fonts,
                         std::string_view text,
                         std::size_t start,
                         int max_width,
                         const Style& style) {
  const std::size_t remaining = text.size() - start;
  if (remaining == 0) {
    return start;
  }
  if (text_width_any(fonts, text.substr(start, remaining), style) <= max_width) {
    return text.size();
  }

  // Grow one glyph at a time, measuring each glyph's advance. Prefer breaking
  // at a space; if no space fits, break mid-word (forcing at least one glyph).
  std::size_t last_space = std::string_view::npos;
  std::size_t end = start;
  int running = 0;
  while (end < text.size()) {
    const std::size_t glyph_end = utf8_next(text, end);
    const int glyph_w = glyph_width_any(fonts, text.substr(end, glyph_end - end), style);
    if (running + glyph_w > max_width) {
      break;
    }
    running += glyph_w;
    if (text[end] == ' ') {
      last_space = end;
    }
    end = glyph_end;
  }

  if (end == start) {
    // Force at least one glyph even if it does not fit.
    end = utf8_next(text, start);
  } else if (last_space != std::string_view::npos && last_space > start) {
    end = last_space;
  }
  return end;
}

int measure_wrapped_height(const FontContext& fonts,
                           std::string_view text,
                           int max_width,
                           const Style& style) {
  std::size_t pos = 0;
  int height = 0;
  while (pos < text.size()) {
    const std::size_t end = wrap_end_any(fonts, text, pos, max_width, style);
    if (end <= pos) break;
    height += line_height_any(fonts, style);
    pos = end;
    if (pos < text.size() && text[pos] == ' ') ++pos;
  }
  if (height == 0) {
    height = line_height_any(fonts, style);
  }
  return height;
}

void paint_box(platform::SdlPlatform& platform,
               const layout::Box& box,
               const gfx::Rect& area,
               int scroll_y) {
  if (box.display == layout::BoxDisplay::None) return;

  const int ox = area.x + kContentPadding;
  const int oy = area.y + kContentPadding - scroll_y;

  auto screen = [&](const gfx::Rect& r) {
    return gfx::Rect{ox + r.x, oy + r.y, r.w, r.h};
  };

  // Background fills the padding box (content + padding).
  if (box.background_color) {
    platform.fill_rect(screen(box.padding_box), *box.background_color);
  }

  // Border: draw a frame just outside the padding box.
  int bw = 0;
  if (box.border_width) {
    const auto& len = *box.border_width;
    if (!len.is_auto && !len.percent) bw = static_cast<int>(len.value);
  }
  if (box.border_color && bw > 0) {
    const gfx::Rect pb = screen(box.padding_box);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y - bw, pb.w + 2 * bw, bw}, *box.border_color);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y + pb.h, pb.w + 2 * bw, bw}, *box.border_color);
    platform.fill_rect(gfx::Rect{pb.x - bw, pb.y, bw, pb.h}, *box.border_color);
    platform.fill_rect(gfx::Rect{pb.x + pb.w, pb.y, bw, pb.h}, *box.border_color);
  }

  for (const auto& child : box.children) {
    paint_box(platform, *child, area, scroll_y);
  }
}

int paint_wrapped_line(platform::SdlPlatform& platform,
                       const FontContext& fonts,
                       std::string_view text,
                       int x,
                       int y,
                       int max_width,
                       const Style& style,
                       int clip_top,
                       int clip_bottom) {
  std::size_t pos = 0;
  int line_y = y;
  while (pos < text.size()) {
    const std::size_t end = wrap_end_any(fonts, text, pos, max_width, style);
    if (end <= pos) break;
    std::string_view part = text.substr(pos, end - pos);
    if (!part.empty() && part.front() == ' ') {
      part.remove_prefix(1);
    }
    if (!part.empty()) {
      const int h = line_height_any(fonts, style);
      const int part_w = text_width_any(fonts, part, style);

      // Step 2: apply text alignment within the line width.
      int part_x = x;
      if (style.text_align == css::TextAlign::Center) {
        part_x = x + (max_width - part_w) / 2;
      } else if (style.text_align == css::TextAlign::Right) {
        part_x = x + (max_width - part_w);
      }

      if (line_y + h >= clip_top && line_y <= clip_bottom) {
        draw_line_background(platform, part_x, line_y, part_w, h, style);
        draw_text_any(platform, fonts, part, part_x, line_y, style);
        draw_line_underline(platform, part_x, line_y, h, part_w, style);
      }
      line_y += h;
    }
    pos = end;
  }
  if (pos == 0) {
    line_y += line_height_any(fonts, style);
  }
  return line_y;
}

} // namespace

int measure_line_height(const FontContext& fonts, const layout::Line& line, int content_width) {
  if (content_width <= 0) return 0;
  Style style = style_for(line.kind);
  apply_line_style(style, line);
  return measure_wrapped_height(fonts, line.text, content_width, style);
}

int document_height(const layout::DocumentLayout& doc, int content_width,
                    const FontContext& fonts) {
  // Use the box tree's total height when available (includes margins/padding/borders).
  if (doc.root.margin_box.h > 0) {
    return doc.root.margin_box.h;
  }

  const int padding = kContentPadding;
  const int max_width = std::max(100, content_width - padding * 2);
  int y = padding;

  if (doc.lines.empty()) {
    return y + 40;
  }

  for (const auto& line : doc.lines) {
    if (line.kind == layout::LineKind::Spacer) {
      y += 6;
      continue;
    }
    if (line.kind == layout::LineKind::Rule) {
      y += 14;
      continue;
    }
    const Style style = style_for(line.kind);
    Style measured = style;
    apply_line_style(measured, line);
    const int indent_px = line.indent * 20;
    y += measure_wrapped_height(fonts, line.text, max_width - indent_px, measured);
  }
  return y + padding;
}

void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    const FontContext& fonts) {
  platform.fill_rect(area, gfx::rgb(250, 250, 248));

  // Step 3: paint box decorations (background / border / padding) from the box tree.
  paint_box(platform, doc.root, area, scroll_y);

  const int padding = kContentPadding;
  const int x0 = area.x + padding;
  const int max_width = std::max(100, area.w - padding * 2);
  int y = area.y + padding - scroll_y;
  const int clip_top = area.y;
  const int clip_bottom = area.y + area.h;

  // NOTE: doc.title is document metadata (the tab/window title), not page
  // content. It is intentionally not painted here — doing so overlapped the
  // first block box, which also starts at the content origin.

  if (doc.lines.empty()) {
    draw_bitmap_text(platform, "(empty document)", x0, y, 2, gfx::rgb(110, 115, 125));
    return;
  }

  hound::layout::Box* last_box = nullptr;
  for (const auto& line : doc.lines) {
    if (line.kind == layout::LineKind::Spacer) {
      y += 6;
      continue;
    }
    if (line.kind == layout::LineKind::Rule) {
      if (y + 8 >= clip_top) {
        platform.fill_rect(gfx::Rect{x0, y + 4, max_width, 1}, gfx::rgb(205, 210, 218));
      }
      y += 14;
      continue;
    }

    // Step 1: when a line belongs to a box, position it inside the box's
    // content rectangle instead of using the ad-hoc x0/max_width.
    int line_x = x0 + line.indent * 20;
    int line_w = max_width - line.indent * 20;
    if (line.box) {
      line_x = area.x + padding + line.box->content_box.x;
      line_w = line.box->content_box.w;
      if (line.box != last_box) {
        y = area.y + padding - scroll_y + line.box->content_box.y;
      }
    }

    if (y > clip_bottom) {
      break;
    }

    Style style = style_for(line.kind);
    apply_line_style(style, line);
    y = paint_wrapped_line(platform, fonts, line.text, line_x, y, line_w, style,
                           clip_top, clip_bottom);
    last_box = line.box;
  }
}

std::string hit_test_link(const layout::DocumentLayout& doc,
                          const gfx::Rect& area,
                          int scroll_y,
                          int x,
                          int y,
                          const FontContext& fonts) {
  const int padding = 24;
  const int x0 = area.x + padding;
  const int max_width = std::max(100, area.w - padding * 2);
  int ly = area.y + padding - scroll_y;

  if (!doc.title.empty()) {
    const Style title_style{3, gfx::rgb(20, 22, 28), 14, true};
    ly += line_height_any(fonts, title_style) + 4;
  }

  for (const auto& line : doc.lines) {
    if (line.kind == layout::LineKind::Spacer) { ly += 6; continue; }
    if (line.kind == layout::LineKind::Rule) { ly += 14; continue; }

    Style style = style_for(line.kind);
    apply_line_style(style, line);
    const int indent_px = line.indent * 20;
    const int max_w = max_width - indent_px;
    std::size_t pos = 0;
    while (pos < line.text.size()) {
      const std::size_t end = wrap_end_any(fonts, line.text, pos, max_w, style);
      if (end <= pos) break;
      std::string_view part = line.text.substr(pos, end - pos);
      if (!part.empty() && part.front() == ' ') part.remove_prefix(1);
      const int h = line_height_any(fonts, style);
      if (!part.empty()) {
        const int line_x = x0 + indent_px;
        const int line_w = text_width_any(fonts, part, style);
        if (y >= ly && y < ly + h && x >= line_x && x < line_x + line_w) {
          if (!line.href.empty()) return line.href;
        }
        ly += h;
      }
      pos = end;
    }
    if (pos == 0) ly += line_height_any(fonts, style);
  }
  return {};
}

} // namespace hound::render
