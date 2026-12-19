#include "browser/app.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cxxabi.h>
#include <execinfo.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>

// Hard cap on any single heap allocation. A corrupt page, huge attribute, or
// runaway string build should fail with a catchable std::bad_alloc rather than
// exhausting memory and crashing. 512MB is far above any legitimate single
// allocation in hound (largest is a decoded 4096x4096 RGBA image = 64MB).
static constexpr std::size_t kMaxSingleAlloc = 512ULL * 1024 * 1024;

void* operator new(std::size_t size) {
  if (size > kMaxSingleAlloc) throw std::bad_alloc();
  void* p = std::malloc(size);
  if (!p) throw std::bad_alloc();
  return p;
}

void* operator new[](std::size_t size) {
  if (size > kMaxSingleAlloc) throw std::bad_alloc();
  void* p = std::malloc(size);
  if (!p) throw std::bad_alloc();
  return p;
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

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

// Temporary diagnostic: print a backtrace when std::terminate is called
// (e.g. uncaught std::bad_alloc) so we can locate the crashing allocation.
void print_backtrace() {
  void* buffer[64];
  const int n = backtrace(buffer, 64);
  char** symbols = backtrace_symbols(buffer, n);
  std::cerr << "\n=== hound: terminate() backtrace ===\n";
  for (int i = 1; i < n; ++i) {  // skip print_backtrace itself
    // Demangle C++ symbol if possible.
    char* sym = symbols ? symbols[i] : nullptr;
    if (sym) {
      // Find the '(' mangled name start.
      char* begin = nullptr;
      for (char* p = sym; *p; ++p) {
        if (*p == '(') { begin = p + 1; break; }
      }
      if (begin) {
        char* end = begin;
        for (; *end && *end != '+' && *end != ')'; ++end) {}
        if (*end == '+') { *end = '\0'; }
        int status = 0;
        char* demangled = abi::__cxa_demangle(begin, nullptr, nullptr, &status);
        if (demangled && status == 0) {
          std::cerr << "  " << demangled << "\n";
          free(demangled);
        } else {
          std::cerr << "  " << begin << "\n";
        }
      } else {
        std::cerr << "  " << sym << "\n";
      }
    }
  }
  std::cerr << "=== end backtrace ===\n\n";
  free(symbols);
}

void install_terminate_handler() {
  std::set_terminate([]() {
    std::cerr << "hound: std::terminate called (likely uncaught std::bad_alloc)\n";
    print_backtrace();
    std::abort();
  });
}

hound::render::FontContext g_fonts;
std::shared_ptr<const hound::text::Font> g_ui_font;

// Sizes the document's box tree, measuring inline text with the same font
// pipeline used for painting so box geometry and paint stay consistent.
void size_document(hound::layout::DocumentLayout& doc, int viewport_width,
                   int viewport_height) {
  const int containing_width = viewport_width - 2 * hound::render::kContentPadding;
  hound::layout::InlineMetrics metrics;
  metrics.width = [](const hound::layout::Box& box, std::string_view text) -> int {
    return hound::render::measure_inline_width(g_fonts, box, text);
  };
  metrics.line_height = [](const hound::layout::Box& box) -> int {
    return hound::render::measure_inline_line_height(g_fonts, box);
  };
  metrics.ascent = [](const hound::layout::Box& box) -> int {
    return hound::render::measure_inline_ascent(g_fonts, box);
  };
  hound::layout::layout_boxes(doc.root, containing_width, metrics,
                              viewport_width, viewport_height);
}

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
    <p>Feature demo pages:</p>
    <ul>
      <li><a href="file:///home/tomrasq/dev/hound/tests/test_pages/text.html">Text</a> — inline/block text, sizing, margin, padding, proportions</li>
      <li><a href="file:///home/tomrasq/dev/hound/tests/test_pages/box_model.html">Box model</a> — sizing, margin, padding, position, z-index</li>
      <li><a href="file:///home/tomrasq/dev/hound/tests/test_pages/flex.html">Flexbox</a> — flex-wrap, direction, justify, align, grow/shrink/basis, order</li>
      <li><a href="file:///home/tomrasq/dev/hound/tests/test_pages/position.html">Position</a> — relative, absolute, fixed, z-index stacking</li>
      <li><a href="file:///home/tomrasq/dev/hound/tests/test_pages/float.html">Float</a> — text wrap-around floated boxes</li>
    </ul>
  </body>
</html>
)HTML";
}

// Upper bound on a single file read so a huge local resource can't exhaust
// memory (~10MB matches the network fetch cap).
constexpr std::size_t kMaxReadFileBytes = 10 * 1024 * 1024;

std::optional<std::string> read_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::nullopt;
  }
  file.seekg(0, std::ios::end);
  const auto file_size = static_cast<std::size_t>(file.tellg());
  file.seekg(0, std::ios::beg);
  if (file_size > kMaxReadFileBytes) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

bool starts_with(std::string_view value, std::string_view prefix) {
  return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

bool looks_like_host_or_url_input(std::string_view input) {
  if (input.empty()) return false;
  for (char c : input) {
    if (std::isspace(static_cast<unsigned char>(c))) return false;
  }
  if (starts_with(input, "localhost") || starts_with(input, "localhost:")) return true;
  if (input.find("://") != std::string_view::npos) return true;
  return input.find('.') != std::string_view::npos;
}

std::string normalize_user_input(std::string_view input) {
  std::string trimmed(input);
  // trim spaces
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.erase(trimmed.begin());
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
  if (trimmed.empty()) return trimmed;

  if (const auto parsed = hound::url::parse(trimmed)) {
    if (parsed->scheme == "http" || parsed->scheme == "https" || parsed->scheme == "file" || parsed->scheme == "about") {
      return parsed->to_string();
    }
  }

  const bool looks_like_path = starts_with(trimmed, "/") || starts_with(trimmed, "./") ||
                               starts_with(trimmed, "../") || starts_with(trimmed, "~") ||
                               trimmed.find('\\') != std::string::npos;
  if (looks_like_path) {
    // Convert to file:// URL for consistency.
    if (starts_with(trimmed, "/")) return "file://" + trimmed;
    return trimmed;
  }

  const bool has_slash = trimmed.find('/') != std::string::npos;
  if (has_slash && !looks_like_host_or_url_input(trimmed)) {
    return trimmed;
  }

  if (looks_like_host_or_url_input(trimmed)) {
    if (trimmed.find("://") == std::string::npos) {
      return "https://" + trimmed;
    }
    return trimmed;
  }

  return trimmed;
}

struct LoadResult {
  std::string source_name;
  std::string html;
  std::string error;
  bool ok = false;
};

LoadResult load_url(const std::string& input) {
  const std::string normalized = normalize_user_input(input);
  auto parsed = hound::url::parse(normalized);
  if (!parsed) {
    // Try as plain local path.
    if (!normalized.empty() && (starts_with(normalized, "/") || starts_with(normalized, "./") ||
                                starts_with(normalized, "../") || starts_with(normalized, "~"))) {
      auto html = read_file(normalized);
      if (!html) return {normalized, {}, "Could not read file", false};
      return {normalized, std::move(*html), {}, true};
    }
    return {input, {}, "Invalid URL", false};
  }

  if (parsed->scheme.empty()) {
    auto html = read_file(parsed->path);
    if (!html) {
      return {normalized, {}, "Could not read file", false};
    }
    return {normalized, std::move(*html), {}, true};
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

std::string lower_ascii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

// Cap on attribute lengths when scanning <link> tags, so a corrupt or
// malicious DOM can't make us allocate gigabytes for a single attribute copy.
constexpr std::size_t kMaxLinkAttrLength = 64 * 1024;

// Collect external stylesheet URLs from <link rel="stylesheet" href="...">.
// Skip disabled, non-screen and alternate theme sheets; fetching every colour
// variant on sites like GitHub wastes seconds and makes the last variant win.
void collect_stylesheet_refs(const hound::dom::Node& node,
                             std::vector<std::string>& refs) {
  if (node.type == hound::dom::NodeType::Element && node.name == "link") {
    const auto* rel = hound::dom::find_attr(node, "rel");
    const auto* href = hound::dom::find_attr(node, "href");
    const auto* media = hound::dom::find_attr(node, "media");
    const auto* theme = hound::dom::find_attr(node, "data-color-theme");
    bool skip = false;
    if (media) {
      std::string_view media_view = *media;
      if (media_view.size() > kMaxLinkAttrLength) {
        media_view = media_view.substr(0, kMaxLinkAttrLength);
      }
      std::string m(media_view);
      std::transform(m.begin(), m.end(), m.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (m.find("print") != std::string::npos || m.find("speech") != std::string::npos) skip = true;
    }
    if (theme && *theme != "light") skip = true;
    if (hound::dom::find_attr(node, "disabled")) skip = true;

    if (!skip && rel && href) {
      std::string_view rel_view = *rel;
      if (rel_view.size() > kMaxLinkAttrLength) {
        rel_view = rel_view.substr(0, kMaxLinkAttrLength);
      }
      std::string r(rel_view);
      std::transform(r.begin(), r.end(), r.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

      std::string_view href_view = *href;
      if (href_view.size() > kMaxLinkAttrLength) {
        href_view = href_view.substr(0, kMaxLinkAttrLength);
      }
      std::string h = lower_ascii(href_view);
      // hound uses a light theme; alternate dark/contrast sheets would
      // override the active one and cost extra network time.
      if (h.find("dark") != std::string::npos || h.find("high_contrast") != std::string::npos) skip = true;
      if (!skip && r.find("stylesheet") != std::string::npos && !href_view.empty())
        refs.push_back(std::string(href_view));
    }
  }
  for (const auto& child : node.children) collect_stylesheet_refs(*child, refs);
}

// Fetch external stylesheets referenced by <link rel=stylesheet>. Failures are
// silently ignored: the document still renders with whatever CSS it has.
std::vector<std::string> load_external_css(const hound::dom::Node& dom,
                                            const std::string& base_url) {
  std::vector<std::string> refs;
  collect_stylesheet_refs(dom, refs);
  std::vector<std::string> css_list;
  std::unordered_set<std::string> seen;
  constexpr std::size_t kMaxStylesheets = 16;
  constexpr std::size_t kMaxCssBytes = 6 * 1024 * 1024;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  std::size_t total_bytes = 0;
  auto base = hound::url::parse(base_url);
  for (const auto& ref : refs) {
    if (std::chrono::steady_clock::now() >= deadline) break;
    if (css_list.size() >= kMaxStylesheets || total_bytes >= kMaxCssBytes) break;
    std::optional<hound::url::Url> url;
    if (base) url = hound::url::resolve(*base, ref);
    else url = hound::url::parse(ref);
    if (!url) continue;
    const std::string key = url->to_string();
    if (!seen.insert(key).second) continue;
    std::optional<std::string> text;
    if (url->is_http()) {
      auto response = hound::net::fetch(*url, 3000);
      if (response.ok && response.status < 400) text = std::move(response.body);
    } else if (url->is_file()) {
      text = read_file(url->path);
    }
    if (text) {
      total_bytes += text->size();
      css_list.push_back(std::move(*text));
    }
  }
  return css_list;
}

AppState navigate(AppState state, std::string target, bool push_history = true) {
  if (push_history && !state.current_url.empty()) {
    state.history_back.push_back(state.current_url);
    state.history_forward.clear();
  }

  const auto loaded = load_url(target);
  if (!loaded.ok) {
    state.status = "Load failed: " + loaded.error + " (" + target + ")";
    state.current_url = target;
    state.has_document = false;
    state.document = {};
    state.scroll_y = 0.0f;
    state.scroll_x = 0.0f;
    return state;
  }

  const auto dom = hound::html::parse(loaded.html);
  auto external_css = load_external_css(dom, loaded.source_name);
  state.document = hound::layout::build(dom, external_css, state.window_width,
                                        state.window_height, loaded.source_name);
  size_document(state.document, state.window_width, state.window_height);
  state.has_document = true;
  state.current_url = loaded.source_name;
  state.url_bar = ui::set_text(std::move(state.url_bar), state.current_url);
  state.status = "Loaded: " + state.current_url;
  state.scroll_y = 0.0f;
  state.scroll_x = 0.0f;
  return state;
}

// Keep scroll position inside the document bounds. (Scrolling is applied
// directly on wheel events; no target/animation.)
void clamp_scroll(AppState& state, float max_scroll_y, float max_scroll_x) {
  state.scroll_y = std::clamp(state.scroll_y, 0.0f, max_scroll_y);
  state.scroll_x = std::clamp(state.scroll_x, 0.0f, max_scroll_x);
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
  case Key::Enter: {
    std::string target = state.url_bar.text;
    // Auto-prefix https:// for domain-like input.
    if (!target.empty()) {
      const auto parsed = hound::url::parse(target);
      const bool has_scheme = parsed.has_value() &&
                              (parsed->scheme == "http" || parsed->scheme == "https" || parsed->scheme == "file");
      const bool is_about = target.rfind("about:", 0) == 0;
      const bool looks_like_path = starts_with(target, "/") || starts_with(target, "./") ||
                                   starts_with(target, "../") || starts_with(target, "~") ||
                                   target.find('\\') != std::string_view::npos;
      const bool has_slash = target.find('/') != std::string::npos;
      if (!has_scheme && !is_about && !looks_like_path && !(has_slash && !looks_like_host_or_url_input(target))) {
        if (looks_like_host_or_url_input(target)) {
          target = "https://" + target;
          state.url_bar = ui::set_text(state.url_bar, target);
        }
      }
    }
    return navigate(std::move(state), std::move(target));
  }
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
          if (state.has_document) {
            size_document(state.document, e.width, e.height);
          }
          return state;
        } else if constexpr (std::is_same_v<T, platform::MouseButtonDown>) {
          const auto layout = ui::layout_top_bar(state.window_width, state.window_height, g_ui_font.get());
          const bool in_url = gfx::contains(layout.url_box, e.x, e.y);
          state.url_bar.focused = in_url;
          state.url_dragging = false;
          if (in_url) {
            const int rel_x = e.x - layout.text_x;
            const int adv = ui::url_char_advance(g_ui_font.get());
            const int index = adv > 0 ? rel_x / adv : 0;
            const std::size_t clamped = static_cast<std::size_t>(std::max(0, index));
            const std::size_t base = std::min(state.url_scroll, state.url_bar.text.size());
            state.url_bar.cursor = std::min(state.url_bar.text.size(), base + clamped);
            state.url_bar.selection_anchor = state.url_bar.cursor;
            state.url_dragging = true;
            return state;
          }

          if (gfx::contains(layout.back_button, e.x, e.y) && !state.history_back.empty()) {
            const std::string target = state.history_back.back();
            state.history_back.pop_back();
            state.history_forward.push_back(state.current_url);
            return navigate(std::move(state), target, false);
          }
          if (gfx::contains(layout.forward_button, e.x, e.y) && !state.history_forward.empty()) {
            const std::string target = state.history_forward.back();
            state.history_forward.pop_back();
            state.history_back.push_back(state.current_url);
            return navigate(std::move(state), target, false);
          }

          if (gfx::contains(layout.content_area, e.x, e.y) && state.has_document) {
            const auto href = hound::render::hit_test_link(
                state.document, layout.content_area, static_cast<int>(state.scroll_y),
                static_cast<int>(state.scroll_x), e.x, e.y, g_fonts);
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
        } else if constexpr (std::is_same_v<T, platform::MouseButtonUp>) {
          state.url_dragging = false;
          return state;
        } else if constexpr (std::is_same_v<T, platform::MouseMotion>) {
          if (state.url_dragging && e.left_down && state.url_bar.focused) {
            const auto layout = ui::layout_top_bar(state.window_width, state.window_height, g_ui_font.get());
            const int rel_x = e.x - layout.text_x;
            const int adv = ui::url_char_advance(g_ui_font.get());
            const int index = adv > 0 ? rel_x / adv : 0;
            const std::size_t clamped = static_cast<std::size_t>(std::max(0, index));
            const std::size_t base = std::min(state.url_scroll, state.url_bar.text.size());
            state.url_bar.cursor = std::min(state.url_bar.text.size(), base + clamped);
          } else if (!e.left_down) {
            state.url_dragging = false;
          }
          return state;
        } else if constexpr (std::is_same_v<T, platform::MouseWheel>) {
          const auto layout = ui::layout_top_bar(state.window_width, state.window_height, g_ui_font.get());
          if (gfx::contains(layout.content_area, e.mouse_x, e.mouse_y)) {
            // Direct, immediate scroll (no animation, no momentum, no easing).
            // Distance is proportional to the wheel delta with a small
            // quadratic term so faster flicks travel farther (acceleration),
            // while a slow single notch stays precise.
            constexpr float kBase = 36.0f;   // px per wheel unit
            constexpr float kAccel = 8.0f;   // extra px per unit^2 (accel)
            const auto scroll_delta = [&](float d, float& scroll) {
              const float ad = std::fabs(d);
              if (ad > 1e-4f) {
                scroll += d * (kBase + kAccel * ad);
              }
            };
            scroll_delta(e.y, state.scroll_y);
            scroll_delta(e.x, state.scroll_x);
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

void render_chrome_status(platform::SdlPlatform& platform, const gfx::Rect& area,
                          const std::string& status, const hound::render::FontContext& fonts) {
  // Small status line at bottom of content area.
  const int y = area.y + area.h - 22;
  if (y < area.y) {
    return;
  }
  platform.fill_rect(gfx::Rect{area.x, y - 6, area.w, 28}, gfx::rgb(238, 240, 243));
  platform.fill_rect(gfx::Rect{area.x, y - 6, area.w, 1}, gfx::rgb(210, 214, 220));
  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color color) { platform.fill_rect(rect, color); };
  const text::Font* status_font = fonts.for_family("monospace");
  if (status_font) {
    const int tw = status_font->measure(status);
    const int x = area.x + area.w - tw - 8;
    status_font->draw(draw_rect, status, x, y, gfx::rgb(90, 95, 105));
  } else {
    hound::text::draw_text(draw_rect, status, area.x + area.w - 100, y, 2, gfx::rgb(90, 95, 105));
  }
}

void render(platform::SdlPlatform& platform, const AppState& state) {
  const auto layout = ui::layout_top_bar(state.window_width, state.window_height, g_ui_font.get());
  platform.clear(gfx::rgb(250, 250, 248));

  auto draw_rect = [&](const gfx::Rect& rect, gfx::Color color) { platform.fill_rect(rect, color); };
  auto draw_text = [&](std::string_view text, int x, int y, int scale, gfx::Color color) {
    hound::text::draw_text(draw_rect, text, x, y, scale, color);
  };

  ui::draw_top_bar(layout, state.url_bar, state.url_scroll,
                   !state.history_back.empty(), !state.history_forward.empty(),
                   g_ui_font.get(), draw_rect, draw_text);

  platform.set_clip(layout.content_area);
  if (state.has_document) {
    hound::render::paint_document(platform, layout.content_area, state.document,
                                  static_cast<int>(state.scroll_y), static_cast<int>(state.scroll_x), g_fonts);
  } else {
    platform.fill_rect(layout.content_area, gfx::rgb(250, 250, 248));
    hound::text::draw_text(draw_rect, "No document loaded.", layout.content_area.x + 24,
                           layout.content_area.y + 24, 2, gfx::rgb(90, 95, 105));
  }

  render_chrome_status(platform, layout.content_area, state.status, g_fonts);
  platform.clear_clip();
  platform.present();
}

} // namespace

int run() {
  install_terminate_handler();
  std::string error;
  auto platform = platform::SdlPlatform::create(
      platform::WindowConfig{"hound", 1280, 800, true}, error);
  if (!platform) {
    std::cerr << "hound: failed to initialize SDL2 platform: " << error << "\n";
    return 1;
  }

  // Fonts are loaded on demand by g_fonts.for_family() and cached by
  // (family, pixel_size). Load UI font at a fixed size up front so the URL
  // bar has something immediate; page text loads per-size as needed.
  g_ui_font = hound::text::Font::load_family("monospace", 400, 13);
  if (!g_ui_font) {
    std::cerr << "hound: warning: could not load system font, using bitmap fallback\n";
  }

  AppState state;
  // Small development hook: lets smoke tests open a local fixture without
  // changing the normal startup page.
  if (const char* initial_url = std::getenv("HOUND_INITIAL_URL");
      initial_url && *initial_url) {
    state.current_url = initial_url;
  }
  const auto initial_size = platform->window_size();
  state.window_width = initial_size.w;
  state.window_height = initial_size.h;
  state = navigate(std::move(state), state.current_url, false);

  while (state.running) {
    try {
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

    const auto layout = ui::layout_top_bar(state.window_width, state.window_height, g_ui_font.get());
    const int url_adv = ui::url_char_advance(g_ui_font.get());
    const int visible_chars =
        std::max(1, (layout.url_box.w - (ui::kUrlBoxInsetX * 2)) / std::max(1, url_adv));
    state.url_scroll =
        ui::url_scroll_for_cursor(state.url_bar, state.url_scroll, visible_chars);

    const int content_h = hound::render::document_height(state.document, layout.content_area.w, g_fonts);
    const int content_w = hound::render::document_width(state.document);
    const float max_scroll_y = std::max(0.0f, static_cast<float>(content_h - layout.content_area.h + 40));
    const float max_scroll_x = std::max(0.0f, static_cast<float>(content_w - layout.content_area.w));
    clamp_scroll(state, max_scroll_y, max_scroll_x);

    render(*platform, state);
    } catch (const std::bad_alloc& e) {
      std::cerr << "hound: caught std::bad_alloc in event loop (url=" << state.current_url
                << ", what=" << e.what() << ")\n";
      print_backtrace();
      state.running = false;
      continue;
    }
    platform->wait_event_timeout(16);
  }

  return 0;
}

} // namespace hound::browser
