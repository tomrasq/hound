#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "gfx/primitives.h"

namespace hound::text {

class Font {
public:
  // Load (cached) a font face at the given pixel size and weight.
  // Same family+weight+size returns the same shared instance.
  static std::shared_ptr<Font> load_family(const std::string& family, int weight, int pixel_size);
  static std::shared_ptr<Font> load_default(int pixel_size) {
    return load_family("sans-serif", 400, pixel_size);
  }

  int weight() const;
  ~Font();
  Font(Font&&) noexcept;
  Font& operator=(Font&&) noexcept;
  Font(const Font&) = delete;
  Font& operator=(const Font&) = delete;

  int measure(std::string_view text) const;
  int line_height() const;
  int ascent() const;            // baseline to ascender, in pixels
  int descent() const;           // baseline to descender, in pixels
  int baseline_offset() const { return ascent(); }
  int pixel_size() const;

  template <typename DrawRect>
  void draw(DrawRect&& draw_rect, std::string_view text, int x, int y, gfx::Color color) const {
    draw_impl(
        [&draw_rect](int px, int py, int w, int h, std::uint8_t alpha, gfx::Color c) {
          gfx::Color out = c;
          out.a = static_cast<std::uint8_t>((static_cast<int>(c.a) * alpha) / 255);
          draw_rect(gfx::Rect{px, py, w, h}, out);
        },
        text, x, y, color);
  }

public:
  Font();
private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  static std::unordered_map<std::string, std::shared_ptr<Font>> cache_;

  using GlyphDrawFn = void (*)(void*, int, int, int, int, std::uint8_t, gfx::Color);
  void draw_impl_raw(GlyphDrawFn fn, void* ctx, std::string_view text, int x, int y,
                     gfx::Color color) const;

  template <typename Fn>
  void draw_impl(Fn&& fn, std::string_view text, int x, int y, gfx::Color color) const {
    auto wrapper = +[](void* ctx, int px, int py, int w, int h, std::uint8_t alpha, gfx::Color c) {
      (*static_cast<typename std::decay<Fn>::type*>(ctx))(px, py, w, h, alpha, c);
    };
    auto* ctx = static_cast<void*>(&fn);
    draw_impl_raw(wrapper, ctx, text, x, y, color);
  }
};

} // namespace hound::text
