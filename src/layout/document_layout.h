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

namespace hound::gfx {
struct Image;
}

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
  int y = 0;      // top offset within the line box (for baseline alignment)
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
  std::function<int(const Box& box)> ascent; // baseline from line top, for mixed-font alignment
};

// Flow inline segments into line boxes: word-wrap at `block.content_box.w`,
// apply `block.text_align`, honor <br> breaks. Pure layout, no painting.
// `floats` lists floated boxes (border_box in content-box coordinates) that
// lines must wrap around: left floats reduce width from the left, right
// floats from the right.
std::vector<LineBox> flow_inline(const Box& block,
                                 const std::vector<FlowSegment>& segments,
                                 const InlineMetrics& metrics,
                                 const std::vector<gfx::Rect>& left_floats = {},
                                 const std::vector<gfx::Rect>& right_floats = {});

// A box carries two distinct concerns, set in separate passes:
//   * style fields (ComputedStyle)  — set by the style pass (build_boxes)
//   * geometry fields (content_box, etc.) and line_boxes — set by the layout pass (layout_boxes)
struct Box {
  BoxDisplay display = BoxDisplay::Block;   // resolved concrete display (pass 1)
  std::string tag;                          // source element tag name, empty for text boxes
  std::string text;                         // text content for anonymous inline boxes
  std::string href;                         // link target for <a> boxes
  std::shared_ptr<hound::gfx::Image> image; // decoded image for replaced elements (e.g. )
  css::ComputedStyle style;                 // all computed style values (pass 1)

  gfx::Rect content_box{};                  // geometry (pass 2)
  gfx::Rect padding_box{};
  gfx::Rect border_box{};
  gfx::Rect margin_box{};

  // For block boxes: the visual lines produced by flowing inline content (pass 2).
  std::vector<LineBox> line_boxes;

  std::vector<std::shared_ptr<Box>> children;
  Box* parent = nullptr;
};

// Layout pass: given a styled box tree (built by build_boxes), resolves widths,
// flows each block box's inline content into line boxes (measured via `metrics`),
// stacks block children, and computes all geometry. Provided by the caller
// (render layer) so layout stays font-agnostic.
// `viewport_width`/`viewport_height` are the real window dimensions, used for
// `position: fixed` containing blocks. When negative (default), tests work as before.
void layout_boxes(Box& root, int containing_width, const InlineMetrics& metrics,
                  int viewport_width = -1, int viewport_height = -1);

struct DocumentLayout {
  std::string title;
  Box root;
};

DocumentLayout build(const dom::Node& document,
                     const std::vector<std::string>& extra_css = {},
                     int viewport_width = 1280,
                     int viewport_height = 800,
                     std::string base_url = {});

} // namespace hound::layout
