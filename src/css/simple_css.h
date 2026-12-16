#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dom/node.h"
#include "gfx/primitives.h"

namespace hound::css {

struct Declaration {
  std::string property;
  std::string value;
};

// One simple (compound) selector segment, e.g. "div.foo#bar".
struct SimpleSelector {
  std::string tag;    // empty => matches any tag
  std::string id;
  std::string class_;
  bool universal = false;  // explicit `*` selector
};

// A full selector, possibly descendant-separated (e.g. "div p", ".foo .bar").
// parts[0] is the outermost ancestor, parts.back() is the node itself.
struct Selector {
  std::vector<SimpleSelector> parts;
  int specificity_a = 0; // # IDs
  int specificity_b = 0; // .classes / attributes
  int specificity_c = 0; // elements
};

struct Rule {
  Selector selector;
  int order = 0; // document order, used to break specificity ties
  std::vector<Declaration> declarations;
};

enum class TextAlign {
  Left,
  Center,
  Right,
};

// CSS `display` values. Grid/inline-block/flex are parsed; layout handling for
// flex/inline-block matures in later milestones.
enum class Display {
  Block,
  Inline,
  InlineBlock,
  Flex,
  Grid,
  None,
};

// Flexbox properties (Phase 3 subset: no wrap, no reverse, no shrink/basis).
enum class FlexDirection { Row, Column };
enum class JustifyContent { FlexStart, Center, FlexEnd, SpaceBetween, SpaceAround };
enum class AlignItems { Stretch, FlexStart, Center, FlexEnd };

// CSS float values. Phase 3 subset: left|right only.
enum class Float { None, Left, Right };

enum class Side { Top, Right, Bottom, Left };
enum class BorderStyle { None, Solid, Dashed, Dotted, Double };
enum class ListStyleType { None, Disc, Circle, Square, Decimal };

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

  // Flexbox (container properties + per-item flex-grow).
  FlexDirection flex_direction = FlexDirection::Row;
  JustifyContent justify_content = JustifyContent::FlexStart;
  AlignItems align_items = AlignItems::Stretch;
  std::optional<gfx::Length> row_gap;
  std::optional<gfx::Length> column_gap;
  double flex_grow = 0.0;

  Float float_ = Float::None;
};

std::vector<Declaration> parse_declarations(std::string_view input);
std::vector<Rule> parse_stylesheet(std::string_view input);
std::optional<gfx::Color> parse_color(std::string_view value);
std::optional<int> parse_px(std::string_view value);
std::optional<int> parse_font_weight(std::string_view value);
std::optional<gfx::Length> parse_length(std::string_view value);
Edges parse_edge_lengths(std::string_view value);
std::optional<TextAlign> parse_text_align(std::string_view value);
std::optional<gfx::Length> parse_line_height(std::string_view value);
std::string parse_font_family(std::string_view value);
std::optional<Display> parse_display(std::string_view value);
std::optional<FlexDirection> parse_flex_direction(std::string_view value);
std::optional<JustifyContent> parse_justify_content(std::string_view value);
std::optional<AlignItems> parse_align_items(std::string_view value);
std::optional<double> parse_number(std::string_view value);
std::optional<Float> parse_float(std::string_view value);
std::optional<BorderStyle> parse_border_style(std::string_view value);
std::optional<ListStyleType> parse_list_style_type(std::string_view value);

// Resolved border helpers: per-side values override the uniform shorthand.
int border_width(const ComputedStyle& style, Side side, int containing_width,
                 int fallback = 0);
std::optional<gfx::Color> border_color(const ComputedStyle& style, Side side);
BorderStyle border_style(const ComputedStyle& style, Side side);

// Selector matching (supports descendant combinators).
bool selector_matches(const Selector& sel, const dom::Node& node);

// Pre-indexed stylesheet for fast cascade. Real pages often have thousands of
// rules; indexing by the rightmost compound selector avoids scanning every rule
// for every element.
class StyleIndex {
 public:
  explicit StyleIndex(const std::vector<Rule>& rules);

  // Cascade: author rules by specificity + document order, then inline styles
  // (highest priority), then inherit unset inheritable properties from parent.
  ComputedStyle compute(const dom::Node& node,
                        const ComputedStyle* parent = nullptr) const;

 private:
  const std::vector<Rule>* rules_;
  std::unordered_map<std::string, std::vector<std::size_t>> by_tag_;
  std::unordered_map<std::string, std::vector<std::size_t>> by_id_;
  std::unordered_map<std::string, std::vector<std::size_t>> by_class_;
  std::vector<std::size_t> universal_;
};

// Convenience wrapper for one-off use. Prefer constructing a StyleIndex when
// styling many nodes (as the layout pass does).
ComputedStyle compute_style(const dom::Node& node,
                            const std::vector<Rule>& rules,
                            const ComputedStyle* parent = nullptr);

} // namespace hound::css
