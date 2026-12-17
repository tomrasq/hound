#pragma once

#include "../types/values.h"

#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <unordered_map>
#include <functional>
#include <optional>

namespace hound::dom {
struct Node;
} // forward declare

namespace hound::css::resolver {

// --- Computed Style (output of resolver) ------------------------------------

struct ComputedStyle {
    // Display & Box
    Display display = Display::Inline;
    BoxSizing box_sizing = BoxSizing::ContentBox;
    
    // Dimensions
    Length width = Length::auto_();
    Length height = Length::auto_();
    Length min_width = Length::px(0);
    Length min_height = Length::px(0);
    Length max_width = Length::none();
    Length max_height = Length::none();
    
    // Spacing
    Length margin[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};
    Length padding[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};
    Length border_width[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};
    BorderStyle border_style[4] = {BorderStyle::None, BorderStyle::None, BorderStyle::None, BorderStyle::None};
    Color border_color[4] = {Color::rgb(0,0,0), Color::rgb(0,0,0), Color::rgb(0,0,0), Color::rgb(0,0,0)};
    
    // Flexbox
    FlexDirection flex_direction = FlexDirection::Row;
    FlexWrap flex_wrap = FlexWrap::NoWrap;
    JustifyContent justify_content = JustifyContent::FlexStart;
    AlignItems align_items = AlignItems::Stretch;
    AlignContent align_content = AlignContent::Stretch;
    float flex_grow = 0;
    float flex_shrink = 1;
    Length flex_basis = Length::auto_();
    AlignSelf align_self = AlignSelf::Auto;
    int order = 0;
    Length row_gap = Length::px(0);
    Length column_gap = Length::px(0);
    
    // Positioning
    Position position = Position::Static;
    Length inset[4] = {Length::auto_(), Length::auto_(), Length::auto_(), Length::auto_()};
    float z_index = 0;
    Float float_ = Float::None;
    Clear clear = Clear::None;
    
    // Overflow
    Overflow overflow_x = Overflow::Visible;
    Overflow overflow_y = Overflow::Visible;
    
    // Text & Font
    Color color = Color::rgb(0,0,0);
    std::string font_family;
    Length font_size = Length::px(16);
    FontWeight font_weight = FontWeight::Normal;
    FontStyle font_style = FontStyle::Normal;
    FontStretch font_stretch = FontStretch::Normal;
    Length line_height = Length::normal();
    TextAlign text_align = TextAlign::Left;
    TextDecorationLine text_decoration_line = TextDecorationLine::None;
    TextDecorationStyle text_decoration_style = TextDecorationStyle::Solid;
    Color text_decoration_color = Color::rgb(0,0,0);
    TextTransform text_transform = TextTransform::None;
    WhiteSpace white_space = WhiteSpace::Normal;
    WordBreak word_break = WordBreak::Normal;
    OverflowWrap overflow_wrap = OverflowWrap::Normal;
    WritingMode writing_mode = WritingMode::HorizontalTb;
    Direction direction = Direction::Ltr;
    
    // Background
    std::optional<Color> background_color;
    std::optional<std::string> background_image;
    BackgroundRepeat background_repeat = BackgroundRepeat::Repeat;
    // background_position, size, attachment, origin, clip
    
    // List
    ListStyleType list_style_type = ListStyleType::Disc;
    std::optional<std::string> list_style_image;
    ListStylePosition list_style_position = ListStylePosition::Outside;
    
    // Table
    BorderCollapse border_collapse = BorderCollapse::Separate;
    TableLayout table_layout = TableLayout::Auto;
    CaptionSide caption_side = CaptionSide::Top;
    EmptyCells empty_cells = EmptyCells::Show;
    
    // UI
    Cursor cursor = Cursor::Auto;
    Resize resize = Resize::None;
    UserSelect user_select = UserSelect::Auto;
    
    // Generated content
    std::optional<std::string> content;  // for ::before/::after
    
    // Replaced
    ObjectFit object_fit = ObjectFit::Fill;
    
    // Visibility
    Visibility visibility = Visibility::Visible;
    
    // Inheritance tracking (for debugging)
    bool is_inherited = false;
};

// --- Styled DOM Node --------------------------------------------------------

struct StyledNode {
    hound::dom::Node* dom_node = nullptr;
    ComputedStyle style;
    std::vector<std::unique_ptr<StyledNode>> children;
    std::string pseudo_type;  // empty, "before", "after", "marker"
};

struct StyledDom {
    std::unique_ptr<StyledNode> root;
    std::string base_url;
    float root_font_size = 16.0f;
};

// --- Resolver Configuration -------------------------------------------------

struct ResolverConfig {
    std::string ua_stylesheet;           // User-agent stylesheet
    std::string user_stylesheet;         // User stylesheet (optional)
    float root_font_size = 16.0f;        // For rem units
    std::string default_font_family = "sans-serif";
    float device_pixel_ratio = 1.0f;     // For viewport units
    int viewport_width = 1280;           // For vw/vh
    int viewport_height = 800;
};

// --- Style Resolver ---------------------------------------------------------

class StyleResolver {
public:
    explicit StyleResolver(const ResolverConfig& config = {});
    
    // Main entry point
    StyledDom resolve(hound::dom::Node* dom_root, 
                      const std::vector<hound::css::Stylesheet>& author_sheets,
                      std::string_view base_url = "");
    
    // Add UA stylesheet
    void set_ua_stylesheet(const hound::css::Stylesheet& sheet);
    
    // Computed style access (for layout)
    const ComputedStyle& get_computed_style(const StyledNode& node) const { return node.style; }
    
    // Resolve length to pixels (for layout)
    float resolve_length(const Length& len, float containing_width, float font_size) const;
    
    // Resolve color
    Color resolve_color(const std::string& color_str) const;

private:
    ResolverConfig config_;
    hound::css::Stylesheet ua_sheet_;
    
    // Cascade
    struct MatchedRule {
        const hound::css::Rule* rule;
        const hound::css::Selector* selector;
        int specificity;
        int origin;   // 0=UA, 1=user, 2=author
        int order;    // global source order (tie-break)
        bool important;
    };
    
    // Rules bucketed by their rightmost selector component so per-node
    // matching only inspects plausible candidates (the legacy engine needed
    // the same trick to keep large sites like GitHub from stalling).
    struct RuleEntry {
        const hound::css::Rule* rule;
        const hound::css::Selector* selector;
        int origin;
        int order;    // global source order across UA + author sheets
    };
    struct RuleIndex {
        std::unordered_map<std::string, std::vector<RuleEntry>> by_tag;
        std::unordered_map<std::string, std::vector<RuleEntry>> by_id;
        std::unordered_map<std::string, std::vector<RuleEntry>> by_class;
        std::vector<RuleEntry> universal;   // rightmost '*'
        std::vector<RuleEntry> always;      // attribute/pseudo rightmost: test all
    };
    RuleIndex build_rule_index(const std::vector<hound::css::Stylesheet>& sheets) const;
    
    // Selector matching (right-to-left, combinator-aware)
    bool match_selector(const hound::css::Selector& sel, hound::dom::Node* node) const;
    bool match_selector_from(const std::vector<hound::css::SelectorComponent>& comps,
                             std::size_t idx, hound::dom::Node* node) const;
    bool match_simple_selector(const hound::css::SelectorComponent& comp, hound::dom::Node* node) const;
    
    // Cascade resolution
    std::vector<MatchedRule> collect_matched_rules(hound::dom::Node* node,
                                                    const RuleIndex& index) const;
    void apply_declarations(ComputedStyle& style, const std::vector<MatchedRule>& matched,
                            const ComputedStyle* parent_style, bool is_root) const;
    
    // Value coercion helpers (typed CssValue -> Length/edges/keywords)
    static std::optional<Length> parse_length_token(std::string_view tok);
    static std::optional<Length> as_length(const hound::css::CssValue& value);
    static bool as_edge_list(const hound::css::CssValue& value, Length out[4]);
    bool try_color_token(std::string_view tok, Color& out) const;
    
    // Inheritance: seed inheritable properties from the parent before the
    // cascade runs, so non-inherited properties never leak parent -> child.
    void seed_inheritable(ComputedStyle& child, const ComputedStyle& parent) const;
    
    // Property handlers
    void apply_property(ComputedStyle& style, const std::string& property, 
                        const hound::css::CssValue& value, bool important,
                        const ComputedStyle* parent_style, bool is_root) const;
    
    // Initial values
    ComputedStyle initial_style() const;
    
    // Font size resolution
    float resolve_font_size(const Length& len, float parent_font_size) const;
    
    // URL resolution
    std::string resolve_url(std::string_view base, std::string_view ref) const;
    
    // Recursive node resolution
    std::unique_ptr<StyledNode> resolve_node(hound::dom::Node* dom_node,
                                              StyledNode* parent_styled,
                                              const ComputedStyle& parent_style,
                                              const RuleIndex& index,
                                              std::string_view base_url,
                                              std::string_view pseudo_type);
};

} // namespace hound::css::resolver