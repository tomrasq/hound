#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

#include "gfx/primitives.h"
#include "text/font.h"
#include "ui/url_bar.h"

namespace hound::ui {

struct TopBarLayout {
  gfx::Rect bar;
  gfx::Rect back_button;
  gfx::Rect forward_button;
  gfx::Rect url_box;
  gfx::Rect content_area;
  int text_x = 0;
  int text_y = 0;
};

inline constexpr int kTopBarHeight = 44;
inline constexpr int kTopBarPadding = 8;
inline constexpr int kUrlBoxInsetX = 10;
inline constexpr int kUrlBoxInsetY = 7;
inline constexpr int kTextScale = 2;
inline constexpr int kCharAdvance = 6 * kTextScale; // 5px glyph + 1px spacing

inline int url_char_advance(const hound::text::Font* font) {
  if (font) {
    const int w = font->measure("M");
    return w > 0 ? w : kCharAdvance;
  }
  return kCharAdvance;
}

inline int url_text_height(const hound::text::Font* font) {
  if (font) {
    return font->line_height();
  }
  return 7 * kTextScale;
}

inline std::size_t url_scroll_for_cursor(const UrlBarState& url,
                                         std::size_t current_scroll,
                                         int visible_chars) {
  if (visible_chars <= 1) {
    return url.cursor;
  }
  std::size_t scroll = std::min(current_scroll, url.text.size());
  if (url.cursor < scroll) {
    scroll = url.cursor;
  }
  const std::size_t window = static_cast<std::size_t>(visible_chars - 1);
  if (url.cursor > scroll + window) {
    scroll = url.cursor - window;
  }
  return scroll;
}

inline TopBarLayout layout_top_bar(int window_width, int window_height,
                                   const hound::text::Font* url_font = nullptr) {
  TopBarLayout layout;
  layout.bar = gfx::Rect{0, 0, window_width, kTopBarHeight};

  const int gap = 8;
  const int btn_size = 28;
  const int btn_y = (kTopBarHeight - btn_size) / 2;
  layout.back_button = gfx::Rect{gap, btn_y, btn_size, btn_size};
  layout.forward_button = gfx::Rect{layout.back_button.x + btn_size + gap, btn_y, btn_size, btn_size};

  const int box_x = layout.forward_button.x + btn_size + gap;
  const int box_w = std::max(100, window_width - box_x - gap);
  layout.url_box = gfx::Rect{box_x, kUrlBoxInsetY, box_w, kTopBarHeight - (kUrlBoxInsetY * 2)};

  layout.text_x = layout.url_box.x + kUrlBoxInsetX;
  layout.text_y = layout.url_box.y + ((layout.url_box.h - url_text_height(url_font)) / 2);

  layout.content_area = gfx::Rect{0, kTopBarHeight, window_width, std::max(0, window_height - kTopBarHeight)};
  return layout;
}

template <typename DrawRect>
void draw_nav_arrow(const gfx::Rect& btn, bool right, bool enabled, DrawRect&& draw_rect) {
  const auto color = enabled ? gfx::rgb(55, 58, 64) : gfx::rgb(170, 174, 180);
  const int cx = btn.x + btn.w / 2;
  const int cy = btn.y + btn.h / 2;
  const int half = 6;
  const int thickness = 2;
  // Draw a thick chevron using horizontal segments.
  for (int i = 0; i <= half; ++i) {
    const int x = right ? (cx - 3 + i) : (cx + 3 - i);
    // upper arm
    draw_rect(gfx::Rect{x, cy - i - (thickness / 2), thickness, thickness}, color);
    // lower arm
    draw_rect(gfx::Rect{x, cy + i - (thickness / 2), thickness, thickness}, color);
  }
}

template <typename DrawRect, typename DrawText>
void draw_top_bar(const TopBarLayout& layout,
                  const UrlBarState& url,
                  std::size_t scroll,
                  bool can_back,
                  bool can_forward,
                  const hound::text::Font* url_font,
                  DrawRect&& draw_rect,
                  DrawText&& draw_text) {
  const auto bar_bg = gfx::rgb(239, 239, 239);
  const auto box_bg = url.focused ? gfx::rgb(255, 255, 255) : gfx::rgb(240, 240, 240);
  const auto box_border = gfx::rgb(190, 194, 200);
  const auto text_color = gfx::rgb(30, 32, 36);
  const auto cursor_color = gfx::rgb(40, 40, 40);

  draw_rect(layout.bar, bar_bg);

  // Nav buttons
  draw_nav_arrow(layout.back_button, true, can_back, draw_rect);
  draw_nav_arrow(layout.forward_button, false, can_forward, draw_rect);

  draw_rect(layout.url_box, box_border);

  // Inner box to create a 1px border.
  const gfx::Rect inner{
      layout.url_box.x + 1,
      layout.url_box.y + 1,
      layout.url_box.w - 2,
      layout.url_box.h - 2,
  };
  draw_rect(inner, box_bg);

  // Selection highlight
  if (url.focused && has_selection(url)) {
    const std::size_t sel_start = selection_start(url);
    const std::size_t sel_end = selection_end(url);
    const std::size_t vis_start = sel_start > scroll ? (sel_start - scroll) : 0;
    const std::size_t vis_end = sel_end > scroll ? (sel_end - scroll) : 0;
    if (vis_end > vis_start) {
      const int adv = url_char_advance(url_font);
      const int sx = layout.text_x + static_cast<int>(vis_start) * adv;
      const int ex = layout.text_x + static_cast<int>(vis_end) * adv;
      draw_rect(gfx::Rect{sx, layout.text_y - 1, std::max(0, ex - sx),
                          url_text_height(url_font)}, gfx::rgb(190, 215, 255));
    }
  }

  // URL text (scrolled)
  const std::string visible = url.text.size() > scroll ? url.text.substr(scroll) : std::string{};
  if (url_font) {
    url_font->draw(draw_rect, visible, layout.text_x, layout.text_y, text_color);
  } else {
    draw_text(visible, layout.text_x, layout.text_y, kTextScale, text_color);
  }

  // Cursor
  if (url.focused) {
    const std::size_t cursor_in_view = url.cursor > scroll ? (url.cursor - scroll) : 0;
    const int adv = url_char_advance(url_font);
    const std::string prefix = cursor_in_view > 0 ? visible.substr(0, cursor_in_view) : std::string{};
    const int cursor_x = layout.text_x + (url_font ? url_font->measure(prefix) : static_cast<int>(cursor_in_view) * adv);
    const int cursor_h = url_text_height(url_font);
    const int cursor_w = url_font ? 1 : 2;
    draw_rect(gfx::Rect{cursor_x, layout.text_y - 1, cursor_w, cursor_h}, cursor_color);
  }

  // Bottom separator
  draw_rect(gfx::Rect{layout.bar.x, layout.bar.y + layout.bar.h - 1, layout.bar.w, 1},
            gfx::rgb(210, 214, 220));
}

} // namespace hound::ui
