#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

#include "gfx/primitives.h"
#include "ui/url_bar.h"

namespace hound::ui {

struct TopBarLayout {
  gfx::Rect bar;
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

inline TopBarLayout layout_top_bar(int window_width, int window_height) {
  TopBarLayout layout;
  layout.bar = gfx::Rect{0, 0, window_width, kTopBarHeight};

  const int label_width = 4 * kCharAdvance; // "URL:"
  const int box_x = kTopBarPadding + label_width + kTopBarPadding;
  const int box_w = std::max(100, window_width - box_x - kTopBarPadding);
  layout.url_box = gfx::Rect{box_x, kUrlBoxInsetY, box_w, kTopBarHeight - (kUrlBoxInsetY * 2)};

  layout.text_x = layout.url_box.x + kUrlBoxInsetX;
  layout.text_y = layout.url_box.y + ((layout.url_box.h - (7 * kTextScale)) / 2);

  layout.content_area = gfx::Rect{0, kTopBarHeight, window_width, std::max(0, window_height - kTopBarHeight)};
  return layout;
}

template <typename DrawRect, typename DrawText>
void draw_top_bar(const TopBarLayout& layout,
                  const UrlBarState& url,
                  std::size_t scroll,
                  DrawRect&& draw_rect,
                  DrawText&& draw_text) {
  const auto bar_bg = gfx::rgb(242, 243, 245);
  const auto box_bg = gfx::rgb(255, 255, 255);
  const auto box_border = url.focused ? gfx::rgb(70, 130, 220) : gfx::rgb(190, 194, 200);
  const auto text_color = gfx::rgb(30, 32, 36);
  const auto cursor_color = gfx::rgb(40, 40, 40);
  const auto label_color = gfx::rgb(90, 95, 105);

  draw_rect(layout.bar, bar_bg);
  draw_rect(layout.url_box, box_border);

  // Inner box to create a 1px border.
  const gfx::Rect inner{
      layout.url_box.x + 1,
      layout.url_box.y + 1,
      layout.url_box.w - 2,
      layout.url_box.h - 2,
  };
  draw_rect(inner, box_bg);

  // Label
  draw_text("URL:", layout.bar.x + kTopBarPadding, layout.text_y, 2, label_color);

  // Selection highlight
  if (url.focused && has_selection(url)) {
    const std::size_t sel_start = selection_start(url);
    const std::size_t sel_end = selection_end(url);
    const std::size_t vis_start = sel_start > scroll ? (sel_start - scroll) : 0;
    const std::size_t vis_end = sel_end > scroll ? (sel_end - scroll) : 0;
    if (vis_end > vis_start) {
      const int sx = layout.text_x + static_cast<int>(vis_start) * kCharAdvance;
      const int ex = layout.text_x + static_cast<int>(vis_end) * kCharAdvance;
      draw_rect(gfx::Rect{sx, layout.text_y - 2, std::max(0, ex - sx), 18}, gfx::rgb(190, 215, 255));
    }
  }

  // URL text (scrolled)
  const std::string visible = url.text.size() > scroll ? url.text.substr(scroll) : std::string{};
  draw_text(visible, layout.text_x, layout.text_y, 2, text_color);

  // Cursor
  if (url.focused) {
    const std::size_t cursor_in_view = url.cursor > scroll ? (url.cursor - scroll) : 0;
    const int cursor_x = layout.text_x + static_cast<int>(cursor_in_view) * (6 * 2);
    const gfx::Rect cursor{cursor_x, layout.text_y - 2, 2, 18};
    draw_rect(cursor, cursor_color);
  }

  // Bottom separator
  draw_rect(gfx::Rect{layout.bar.x, layout.bar.y + layout.bar.h - 1, layout.bar.w, 1},
            gfx::rgb(210, 214, 220));
}

} // namespace hound::ui
