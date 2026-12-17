#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "gfx/primitives.h"
#include "platform/events.h"

namespace hound::gfx {
struct Image;
}

namespace hound::platform {

struct WindowConfig {
  std::string title;
  int width = 1280;
  int height = 800;
  bool resizable = true;
};

class SdlPlatform {
public:
  static std::optional<SdlPlatform> create(const WindowConfig& config, std::string& out_error);

  ~SdlPlatform();
  SdlPlatform(SdlPlatform&&) noexcept;
  SdlPlatform& operator=(SdlPlatform&&) noexcept;
  SdlPlatform(const SdlPlatform&) = delete;
  SdlPlatform& operator=(const SdlPlatform&) = delete;

  std::optional<Event> poll_event();
  void wait_event_timeout(int ms);

  void clear(gfx::Color color);
  void fill_rect(const gfx::Rect& rect, gfx::Color color);
  void set_clip(const gfx::Rect& rect);
  void clear_clip();
  void present();

  gfx::Rect window_size() const;
  void set_clipboard_text(std::string_view text);
  std::string clipboard_text() const;

  // Draw an image stretched to fill `rect` (screen space). Used for replaced
  // elements such as . The texture is created on each call; fine for a
  // minimal experiment.
  void draw_image(const gfx::Image& image, const gfx::Rect& rect);

  const std::string& error() const;

  struct Impl;

private:
  SdlPlatform();
  std::unique_ptr<Impl> impl_;
};

} // namespace hound::platform
