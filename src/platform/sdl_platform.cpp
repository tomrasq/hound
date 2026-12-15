#include "platform/sdl_platform.h"

#include <SDL.h>

#include <utility>

namespace hound::platform {
namespace {

Key map_key(SDL_Keycode key) {
  switch (key) {
  case SDLK_BACKSPACE:
    return Key::Backspace;
  case SDLK_DELETE:
    return Key::Delete;
  case SDLK_LEFT:
    return Key::Left;
  case SDLK_RIGHT:
    return Key::Right;
  case SDLK_HOME:
    return Key::Home;
  case SDLK_END:
    return Key::End;
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    return Key::Enter;
  case SDLK_ESCAPE:
    return Key::Escape;
  case SDLK_a:
    return Key::A;
  case SDLK_c:
    return Key::C;
  case SDLK_v:
    return Key::V;
  case SDLK_x:
    return Key::X;
  default:
    return Key::Unknown;
  }
}

std::optional<Event> translate_event(const SDL_Event& e) {
  switch (e.type) {
  case SDL_QUIT:
    return Event{Quit{}};
  case SDL_WINDOWEVENT:
    if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
        e.window.event == SDL_WINDOWEVENT_RESIZED) {
      return Event{WindowResized{e.window.data1, e.window.data2}};
    }
    return std::nullopt;
  case SDL_MOUSEBUTTONDOWN:
    return Event{MouseButtonDown{e.button.x, e.button.y, e.button.button}};
  case SDL_MOUSEBUTTONUP:
    return Event{MouseButtonUp{e.button.x, e.button.y, e.button.button}};
  case SDL_MOUSEMOTION:
    return Event{MouseMotion{e.motion.x, e.motion.y, (e.motion.state & SDL_BUTTON_LMASK) != 0}};
  case SDL_MOUSEWHEEL: {
    int mx = 0;
    int my = 0;
    SDL_GetMouseState(&mx, &my);
    float dy = e.wheel.preciseY;
    float dx = e.wheel.preciseX;
    if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
      dy = -dy;
      dx = -dx;
    }
    // Natural scrolling: wheel/gesture up => content moves up => scroll down.
    // SDL gives positive y when scrolling up/away; negate so positive means scroll down.
    return Event{MouseWheel{dx, -dy, mx, my}};
  }
  case SDL_TEXTINPUT:
    return Event{TextInput{std::string(e.text.text)}};
  case SDL_KEYDOWN: {
    const auto mod = e.key.keysym.mod;
    const bool ctrl = (mod & KMOD_CTRL) != 0;
    return Event{KeyDown{map_key(e.key.keysym.sym), ctrl}};
  }
  default:
    return std::nullopt;
  }
}

} // namespace

struct SdlPlatform::Impl {
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  std::string error;
  bool video_inited = false;
};

SdlPlatform::SdlPlatform() : impl_(std::make_unique<Impl>()) {}

SdlPlatform::~SdlPlatform() {
  if (!impl_) {
    return;
  }
  if (impl_->renderer) {
    SDL_DestroyRenderer(impl_->renderer);
  }
  if (impl_->window) {
    SDL_DestroyWindow(impl_->window);
  }
  if (impl_->video_inited) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
}

SdlPlatform::SdlPlatform(SdlPlatform&&) noexcept = default;
SdlPlatform& SdlPlatform::operator=(SdlPlatform&&) noexcept = default;

std::optional<SdlPlatform> SdlPlatform::create(const WindowConfig& config, std::string& out_error) {
  SdlPlatform platform;

  if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
    out_error = SDL_GetError();
    return std::nullopt;
  }
  platform.impl_->video_inited = true;

  Uint32 flags = SDL_WINDOW_SHOWN;
  if (config.resizable) {
    flags |= SDL_WINDOW_RESIZABLE;
  }

  platform.impl_->window = SDL_CreateWindow(
      config.title.c_str(),
      SDL_WINDOWPOS_CENTERED,
      SDL_WINDOWPOS_CENTERED,
      config.width,
      config.height,
      flags);

  if (!platform.impl_->window) {
    out_error = SDL_GetError();
    return std::nullopt;
  }

  platform.impl_->renderer = SDL_CreateRenderer(
      platform.impl_->window,
      -1,
      SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);

  if (!platform.impl_->renderer) {
    // Fallback to software renderer if accelerated is unavailable.
    platform.impl_->renderer = SDL_CreateRenderer(platform.impl_->window, -1, SDL_RENDERER_SOFTWARE);
  }

  if (!platform.impl_->renderer) {
    out_error = SDL_GetError();
    return std::nullopt;
  }

  SDL_SetRenderDrawBlendMode(platform.impl_->renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput();
  return platform;
}

std::optional<Event> SdlPlatform::poll_event() {
  SDL_Event e;
  while (SDL_PollEvent(&e) == 1) {
    auto translated = translate_event(e);
    if (translated.has_value()) {
      return translated;
    }
  }
  return std::nullopt;
}

void SdlPlatform::wait_event_timeout(int ms) {
  SDL_WaitEventTimeout(nullptr, ms);
}

void SdlPlatform::clear(gfx::Color color) {
  SDL_SetRenderDrawColor(impl_->renderer, color.r, color.g, color.b, color.a);
  SDL_RenderClear(impl_->renderer);
}

void SdlPlatform::fill_rect(const gfx::Rect& rect, gfx::Color color) {
  SDL_SetRenderDrawColor(impl_->renderer, color.r, color.g, color.b, color.a);
  SDL_Rect r{rect.x, rect.y, rect.w, rect.h};
  SDL_RenderFillRect(impl_->renderer, &r);
}

void SdlPlatform::set_clip(const gfx::Rect& rect) {
  SDL_Rect r{rect.x, rect.y, rect.w, rect.h};
  SDL_RenderSetClipRect(impl_->renderer, &r);
}

void SdlPlatform::clear_clip() {
  SDL_RenderSetClipRect(impl_->renderer, nullptr);
}

void SdlPlatform::present() {
  SDL_RenderPresent(impl_->renderer);
}

gfx::Rect SdlPlatform::window_size() const {
  int w = 0;
  int h = 0;
  SDL_GetWindowSize(impl_->window, &w, &h);
  return gfx::Rect{0, 0, w, h};
}

void SdlPlatform::set_clipboard_text(std::string_view text) {
  // SDL expects null-terminated string.
  const std::string tmp(text);
  SDL_SetClipboardText(tmp.c_str());
}

std::string SdlPlatform::clipboard_text() const {
  if (SDL_HasClipboardText() != SDL_TRUE) {
    return {};
  }
  char* text = SDL_GetClipboardText();
  if (!text) {
    return {};
  }
  std::string result(text);
  SDL_free(text);
  return result;
}

const std::string& SdlPlatform::error() const {
  return impl_->error;
}

} // namespace hound::platform
