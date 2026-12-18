#pragma once

// Transitional layout style DTO + border resolution helpers.
//
// The parsing/cascade/matching engine that used to live here is retired in
// favor of src/css_engine (strict tokenizer, parser, resolver — see
// docs/HORIZON.md phase A.2). What remains is the neutral style snapshot
// consumed by layout and paint (layout::Box::style), populated by the
// bridge in layout/document_layout.cpp.
//
// CSS value/selector types (Display, TextAlign, BorderStyle, Float,
// ListStyleType, FlexDirection, ...) now come from
// css_engine/types/values.h in the same hound::css namespace; the enums
// formerly duplicated here are no longer redefined.

#include <optional>
#include <string>

#include "css_engine/types/values.h"
#include "gfx/primitives.h"

namespace hound::css {

enum class Side { Top, Right, Bottom, Left };

// One value per side (unset => not specified).
template <typename T>
struct EdgeValues {
  std::optional<T> top;
  std::optional<T> right;
  std::optional<T> bottom;
  std::optional<T> left;

  bool operator==(const EdgeValues&) const = default;
};

using Edges = EdgeValues<gfx::Length>;

struct ComputedStyle {
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  std::optional<int> font_weight;   // 400 normal / 700 bold
  bool text_decoration_underline = false;
  bool text_decoration_line_through = false;
  bool text_decoration_explicit = false;  // an author declaration was applied
  std::optional<gfx::Color> background_color;
  TextAlign text_align = TextAlign::Left;
  std::optional<gfx::Length> line_height; // nullopt => font default ("normal")
  std::string font_family; // e.g. "sans-serif", "serif", "monospace"

  gfx::Length width{0.0, false, true};
  gfx::Length height{0.0, false, true};
  Edges margin;
  Edges padding;
  std::optional<gfx::Length> border_width;       // uniform shorthand fallback
  std::optional<gfx::Color> border_color;        // uniform shorthand fallback
  Edges border_widths;
  EdgeValues<gfx::Color> border_colors;
  EdgeValues<BorderStyle> border_styles;
  std::optional<ListStyleType> list_style_type; // inherits
  std::optional<Display> display; // nullopt => use the tag-name default
  BoxSizing box_sizing = BoxSizing::ContentBox;

  // Positioning. inset order: top, right, bottom, left (is_auto => unset).
  Position position = Position::Static;
  gfx::Length inset[4]{{0.0, false, true}, {0.0, false, true},
                       {0.0, false, true}, {0.0, false, true}};
  int z_index = 0; // 0 = auto/tree order; negative paints first, positive last

  // Flexbox (container properties + per-item flex-grow).
  FlexDirection flex_direction = FlexDirection::Row;
  FlexWrap flex_wrap = FlexWrap::NoWrap;
  JustifyContent justify_content = JustifyContent::FlexStart;
  AlignItems align_items = AlignItems::Stretch;
  std::optional<gfx::Length> row_gap;
  std::optional<gfx::Length> column_gap;
  double flex_grow = 0.0;
  double flex_shrink = 1.0;
  gfx::Length flex_basis{0.0, false, true};  // is_auto => use content width
  AlignSelf align_self = AlignSelf::Auto;
  int order = 0;

  Float float_ = Float::None;

  // Overflow: Visible = no clipping (default), Hidden/Clip/Scroll/Auto clip
  // contents to the padding box. Scroll/Auto additionally allow scrolling.
  Overflow overflow_x = Overflow::Visible;
  Overflow overflow_y = Overflow::Visible;
};

// Resolved border helpers: per-side values override the uniform shorthand.
int border_width(const ComputedStyle& style, Side side, int containing_width,
                 int fallback = 0);
std::optional<gfx::Color> border_color(const ComputedStyle& style, Side side);
BorderStyle border_style(const ComputedStyle& style, Side side);

} // namespace hound::css