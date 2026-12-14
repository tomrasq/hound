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
  gfx::Color color{220, 225, 235, 255};
  int line_gap = 6;
};

Style style_for(layout::LineKind kind) {
  switch (kind) {
  case layout::LineKind::Heading:
    return Style{3, gfx::rgb(240, 242, 246), 10};
  case layout::LineKind::Link:
    return Style{2, gfx::rgb(120, 170, 255), 6};
  case layout::LineKind::Rule:
    return Style{2, gfx::rgb(120, 125, 135), 8};
  case layout::LineKind::Spacer:
    return Style{2, gfx::rgb(0, 0, 0), 6};
  case layout::LineKind::Text:
  default:
    return Style{2, gfx::rgb(220, 225, 235), 6};
  }
}

int char_advance(int scale) { return (text::glyph_width + 1) * scale; }

void draw_text(platform::SdlPlatform& platform,
               std::string_view text,
               int x,
               int y,
               int scale,
               gfx::Color color) {
  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color c) { platform.fill_rect(rect, c); };
  hound::text::draw_text(draw_rect, text, x, y, scale, color);
}

std::size_t wrap_end(std::string_view text, std::size_t start, int max_chars) {
  const std::size_t remaining = text.size() - start;
  if (static_cast<int>(remaining) <= max_chars) {
    return text.size();
  }
  std::size_t end = start + static_cast<std::size_t>(max_chars);
  // Try to wrap at whitespace.
  std::size_t last_space = std::string_view::npos;
  for (std::size_t i = start; i < end; ++i) {
    if (text[i] == ' ') {
      last_space = i;
    }
  }
  if (last_space != std::string_view::npos && last_space > start) {
    return last_space;
  }
  return end;
}

int paint_wrapped_line(platform::SdlPlatform& platform,
                       std::string_view text,
                       int x,
                       int y,
                       int max_width,
                       const Style& style) {
  const int adv = char_advance(style.scale);
  const int max_chars = std::max(1, max_width / adv);
  std::size_t pos = 0;
  int line_y = y;
  while (pos < text.size()) {
    const std::size_t end = wrap_end(text, pos, max_chars);
    std::string_view part = text.substr(pos, end - pos);
    if (!part.empty() && part.front() == ' ') {
      part.remove_prefix(1);
    }
    if (!part.empty()) {
      draw_text(platform, part, x, line_y, style.scale, style.color);
      line_y += text::glyph_height * style.scale + style.line_gap;
    }
    pos = end;
  }
  if (pos == 0) {
    line_y += text::glyph_height * style.scale + style.line_gap;
  }
  return line_y;
}

} // namespace

void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc) {
  platform.fill_rect(area, gfx::rgb(18, 19, 23));

  const int padding = 24;
  int x = area.x + padding;
  int y = area.y + padding;
  const int max_width = std::max(100, area.w - padding * 2);

  // Title bar-ish header
  if (!doc.title.empty()) {
    draw_text(platform, doc.title, x, y, 3, gfx::rgb(245, 246, 248));
    y += text::glyph_height * 3 + 14;
    platform.fill_rect(gfx::Rect{x, y - 6, std::min(max_width, 600), 1}, gfx::rgb(70, 74, 84));
  }

  if (doc.lines.empty()) {
    draw_text(platform, "(empty document)", x, y, 2, gfx::rgb(140, 145, 155));
    return;
  }

  for (const auto& line : doc.lines) {
    if (y > area.y + area.h - 20) {
      draw_text(platform, "...", x, area.y + area.h - 24, 2, gfx::rgb(140, 145, 155));
      return;
    }

    if (line.kind == layout::LineKind::Spacer) {
      y += 6;
      continue;
    }
    if (line.kind == layout::LineKind::Rule) {
      platform.fill_rect(gfx::Rect{x, y + 4, max_width, 1}, gfx::rgb(75, 80, 90));
      y += 14;
      continue;
    }

    const Style style = style_for(line.kind);
    const int indent_px = line.indent * 20;
    y = paint_wrapped_line(platform, line.text, x + indent_px, y, max_width - indent_px, style);
  }
}

} // namespace hound::render
