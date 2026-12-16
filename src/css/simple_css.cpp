#include "css/simple_css.h"

namespace hound::css {
namespace {

const std::optional<gfx::Length>* side_length(const Edges& edges, Side side) {
  switch (side) {
    case Side::Top: return &edges.top;
    case Side::Right: return &edges.right;
    case Side::Bottom: return &edges.bottom;
    case Side::Left: return &edges.left;
  }
  return nullptr;
}

template <typename T>
const std::optional<T>* side_value(const EdgeValues<T>& edges, Side side) {
  switch (side) {
    case Side::Top: return &edges.top;
    case Side::Right: return &edges.right;
    case Side::Bottom: return &edges.bottom;
    case Side::Left: return &edges.left;
  }
  return nullptr;
}

} // namespace

// Resolved border helpers: per-side values override the uniform shorthand.

int border_width(const ComputedStyle& style, Side side, int containing_width,
                 int fallback) {
  const auto* edge = side_length(style.border_widths, side);
  const auto* len = (edge && *edge) ? edge : &style.border_width;
  if (!len || !*len || (*len)->is_auto) return fallback;
  if ((*len)->percent) return static_cast<int>(containing_width * (*len)->value / 100.0);
  return static_cast<int>((*len)->value);
}

std::optional<gfx::Color> border_color(const ComputedStyle& style, Side side) {
  const auto* edge = side_value(style.border_colors, side);
  if (edge && *edge) return *edge;
  return style.border_color;
}

BorderStyle border_style(const ComputedStyle& style, Side side) {
  const auto* edge = side_value(style.border_styles, side);
  if (edge && *edge) return **edge;
  return BorderStyle::Solid;
}

} // namespace hound::css