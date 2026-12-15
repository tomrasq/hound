#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dom/node.h"
#include "gfx/primitives.h"
#include "css/simple_css.h"

namespace hound::layout {

struct Box;

enum class BoxDisplay {
  Block,
  Inline,
  Flex,
  None,
};

// --- Inline layout (line boxes) -------------------------------------------

// A placed text run on a line: the inline box that owns the text (carrying
// style + href), the rendered text, and its horizontal position/width.
struct InlineRun {
  const Box* box = nullptr;
  std::string text;
  int x = 0;
  int width = 0;
};

// One visual line within a block box.
struct LineBox {
  int y = 0;      // top, relative to the block's content origin
  int height = 0; // line box height
  std::vector<InlineRun> runs;
};

// An input atom for inline flow: text styled by `box`, or a forced <br> break.
struct FlowSegment {
  const Box* box = nullptr;
  std::string text;
  bool is_break = false;
};

// Font/style measurement provided by the render layer so layout stays
// font-agnostic. `width` measures text with `box`'s font; `line_height` returns
// the line height for `box`'s font (honoring its CSS line-height).
struct InlineMetrics {
  std::function<int(const Box& box, std::string_view text)> width;
  std::function<int(const Box& box)> line_height;
};

// Flow inline segments into line boxes: word-wrap at `block.content_box.w`,
// apply `block.text_align`, honor <br> breaks. Pure layout, no painting.
std::vector<LineBox> flow_inline(const Box& block,
                                 const std::vector<FlowSegment>& segments,
                                 const InlineMetrics& metrics);

struct Box {
  BoxDisplay display = BoxDisplay::Block;
  std::string tag;   // source element tag name (lowercase), empty for anonymous text boxes
  std::string text;
  std::string href;
  std::optional<gfx::Color> color;
  std::optional<int> font_size_px;
  std::optional<int> font_weight;
  bool text_decoration_underline = false;
  std::optional<gfx::Color> background_color;
  css::TextAlign text_align = css::TextAlign::Left;
  std::optional<gfx::Length> line_height;
  std::string font_family;

  gfx::Length width{0.0, false, true};
  gfx::Length height{0.0, false, true};
  css::Edges margin;
  css::Edges padding;
  std::optional<gfx::Length> border_width;
  std::optional<gfx::Color> border_color;

  // Flexbox: container properties + this box's flex-grow (as an item).
  css::FlexDirection flex_direction = css::FlexDirection::Row;
  css::JustifyContent justify_content = css::JustifyContent::FlexStart;
  css::AlignItems align_items = css::AlignItems::Stretch;
  std::optional<gfx::Length> row_gap;
  std::optional<gfx::Length> column_gap;
  double flex_grow = 0.0;

  gfx::Rect content_box{};
  gfx::Rect padding_box{};
  gfx::Rect border_box{};
  gfx::Rect margin_box{};

  // For block boxes: the visual lines produced by flowing their inline content.
  std::vector<LineBox> line_boxes;

  std::vector<std::shared_ptr<Box>> children;
  Box* parent = nullptr;
};

// Sizes the box tree: resolves widths, flows each block box's inline content
// into line boxes (measured via `metrics`), stacks block children, and computes
// heights. Provided by the caller (render layer) so layout stays font-agnostic.
void size_boxes(Box& root, int containing_width, const InlineMetrics& metrics);

struct DocumentLayout {
  std::string title;
  Box root;
};

DocumentLayout build(const dom::Node& document);

} // namespace hound::layout
