#pragma once

#include <string>
#include <string_view>

#include "gfx/primitives.h"
#include "layout/document_layout.h"
#include "platform/sdl_platform.h"
#include "text/font.h"

namespace hound::render {

// Uniform inset applied to document content (text, box decorations) within the
// content area, and subtracted from the width passed to box layout.
inline constexpr int kContentPadding = 24;

// Collection of loaded fonts keyed by generic family name. Fonts are cached
// by (family, pixel_size) in Font::load_family, so for_family is cheap to call
// repeatedly.
struct FontContext {
  const text::Font* for_family(const std::string& family, int weight = 400,
                               int pixel_size = 16) const {
    auto font = text::Font::load_family(family, weight, pixel_size);
    return font ? font.get() : nullptr;
  }
};

// Inline measurement callbacks for layout, using the same style/font
// resolution as paint. `width` measures text with `box`'s font; `line_height`
// returns the line height for `box`'s font (honoring its CSS line-height).
int measure_inline_width(const FontContext& fonts, const layout::Box& box,
                         std::string_view text);
int measure_inline_line_height(const FontContext& fonts, const layout::Box& box);

int document_height(const layout::DocumentLayout& doc, int content_width,
                    const FontContext& fonts = {});
void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    const FontContext& fonts = {});
std::string hit_test_link(const layout::DocumentLayout& doc,
                          const gfx::Rect& area,
                          int scroll_y,
                          int x,
                          int y,
                          const FontContext& fonts = {});

} // namespace hound::render
