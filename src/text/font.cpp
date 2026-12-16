#include "text/font.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hound::text {
namespace {

struct Glyph {
  std::vector<std::uint8_t> alpha; // w*h
  int w = 0;
  int h = 0;
  int bearing_x = 0;
  int bearing_y = 0;
  int advance = 0; // pixels
};

std::string find_font_path(const std::string& family, int weight) {
  std::string path;
  FcConfig* config = FcInitLoadConfigAndFonts();
  if (!config) {
    return path;
  }

  FcPattern* pat = FcPatternCreate();
  FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8*>(family.c_str()));
  // Map CSS font-weight to fontconfig weight.
  int fc_weight = 80; // FC_WEIGHT_REGULAR
  if (weight >= 700) fc_weight = 200; // FC_WEIGHT_BOLD
  else if (weight >= 600) fc_weight = 180; // FC_WEIGHT_SEMIBOLD
  else if (weight >= 500) fc_weight = 100; // FC_WEIGHT_MEDIUM
  FcPatternAddInteger(pat, FC_WEIGHT, fc_weight);
  FcConfigSubstitute(config, pat, FcMatchPattern);
  FcDefaultSubstitute(pat);

  FcResult result = FcResultNoMatch;
  FcPattern* match = FcFontMatch(config, pat, &result);
  if (match) {
    FcChar8* file = nullptr;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
      path = reinterpret_cast<const char*>(file);
    }
    FcPatternDestroy(match);
  }

  FcPatternDestroy(pat);
  FcConfigDestroy(config);
  return path;
}

std::uint32_t decode_utf8(std::string_view text, std::size_t& i) {
  const auto uc = static_cast<unsigned char>(text[i]);
  if (uc < 0x80) {
    ++i;
    return uc;
  }
  if ((uc >> 5) == 0x6 && i + 1 < text.size()) {
    const std::uint32_t cp = ((uc & 0x1F) << 6) |
                             (static_cast<unsigned char>(text[i + 1]) & 0x3F);
    i += 2;
    return cp;
  }
  if ((uc >> 4) == 0xE && i + 2 < text.size()) {
    const std::uint32_t cp = ((uc & 0x0F) << 12) |
                             ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 6) |
                             (static_cast<unsigned char>(text[i + 2]) & 0x3F);
    i += 3;
    return cp;
  }
  if ((uc >> 3) == 0x1E && i + 3 < text.size()) {
    const std::uint32_t cp = ((uc & 0x07) << 18) |
                             ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 12) |
                             ((static_cast<unsigned char>(text[i + 2]) & 0x3F) << 6) |
                             ((static_cast<unsigned char>(text[i + 3]) & 0x3F));
    i += 4;
    return cp;
  }
  ++i;
  return '?';
}

} // namespace

std::unordered_map<std::string, std::shared_ptr<Font>> Font::cache_;

struct Font::Impl {
  FT_Library ft = nullptr;
  FT_Face face = nullptr;
  int pixel_size = 16;
  int weight = 400;
  mutable std::unordered_map<std::uint32_t, Glyph> cache;

  Glyph load_glyph(std::uint32_t cp) const {
    Glyph g;
    if (!face) {
      return g;
    }
    if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) {
      return g;
    }
    const FT_GlyphSlot slot = face->glyph;
    g.w = static_cast<int>(slot->bitmap.width);
    g.h = static_cast<int>(slot->bitmap.rows);
    g.bearing_x = slot->bitmap_left;
    g.bearing_y = slot->bitmap_top;
    g.advance = static_cast<int>(slot->advance.x >> 6);
    g.alpha.assign(static_cast<std::size_t>(g.w * g.h), 0);
    for (int row = 0; row < g.h; ++row) {
      for (int col = 0; col < g.w; ++col) {
        g.alpha[static_cast<std::size_t>(row * g.w + col)] =
            slot->bitmap.buffer[row * slot->bitmap.pitch + col];
      }
    }
    return g;
  }

  const Glyph& glyph(std::uint32_t cp) const {
    auto it = cache.find(cp);
    if (it != cache.end()) {
      return it->second;
    }
    auto [ins, _] = cache.emplace(cp, load_glyph(cp));
    return ins->second;
  }
};

Font::Font() : impl_(std::make_shared<Impl>()) {
  if (FT_Init_FreeType(&impl_->ft) != 0) {
    impl_->ft = nullptr;
  }
}

Font::~Font() {
  if (!impl_) return;
  if (impl_->face) {
    FT_Done_Face(impl_->face);
  }
  if (impl_->ft) {
    FT_Done_FreeType(impl_->ft);
  }
}

Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;

std::shared_ptr<Font> Font::load_family(const std::string& family, int weight,
                                        int pixel_size) {
  std::string key = family + ":" + std::to_string(weight) + ":" +
                    std::to_string(pixel_size);
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    return it->second;
  }

  auto font = std::make_shared<Font>();
  if (!font->impl_->ft) {
    return nullptr;
  }
  const std::string path = find_font_path(family, weight);
  if (path.empty()) {
    return nullptr;
  }
  if (FT_New_Face(font->impl_->ft, path.c_str(), 0, &font->impl_->face) != 0) {
    return nullptr;
  }
  font->impl_->pixel_size = pixel_size;
  font->impl_->weight = weight;
  FT_Set_Pixel_Sizes(font->impl_->face, 0, static_cast<FT_UInt>(pixel_size));

  cache_.emplace(key, font);
  return font;
}

int Font::measure(std::string_view text) const {
  if (!impl_ || !impl_->face) {
    return static_cast<int>(text.size()) * 8;
  }
  int width = 0;
  for (std::size_t i = 0; i < text.size();) {
    const std::uint32_t cp = decode_utf8(text, i);
    width += impl_->glyph(cp).advance;
  }
  return width;
}

int Font::line_height() const {
  if (!impl_ || !impl_->face) {
    return impl_ ? impl_->pixel_size + 4 : 20;
  }
  // Use face metrics.
  const auto size = impl_->face->size;
  if (size && size->metrics.height > 0) {
    return static_cast<int>(size->metrics.height >> 6);
  }
  return impl_->pixel_size + 4;
}

int Font::ascent() const {
  if (!impl_ || !impl_->face) {
    return impl_ ? (impl_->pixel_size * 3) / 4 : 12;
  }
  const auto metrics = impl_->face->size->metrics;
  return metrics.ascender > 0 ? static_cast<int>(metrics.ascender >> 6) : impl_->pixel_size;
}

int Font::descent() const {
  if (!impl_ || !impl_->face) {
    return impl_ ? impl_->pixel_size / 4 : 4;
  }
  const auto metrics = impl_->face->size->metrics;
  return metrics.descender < 0 ? static_cast<int>((-metrics.descender) >> 6) : 0;
}

int Font::pixel_size() const { return impl_ ? impl_->pixel_size : 0; }

int Font::weight() const { return impl_ ? impl_->weight : 400; }

void Font::draw_impl_raw(GlyphDrawFn fn, void* ctx, std::string_view text, int x, int y,
                         gfx::Color color) const {
  if (!impl_ || !impl_->face) {
    return;
  }
  const int baseline = y + static_cast<int>(impl_->face->size->metrics.ascender >> 6);
  int pen_x = x;
  for (std::size_t i = 0; i < text.size();) {
    const std::uint32_t cp = decode_utf8(text, i);
    const Glyph& g = impl_->glyph(cp);
    const int gx = pen_x + g.bearing_x;
    const int gy = baseline - g.bearing_y;

    // Draw as horizontal runs to reduce rect count.
    for (int row = 0; row < g.h; ++row) {
      int col = 0;
      while (col < g.w) {
        const std::uint8_t a = g.alpha[static_cast<std::size_t>(row * g.w + col)];
        if (a == 0) {
          ++col;
          continue;
        }
        int end = col + 1;
        while (end < g.w && g.alpha[static_cast<std::size_t>(row * g.w + end)] == a) {
          ++end;
        }
        fn(ctx, gx + col, gy + row, end - col, 1, a, color);
        col = end;
      }
    }

    pen_x += g.advance;
  }
}

} // namespace hound::text
