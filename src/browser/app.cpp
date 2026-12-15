#include "browser/app.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "gfx/primitives.h"
#include "html/parser.h"
#include "layout/document_layout.h"
#include "net/fetch.h"
#include "platform/events.h"
#include "platform/sdl_platform.h"
#include "render/document_view.h"
#include "text/bitmap_font.h"
#include "ui/top_bar.h"
#include "ui/url_bar.h"
#include "url/url.h"
#include "text/font.h"

namespace hound::browser {
namespace {

const hound::text::Font* g_font = nullptr;

std::string welcome_html() {
  return R"HTML(
<!doctype html>
<html>
  <head><title>hound</title></head>
  <body>
    <h1>hound</h1>
    <p>A lightweight, modular browser experiment.</p>
    <hr>
    <h2>What works now</h2>
    <ul>
      <li>SDL2 window + render loop</li>
      <li>Basic URL parsing (file://, about:, http(s)://)</li>
      <li>Minimal HTML parser -> DOM</li>
      <li>Basic block/text layout and painting</li>
    </ul>
    <p>Try: type a local file path or <a href="file:///tmp/test.html">file:// URL</a> and press Enter.</p>
  </body>
</html>
)HTML";
}

std::optional<std::string> read_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

struct LoadResult {
  std::string source_name;
  std::string html;
  std::string error;
  bool ok = false;
};

LoadResult load_url(const std::string& input) {
  const auto parsed = hound::url::parse(input);
  if (!parsed) {
    return {input, {}, "Invalid URL", false};
  }

  if (parsed->scheme == "about") {
    if (parsed->path == "welcome" || parsed->path == "blank") {
      return {parsed->to_string(),
              parsed->path == "blank" ? "<html><body></body></html>" : welcome_html(),
              {},
              true};
    }
    return {parsed->to_string(), {}, "Unknown about: page", false};
  }

  if (parsed->is_file()) {
    auto html = read_file(parsed->path);
    if (!html) {
      return {parsed->to_string(), {}, "Could not read file", false};
    }
    return {parsed->to_string(), std::move(*html), {}, true};
  }

  if (parsed->is_http()) {
    const auto response = hound::net::fetch(*parsed);
    if (!response.ok) {
      return {parsed->to_string(), {}, "Network error: " + response.error, false};
    }
    const std::string name = response.effective_url.empty() ? parsed->to_string() : response.effective_url;
    if (response.status >= 400) {
      return {name, {}, "HTTP " + std::to_string(response.status), false};
    }
    return {name, response.body, {}, true};
  }

  return {parsed->to_string(), {}, "Unsupported URL scheme", false};
}

AppState navigate(AppState state, std::string target) {
  const auto loaded = load_url(target);
  if (!loaded.ok) {
    state.status = "Load failed: " + loaded.error + " (" + target + ")";
    state.current_url = target;
    state.has_document = false;
    state.document = {};
    state.scroll_y = 0.0f;
    state.scroll_target_y = 0.0f;
    state.scroll_velocity = 0.0f;
    return state;
  }

  const auto dom = hound::html::parse(loaded.html);
  state.document = hound::layout::build(dom);
  state.has_document = true;
  state.current_url = loaded.source_name;
  state.url_bar = ui::set_text(std::move(state.url_bar), state.current_url);
  state.status = "Loaded: " + state.current_url;
  state.scroll_y = 0.0f;
  state.scroll_target_y = 0.0f;
  state.scroll_velocity = 0.0f;
  return state;
}

void update_scroll(AppState& state, float max_scroll) {
  if (state.scroll_target_y < 0.0f) state.scroll_target_y = 0.0f;
  if (state.scroll_target_y > max_scroll) state.scroll_target_y = max_scroll;

  const float diff = state.scroll_target_y - state.scroll_y;
  const float abs_diff = std::fabs(diff);
  if (abs_diff < 0.5f) {
    state.scroll_y = state.scroll_target_y;
    state.scroll_velocity = 0.0f;
    return;
  }

  // Linear acceleration, no ease.
  const float accel = 140.0f;     // px/frame^2 (at ~60fps)
  const float max_velocity = 90.0f; // px/frame cap
  state.scroll_velocity = std::min(state.scroll_velocity + accel, max_velocity);

  const float step = std::min(state.scroll_velocity, abs_diff);
  state.scroll_y += (diff > 0.0f) ? step : -step;
}

AppState handle_key(AppState state, const platform::KeyDown& key, platform::SdlPlatform& platform) {
  using platform::Key;

  if (key.ctrl && key.key == Key::A) {
    state.url_bar = ui::select_all(std::move(state.url_bar));
    return state;
  }

  if (key.ctrl && key.key == Key::V) {
    const auto clip = platform.clipboard_text();
    if (!clip.empty()) {
      state.url_bar = ui::insert_text(std::move(state.url_bar), clip);
    }
    return state;
  }

  switch (key.key) {
  case Key::Backspace:
    state.url_bar = ui::backspace(std::move(state.url_bar));
    return state;
  case Key::Delete:
    state.url_bar = ui::delete_forward(std::move(state.url_bar));
    return state;
  case Key::Left:
    state.url_bar = ui::move_left(std::move(state.url_bar));
    return state;
  case Key::Right:
    state.url_bar = ui::move_right(std::move(state.url_bar));
    return state;
  case Key::Home:
    state.url_bar = ui::move_home(std::move(state.url_bar));
    return state;
  case Key::End:
    state.url_bar = ui::move_end(std::move(state.url_bar));
    return state;
  case Key::Enter:
    return navigate(std::move(state), state.url_bar.text);
  case Key::Escape:
    state.running = false;
    return state;
  default:
    return state;
  }
}

AppState apply_event(AppState state, const platform::Event& event, platform::SdlPlatform& platform) {
  return std::visit(
      [&](const auto& e) -> AppState {
        using T = std::decay_t<decltype(e)>;

        if constexpr (std::is_same_v<T, platform::Quit>) {
          state.running = false;
          return state;
        } else if constexpr (std::is_same_v<T, platform::WindowResized>) {
          state.window_width = e.width;
          state.window_height = e.height;
          return state;
        } else if constexpr (std::is_same_v<T, platform::MouseButtonDown>) {
          const auto layout = ui::layout_top_bar(state.window_width, state.window_height);
          const bool in_url = gfx::contains(layout.url_box, e.x, e.y);
          state.url_bar.focused = in_url;
          if (in_url) {
            const int rel_x = e.x - layout.text_x;
            const int index = rel_x / ui::kCharAdvance;
            const std::size_t clamped = static_cast<std::size_t>(std::max(0, index));
            const std::size_t base = std::min(state.url_scroll, state.url_bar.text.size());
            state.url_bar.cursor = std::min(state.url_bar.text.size(), base + clamped);
            state.url_bar.selection_anchor = state.url_bar.cursor;
            return state;
          }

          if (gfx::contains(layout.content_area, e.x, e.y) && state.has_document) {
            const auto href = hound::render::hit_test_link(
                state.document, layout.content_area, static_cast<int>(state.scroll_y), e.x, e.y,
                g_font);
            if (!href.empty()) {
              std::string target = href;
              if (const auto base = hound::url::parse(state.current_url)) {
                if (const auto resolved = hound::url::resolve(*base, href)) {
                  target = resolved->to_string();
                }
              }
              return navigate(std::move(state), std::move(target));
            }
          }
          return state;
        } else if constexpr (std::is_same_v<T, platform::MouseWheel>) {
          const auto layout = ui::layout_top_bar(state.window_width, state.window_height);
          if (gfx::contains(layout.content_area, e.mouse_x, e.mouse_y)) {
            state.scroll_target_y += static_cast<float>(e.y) * 80.0f;
            if (state.scroll_target_y < 0.0f) {
              state.scroll_target_y = 0.0f;
            }
          }
          return state;
        } else if constexpr (std::is_same_v<T, platform::TextInput>) {
          if (state.url_bar.focused) {
            state.url_bar = ui::insert_text(std::move(state.url_bar), e.text);
          }
          return state;
        } else if constexpr (std::is_same_v<T, platform::KeyDown>) {
          if (state.url_bar.focused) {
            return handle_key(std::move(state), e, platform);
          }
          if (e.key == platform::Key::Escape) {
            state.running = false;
          }
          return state;
        }
      },
      event);
}

void render_chrome_status(platform::SdlPlatform& platform, const gfx::Rect& area, const std::string& status) {
  // Small status line at bottom of content area.
  const int y = area.y + area.h - 22;
  if (y < area.y) {
    return;
  }
  platform.fill_rect(gfx::Rect{area.x, y - 6, area.w, 28}, gfx::rgb(238, 240, 243));
  platform.fill_rect(gfx::Rect{area.x, y - 6, area.w, 1}, gfx::rgb(210, 214, 220));
  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color color) { platform.fill_rect(rect, color); };
  hound::text::draw_text(draw_rect, status, area.x + 10, y, 2, gfx::rgb(90, 95, 105));
}

void render(platform::SdlPlatform& platform, const AppState& state) {
  const auto layout = ui::layout_top_bar(state.window_width, state.window_height);
  platform.clear(gfx::rgb(250, 250, 248));

  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color color) { platform.fill_rect(rect, color); };
  auto draw_text = [&](std::string_view text, int x, int y, int scale, gfx::Color color) {
    hound::text::draw_text(draw_rect, text, x, y, scale, color);
  };

  ui::draw_top_bar(layout, state.url_bar, state.url_scroll, draw_rect, draw_text);

  if (state.has_document) {
    hound::render::paint_document(platform, layout.content_area, state.document,
                                  static_cast<int>(state.scroll_y), g_font);
  } else {
    platform.fill_rect(layout.content_area, gfx::rgb(250, 250, 248));
    hound::text::draw_text(draw_rect, "No document loaded.", layout.content_area.x + 24,
                           layout.content_area.y + 24, 2, gfx::rgb(90, 95, 105));
  }

  render_chrome_status(platform, layout.content_area, state.status);
  platform.present();
}

} // namespace

int run() {
  std::string error;
  auto platform = platform::SdlPlatform::create(
      platform::WindowConfig{"hound", 1280, 800, true}, error);
  if (!platform) {
    std::cerr << "hound: failed to initialize SDL2 platform: " << error << "\n";
    return 1;
  }

  auto font = hound::text::Font::load_default(16);
  if (font) {
    g_font = &*font;
  } else {
    std::cerr << "hound: warning: could not load system font, using bitmap fallback\n";
  }

  AppState state;
  const auto initial_size = platform->window_size();
  state.window_width = initial_size.w;
  state.window_height = initial_size.h;
  state = navigate(std::move(state), state.current_url);

  while (state.running) {
    while (auto event = platform->poll_event()) {
      // Clipboard shortcuts handled here (need platform access).
      if (const auto* key = std::get_if<platform::KeyDown>(&*event)) {
        if (state.url_bar.focused && key->ctrl && key->key == platform::Key::C) {
          const auto text = ui::selected_text(state.url_bar);
          if (!text.empty()) {
            platform->set_clipboard_text(text);
          }
          continue;
        }
        if (state.url_bar.focused && key->ctrl && key->key == platform::Key::X) {
          const auto text = ui::selected_text(state.url_bar);
          if (!text.empty()) {
            platform->set_clipboard_text(text);
            state.url_bar = ui::delete_selection(std::move(state.url_bar));
          }
          continue;
        }
        if (key->ctrl && key->key == platform::Key::V && state.url_bar.focused) {
          const auto clip = platform->clipboard_text();
          if (!clip.empty()) {
            state.url_bar = ui::insert_text(std::move(state.url_bar), clip);
          }
          continue;
        }
      }
      state = apply_event(std::move(state), *event, *platform);
    }

    const auto layout = ui::layout_top_bar(state.window_width, state.window_height);
    const int visible_chars =
        std::max(1, (layout.url_box.w - (ui::kUrlBoxInsetX * 2)) / ui::kCharAdvance);
    state.url_scroll =
        ui::url_scroll_for_cursor(state.url_bar, state.url_scroll, visible_chars);

    const int content_h = hound::render::document_height(state.document, layout.content_area.w, g_font);
    const float max_scroll = std::max(0.0f, static_cast<float>(content_h - layout.content_area.h + 40));
    update_scroll(state, max_scroll);

    render(*platform, state);
    platform->wait_event_timeout(16);
  }

  return 0;
}

} // namespace hound::browser
