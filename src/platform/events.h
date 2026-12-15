#pragma once

#include <cstdint>
#include <string>
#include <variant>

namespace hound::platform {

enum class Key {
  Unknown,
  Backspace,
  Delete,
  Left,
  Right,
  Home,
  End,
  Enter,
  Escape,
  A,
  C,
  V,
  X,
};

struct Quit {};

struct WindowResized {
  int width = 0;
  int height = 0;
};

struct MouseButtonDown {
  int x = 0;
  int y = 0;
  std::uint8_t button = 0;
};

struct MouseButtonUp {
  int x = 0;
  int y = 0;
  std::uint8_t button = 0;
};

struct MouseMotion {
  int x = 0;
  int y = 0;
  bool left_down = false;
};

struct MouseWheel {
  float x = 0.0f;
  float y = 0.0f;
  int mouse_x = 0;
  int mouse_y = 0;
};

struct TextInput {
  std::string text;
};

struct KeyDown {
  Key key = Key::Unknown;
  bool ctrl = false;
};

using Event = std::variant<Quit, WindowResized, MouseButtonDown, MouseButtonUp, MouseMotion, MouseWheel, TextInput, KeyDown>;

} // namespace hound::platform
