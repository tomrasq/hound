#pragma once

#include <string>

#include "gfx/primitives.h"
#include "layout/document_layout.h"
#include "platform/sdl_platform.h"
#include "text/font.h"

namespace hound::render {

int document_height(const layout::DocumentLayout& doc, int content_width, const text::Font* font = nullptr);
void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc,
                    int scroll_y,
                    const text::Font* font = nullptr);
std::string hit_test_link(const layout::DocumentLayout& doc,
                          const gfx::Rect& area,
                          int scroll_y,
                          int x,
                          int y,
                          const text::Font* font = nullptr);

} // namespace hound::render
