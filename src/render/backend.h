#pragma once

#include <cstdint>

namespace hound::render {

struct Color {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;
};

struct Rect {
  float x = 0;
  float y = 0;
  float w = 0;
  float h = 0;
};

// Backend abstracts the painting target (software surface, GPU, etc.).
class Backend {
public:
  virtual ~Backend() = default;

  virtual void clear(Color color) = 0;
  virtual void fill_rect(const Rect& rect, Color color) = 0;
  virtual void present() = 0;
};

} // namespace hound::render
