#pragma once

#include <string>

#include "gfx/primitives.h"
#include "layout/document_layout.h"
#include "platform/sdl_platform.h"
#include "text/font.h"

namespace hound::render {

// Uniform inset applied to document content (text, box decorations) within the
// content area, and subtracted from the width passed to box layout.
inline constexpr int kContentPadding = 24;

// Collection of loaded fonts keyed by generic family name.
struct FontContext {
  const text::Font* sans = nullptr;
  const text::Font* serif = nullptr;
  const text::Font* mono = nullptr;

  const text::Font* for_family(const std::string& family) const {
    if (family == "serif" && serif) return serif;
    if ((family == "monospace" || family == "mono") && mono) return mono;
    return sans;
  }
};

// Wrapped pixel height of a single line at a given content width, measured
// exactly as paint does (same style/font resolution). Used by layout to size
// box heights from text content.
int measure_line_height(const FontContext& fonts, const layout::Line& line, int content_width);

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
