#pragma once

#include "gfx/primitives.h"
#include "layout/document_layout.h"
#include "platform/sdl_platform.h"

namespace hound::render {

void paint_document(platform::SdlPlatform& platform,
                    const gfx::Rect& area,
                    const layout::DocumentLayout& doc);

} // namespace hound::render
