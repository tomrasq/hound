#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <functional>

#include "gfx/primitives.h"
#include "layout/document_layout.h"
#include "platform/sdl_platform.h"
#include "text/font.h"

namespace hound::render {

// Uniform inset applied to document content (text, box decorations) within the
// content area, and subtracted from the width passed to box layout.
inline constexpr int kContentPadding = 8;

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

// Optional paint diagnostics. Enabled through the environment variables
// HOUND_DEBUG_BOXES / HOUND_DEBUG_LINES so normal rendering is unaffected.
struct PaintOptions {
  bool debug_boxes = false;
  bool debug_lines = false;
};

// Shared state for one paint pass. All box/line geometry is in document space;
// PaintContext converts to screen space once and applies the clip stack.
class PaintContext {
 public:
  PaintContext(platform::SdlPlatform& platform,
               const FontContext& fonts,
               const gfx::Rect& area,
               int scroll_y,
               int scroll_x,
               PaintOptions options = {});

  ~PaintContext();

  PaintContext(const PaintContext&) = delete;
  PaintContext& operator=(const PaintContext&) = delete;

  platform::SdlPlatform& platform() { return platform_; }
  const FontContext& fonts() const { return fonts_; }
  const PaintOptions& options() const { return options_; }
  const gfx::Rect& area() const { return area_; }
  int scroll_y() const { return scroll_y_; }
  int scroll_x() const { return scroll_x_; }

  int sx(int doc_x) const {
    return viewport_relative ? (area_.x + doc_x)
                             : (area_.x + kContentPadding - scroll_x_ + doc_x);
  }
  int sy(int doc_y) const {
    return viewport_relative ? (area_.y + doc_y)
                             : (area_.y + kContentPadding - scroll_y_ + doc_y);
  }

  // When true, sx()/sy()/screen()/fill()/push_clip() skip the scroll offset
  // and paint directly in screen space relative to the content area origin.
  // Used for position: fixed elements, which are viewport-relative in layout.
  bool viewport_relative = false;

  gfx::Rect screen(const gfx::Rect& doc_rect) const {
    return gfx::Rect{sx(doc_rect.x), sy(doc_rect.y), doc_rect.w, doc_rect.h};
  }

  // Fill a document-space rect, intersected with the active clip.
  void fill(const gfx::Rect& doc_rect, gfx::Color color);

  // Clip stack for future overflow/positioned content.
  void push_clip(const gfx::Rect& doc_rect);
  void pop_clip();

 private:
  platform::SdlPlatform& platform_;
  const FontContext& fonts_;
  gfx::Rect area_;
  int scroll_y_;
  int scroll_x_;
  PaintOptions options_;
  std::vector<gfx::Rect> clips_;
};

// Inline measurement callbacks for layout, using the same style/font
// resolution as paint. `width` measures text with `box`'s font; `line_height`
// returns the line height for `box`'s font (honoring its CSS line-height).
int measure_inline_width(const FontContext& fonts, const layout::Box& box,
                         std::string_view text);
int measure_inline_line_height(const FontContext& fonts, const layout::Box& box);
int measure_inline_ascent(const FontContext& fonts, const layout::Box& box);

int document_height(const layout::DocumentLayout& doc, int content_width,
                    const FontContext& fonts = {});
int document_width(const layout::DocumentLayout& doc);
void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    int scroll_x,
                    const FontContext& fonts = {});
std::string hit_test_link(const layout::DocumentLayout& doc,
                          const gfx::Rect& area,
                          int scroll_y,
                          int scroll_x,
                          int x,
                          int y,
                          const FontContext& fonts = {});

} // namespace hound::render
