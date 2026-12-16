#pragma once

#include <cstdint>

namespace hound::gfx {

struct Color {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;

  constexpr bool operator==(const Color&) const = default;
};

struct Rect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

constexpr Color rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  return Color{r, g, b, 255};
}

constexpr bool contains(const Rect& rect, int px, int py) {
  return px >= rect.x && px < rect.x + rect.w && py >= rect.y && py < rect.y + rect.h;
}

// A 1D measure: px, percent, auto, or a unitless multiplier (line-height only).
struct Length {
  double value = 0.0;
  bool percent = false;
  bool is_auto = true;
  bool unitless = false;  // value is a multiplier of font size (e.g. line-height: 1.5)

  constexpr bool operator==(const Length&) const = default;
};

} // namespace hound::gfx
