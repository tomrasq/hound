#include "platform/sdl_platform.h"

#include <SDL.h>

#include <algorithm>
#include "gfx/image.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <string_view>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <SDL_syswm.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#endif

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

#if defined(__linux__)
  // Separate X11 connection used only to read XInput2 smooth-scroll valuators.
  // SDL2 2.30.9 (X11) reports wheel as integer button-4/5 ticks, which feels
  // stepped. XI2 RawMotion gives fractional scroll valuators (like libinput).
  Display* xi_dpy = nullptr;
  int xi_opcode = -1;
  std::vector<Event> pending;

  struct ScrollValuator {
    int number = 0;
    int scroll_type = 0; // XIScrollTypeVertical/Horizontal
    double increment = 0.0;
    double last_value = 0.0;
    bool has_last = false;
  };
  struct XiDevice {
    int device_id = 0;
    std::vector<ScrollValuator> scrolls;
  };
  std::vector<XiDevice> xi_devices;
#endif
};

SdlPlatform::SdlPlatform() : impl_(std::make_unique<Impl>()) {}

SdlPlatform::SdlPlatform(SdlPlatform&&) noexcept = default;
SdlPlatform& SdlPlatform::operator=(SdlPlatform&&) noexcept = default;

#if defined(__linux__)
namespace {

struct Xi2Api {
  void* libxi = nullptr;
  void* libx11 = nullptr;
  Display* (*XOpenDisplay)(const char*) = nullptr;
  int (*XCloseDisplay)(Display*) = nullptr;
  int (*XPending)(Display*) = nullptr;
  int (*XNextEvent)(Display*, XEvent*) = nullptr;
  Bool (*XQueryExtension)(Display*, const char*, int*, int*, int*) = nullptr;
  Status (*XIQueryVersion)(Display*, int*, int*) = nullptr;
  XIDeviceInfo* (*XIQueryDevice)(Display*, int, int*) = nullptr;
  void (*XIFreeDeviceInfo)(XIDeviceInfo*) = nullptr;
  Status (*XISelectEvents)(Display*, Window, XIEventMask*, int) = nullptr;
  int (*XFlush)(Display*) = nullptr;
  Bool (*XGetEventData)(Display*, XGenericEventCookie*) = nullptr;
  void (*XFreeEventData)(Display*, XGenericEventCookie*) = nullptr;
  Window (*XDefaultRootWindow)(Display*) = nullptr;
  int (*XSync)(Display*, Bool) = nullptr;
  int (*(*XSetErrorHandler)(int (*)(Display*, XErrorEvent*)))(Display*, XErrorEvent*) = nullptr;
  bool ok = false;
};

Xi2Api& xi2_api() {
  static Xi2Api api;
  static bool inited = false;
  if (inited) return api;
  inited = true;
  api.libx11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
  if (!api.libx11) api.libx11 = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL);
  api.libxi = dlopen("libXi.so.6", RTLD_LAZY | RTLD_LOCAL);
  if (!api.libxi) api.libxi = dlopen("libXi.so", RTLD_LAZY | RTLD_LOCAL);
  if (!api.libx11 || !api.libxi) return api;

  auto sym = [](void* lib, const char* name) -> void* { return dlsym(lib, name); };
  api.XOpenDisplay = reinterpret_cast<Display* (*)(const char*)>(sym(api.libx11, "XOpenDisplay"));
  api.XCloseDisplay = reinterpret_cast<int (*)(Display*)>(sym(api.libx11, "XCloseDisplay"));
  api.XPending = reinterpret_cast<int (*)(Display*)>(sym(api.libx11, "XPending"));
  api.XNextEvent = reinterpret_cast<int (*)(Display*, XEvent*)>(sym(api.libx11, "XNextEvent"));
  api.XQueryExtension = reinterpret_cast<Bool (*)(Display*, const char*, int*, int*, int*)>(sym(api.libx11, "XQueryExtension"));
  api.XFlush = reinterpret_cast<int (*)(Display*)>(sym(api.libx11, "XFlush"));
  api.XGetEventData = reinterpret_cast<Bool (*)(Display*, XGenericEventCookie*)>(sym(api.libx11, "XGetEventData"));
  api.XFreeEventData = reinterpret_cast<void (*)(Display*, XGenericEventCookie*)>(sym(api.libx11, "XFreeEventData"));
  api.XDefaultRootWindow = reinterpret_cast<Window (*)(Display*)>(sym(api.libx11, "XDefaultRootWindow"));

  api.XIQueryVersion = reinterpret_cast<Status (*)(Display*, int*, int*)>(sym(api.libxi, "XIQueryVersion"));
  api.XIQueryDevice = reinterpret_cast<XIDeviceInfo* (*)(Display*, int, int*)>(sym(api.libxi, "XIQueryDevice"));
  api.XIFreeDeviceInfo = reinterpret_cast<void (*)(XIDeviceInfo*)>(sym(api.libxi, "XIFreeDeviceInfo"));
  api.XISelectEvents = reinterpret_cast<Status (*)(Display*, Window, XIEventMask*, int)>(sym(api.libxi, "XISelectEvents"));
  api.XSync = reinterpret_cast<int (*)(Display*, Bool)>(sym(api.libx11, "XSync"));
  api.XSetErrorHandler = reinterpret_cast<int (*(*)(int (*)(Display*, XErrorEvent*)))(Display*, XErrorEvent*)>(sym(api.libx11, "XSetErrorHandler"));

  api.ok = api.XOpenDisplay && api.XCloseDisplay && api.XPending && api.XNextEvent &&
           api.XQueryExtension && api.XFlush && api.XGetEventData && api.XFreeEventData &&
           api.XDefaultRootWindow && api.XIQueryVersion && api.XIQueryDevice &&
           api.XIFreeDeviceInfo && api.XISelectEvents && api.XSync && api.XSetErrorHandler;
  return api;
}

void xi2_rebuild_devices(SdlPlatform::Impl& impl) {
  impl.xi_devices.clear();
  auto& api = xi2_api();
  if (!impl.xi_dpy || !api.ok) return;
  int ndevices = 0;
  // Query ALL devices (masters + slaves). Scroll valuators are typically on
  // physical/slave pointer devices, not on master pointers.
  XIDeviceInfo* info = api.XIQueryDevice(impl.xi_dpy, XIAllDevices, &ndevices);
  if (!info) return;
  for (int i = 0; i < ndevices; ++i) {
    XIDeviceInfo& dev = info[i];
    // Prefer physical (slave/floating) pointer devices; skip masters to avoid
    // double-counting the same motion reported via master+slave.
    if (dev.use != XISlavePointer && dev.use != XIFloatingSlave) continue;
    SdlPlatform::Impl::XiDevice d;
    d.device_id = dev.deviceid;
    for (int c = 0; c < dev.num_classes; ++c) {
      auto* any = dev.classes[c];
      if (any->type == XIScrollClass) {
        auto* sc = reinterpret_cast<XIScrollClassInfo*>(any);
        SdlPlatform::Impl::ScrollValuator v;
        v.number = sc->number;
        v.scroll_type = sc->scroll_type;
        v.increment = sc->increment;
        d.scrolls.push_back(v);
      }
    }
    if (!d.scrolls.empty()) impl.xi_devices.push_back(std::move(d));
  }
  // Fallback: if no slave had scroll valuators, accept masters.
  if (impl.xi_devices.empty()) {
    for (int i = 0; i < ndevices; ++i) {
      XIDeviceInfo& dev = info[i];
      if (dev.use != XIMasterPointer) continue;
      SdlPlatform::Impl::XiDevice d;
      d.device_id = dev.deviceid;
      for (int c = 0; c < dev.num_classes; ++c) {
        auto* any = dev.classes[c];
        if (any->type == XIScrollClass) {
          auto* sc = reinterpret_cast<XIScrollClassInfo*>(any);
          SdlPlatform::Impl::ScrollValuator v;
          v.number = sc->number;
          v.scroll_type = sc->scroll_type;
          v.increment = sc->increment;
          d.scrolls.push_back(v);
        }
      }
      if (!d.scrolls.empty()) impl.xi_devices.push_back(std::move(d));
    }
  }
  api.XIFreeDeviceInfo(info);
}

SdlPlatform::Impl::ScrollValuator* xi2_find_valuator(SdlPlatform::Impl::XiDevice& dev, int number) {
  for (auto& v : dev.scrolls) if (v.number == number) return &v;
  return nullptr;
}

SdlPlatform::Impl::XiDevice* xi2_find_device(SdlPlatform::Impl& impl, int device_id) {
  for (auto& d : impl.xi_devices) if (d.device_id == device_id) return &d;
  return nullptr;
}

static volatile bool g_xi2_error = false;
static int xi2_ignore_error(Display*, XErrorEvent*) {
  g_xi2_error = true;
  return 0;
}

static void xi2_debug(const char* msg) {
  if (std::getenv("HOUND_SCROLL_DEBUG")) {
    std::fprintf(stderr, "[hound-xi2] %s\n", msg);
    std::fflush(stderr);
  }
}

void xi2_init(SdlPlatform::Impl& impl) {
  // Only meaningful on real X11. Avoid breaking SDL_VIDEODRIVER=dummy/headless.
  const char* drv = SDL_GetCurrentVideoDriver();
  if (!drv || std::string_view(drv) != "x11") return;

  auto& api = xi2_api();
  if (!api.ok) { xi2_debug("dlopen/symbols unavailable, fallback to SDL wheel"); return; }
  impl.xi_dpy = api.XOpenDisplay(nullptr);
  if (!impl.xi_dpy) { xi2_debug("XOpenDisplay failed"); return; }

  int event = 0, error = 0;
  if (!api.XQueryExtension(impl.xi_dpy, "XInputExtension", &impl.xi_opcode, &event, &error)) {
    xi2_debug("XInputExtension missing");
    api.XCloseDisplay(impl.xi_dpy); impl.xi_dpy = nullptr; return;
  }
  int major = 2, minor = 2;
  if (api.XIQueryVersion(impl.xi_dpy, &major, &minor) != Success) {
    xi2_debug("XIQueryVersion failed");
    api.XCloseDisplay(impl.xi_dpy); impl.xi_dpy = nullptr; return;
  }
  // We need XI 2.1+ for scroll valuators (smooth scrolling).
  if (major < 2 || (major == 2 && minor < 1)) {
    xi2_debug("XI2 < 2.1, no smooth-scroll valuators");
    api.XCloseDisplay(impl.xi_dpy); impl.xi_dpy = nullptr; return;
  }

  xi2_rebuild_devices(impl);
  if (std::getenv("HOUND_SCROLL_DEBUG")) {
    std::fprintf(stderr, "[hound-xi2] XI %d.%d, scroll-devices=%zu\n", major, minor, impl.xi_devices.size());
    for (const auto& d : impl.xi_devices) {
      std::fprintf(stderr, "[hound-xi2]   device %d scroll-valuators=%zu\n", d.device_id, d.scrolls.size());
    }
    std::fflush(stderr);
  }
  // No scroll valuators exposed? Fall back to SDL wheel events.
  if (impl.xi_devices.empty()) {
    xi2_debug("no scroll valuators found, fallback to SDL wheel");
    api.XCloseDisplay(impl.xi_dpy); impl.xi_dpy = nullptr; return;
  }

  auto try_select = [&](int deviceid, bool with_hierarchy) -> bool {
    unsigned char mask[(XI_LASTEVENT + 7) / 8] = {0};
    XISetMask(mask, XI_RawMotion);
    if (with_hierarchy) XISetMask(mask, XI_HierarchyChanged);
    XIEventMask evmask;
    evmask.deviceid = deviceid;
    evmask.mask_len = sizeof(mask);
    evmask.mask = mask;
    g_xi2_error = false;
    auto* prev = api.XSetErrorHandler(xi2_ignore_error);
    api.XISelectEvents(impl.xi_dpy, api.XDefaultRootWindow(impl.xi_dpy), &evmask, 1);
    api.XSync(impl.xi_dpy, False);
    api.XSetErrorHandler(prev);
    return !g_xi2_error;
  };

  // Try a few selection strategies (some X servers / Xlibre builds reject
  // certain device/mask combos with BadValue).
  bool selected = try_select(XIAllMasterDevices, true);
  if (!selected) selected = try_select(XIAllMasterDevices, false);
  if (!selected) selected = try_select(XIAllDevices, false);
  if (!selected) {
    xi2_debug("XISelectEvents failed (BadValue), fallback to SDL wheel");
    impl.xi_devices.clear();
    api.XCloseDisplay(impl.xi_dpy); impl.xi_dpy = nullptr; return;
  }

  xi2_debug("smooth-scroll enabled (XI2 RawMotion valuators)");
  api.XFlush(impl.xi_dpy);
}

void xi2_drain(SdlPlatform::Impl& impl) {
  auto& api = xi2_api();
  if (!impl.xi_dpy || !api.ok) return;
  while (api.XPending(impl.xi_dpy) > 0) {
    XEvent ev;
    api.XNextEvent(impl.xi_dpy, &ev);
    if (ev.xcookie.type != GenericEvent || ev.xcookie.extension != impl.xi_opcode) continue;
    if (!api.XGetEventData(impl.xi_dpy, &ev.xcookie)) continue;

    if (ev.xcookie.evtype == XI_HierarchyChanged) {
      xi2_rebuild_devices(impl);
      api.XFreeEventData(impl.xi_dpy, &ev.xcookie);
      continue;
    }

    if (ev.xcookie.evtype == XI_RawMotion) {
      auto* re = reinterpret_cast<XIRawEvent*>(ev.xcookie.data);
      auto* dev = xi2_find_device(impl, re->sourceid);
      if (!dev) dev = xi2_find_device(impl, re->deviceid);
      if (dev) {
        double* val = re->raw_values;
        double dx_units = 0.0;
        double dy_units = 0.0;
        bool has_scroll = false;
        for (int i = 0; i < re->valuators.mask_len * 8; ++i) {
          if (!XIMaskIsSet(re->valuators.mask, i)) continue;
          const double v = *val++;
          auto* sv = xi2_find_valuator(*dev, i);
          if (!sv) continue;
          has_scroll = true;
          // RawMotion valuators are RELATIVE deltas (not absolute accumulators).
          // Scroll-class valuators: v is in valuator units; increment is the
          // valuator change per one scroll "unit"/notch. Convert to notch units
          // (same unit SDL uses) so the app's px-per-notch scaling applies.
          double units = v;
          if (sv->increment != 0.0) units = v / sv->increment;
          if (sv->scroll_type == XIScrollTypeVertical) dy_units += units;
          else if (sv->scroll_type == XIScrollTypeHorizontal) dx_units += units;
        }
        if (has_scroll && (std::fabs(dx_units) > 0.0001 || std::fabs(dy_units) > 0.0001)) {
          if (std::getenv("HOUND_SCROLL_DEBUG")) {
            std::fprintf(stderr, "[hound-xi2] scroll dev=%d src=%d dx=%.4f dy=%.4f\n", re->deviceid, re->sourceid, dx_units, dy_units);
            std::fflush(stderr);
          }
          // XI2 vertical scroll valuator: positive = scroll down (matches app).
          MouseWheel mw;
          mw.x = static_cast<float>(dx_units);
          mw.y = static_cast<float>(dy_units);
          mw.mouse_x = -1;
          mw.mouse_y = -1;
          impl.pending.push_back(Event{mw});
        }
      }
      api.XFreeEventData(impl.xi_dpy, &ev.xcookie);
      continue;
    }

    api.XFreeEventData(impl.xi_dpy, &ev.xcookie);
  }
}

} // namespace
#endif

SdlPlatform::~SdlPlatform() {
  if (!impl_) {
    return;
  }
#if defined(__linux__)
  if (impl_->xi_dpy) {
    auto& api = xi2_api();
    if (api.ok && api.XCloseDisplay) api.XCloseDisplay(impl_->xi_dpy);
    impl_->xi_dpy = nullptr;
  }
#endif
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
#if defined(__linux__)
  // Prefer XI2 smooth (high-resolution) scroll on X11. No-op if unavailable.
  xi2_init(*platform.impl_);
#endif
  return platform;
}

std::optional<Event> SdlPlatform::poll_event() {
  SDL_Event e;
  while (SDL_PollEvent(&e) == 1) {
    auto translated = translate_event(e);
    if (translated.has_value()) {
      // On X11, SDL2 reports wheel as integer button 4/5 ticks (stepped). When
      // we have an XI2 smooth-scroll source, drop SDL wheel events and use the
      // fractional XI2 deltas we drain from the X connection instead.
#if defined(__linux__)
      if (impl_->xi_dpy) {
        if (std::holds_alternative<MouseWheel>(*translated)) {
          continue; // replaced by XI2 smooth scroll
        }
      }
#endif
      return translated;
    }
  }

#if defined(__linux__)
  // Drain XI2 smooth-scroll events (fractional valuators).
  xi2_drain(*impl_);
  if (!impl_->pending.empty()) {
    Event ev = impl_->pending.front();
    impl_->pending.erase(impl_->pending.begin());
    // Fill mouse position for wheel events (XI2 raw events don't carry it).
    if (auto* mw = std::get_if<MouseWheel>(&ev)) {
      if (mw->mouse_x < 0) {
        SDL_GetMouseState(&mw->mouse_x, &mw->mouse_y);
      }
    }
    return ev;
  }
#endif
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

void SdlPlatform::draw_image(const gfx::Image& image, const gfx::Rect& rect) {
  if (!image.loaded || image.rgba.empty() || rect.w <= 0 || rect.h <= 0) return;
  SDL_Texture* tex = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_RGBA8888,
                                       SDL_TEXTUREACCESS_STATIC, image.width, image.height);
  if (!tex) return;
  SDL_UpdateTexture(tex, nullptr, image.rgba.data(), image.width * 4);
  SDL_Rect r{rect.x, rect.y, rect.w, rect.h};
  SDL_RenderCopy(impl_->renderer, tex, nullptr, &r);
  SDL_DestroyTexture(tex);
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
