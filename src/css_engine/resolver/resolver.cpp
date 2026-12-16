#include "resolver.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

#include "../../dom/node.h"
#include "../parser/parser.h"

namespace hound::css::resolver {

StyleResolver::StyleResolver(const ResolverConfig& config) : config_(config) {
    // Parse default UA stylesheet
    if (!config_.ua_stylesheet.empty()) {
        parser::Parser ua_parser(config_.ua_stylesheet, "ua://");
        auto ua_result = ua_parser.parse();
        ua_sheet_ = std::move(ua_result.stylesheet);
    } else {
        // Minimal built-in UA stylesheet
        const char* default_ua = R"CSS(
            html { display: block; }
            body { display: block; margin: 8px; }
            div, p, h1, h2, h3, h4, h5, h6, ul, ol, li, header, footer, nav, main, section, article, aside { display: block; }
            span, a, strong, em, b, i, u, small, code { display: inline; }
            img { display: inline; }
            br { display: inline; content: "\A"; white-space: pre; }
            hr { display: block; border: 1px inset; margin: 8px auto; }
            table { display: table; border-collapse: separate; }
            tr { display: table-row; }
            td, th { display: table-cell; padding: 1px; }
            th { font-weight: bold; text-align: center; }
            caption { display: table-caption; }
            input, button, select, textarea { display: inline-block; }
            pre { display: block; white-space: pre; font-family: monospace; }
            blockquote { display: block; margin: 1em 40px; }
            * { box-sizing: content-box; }
        )CSS";
        parser::Parser ua_parser(default_ua, "ua://builtin");
        auto ua_result = ua_parser.parse();
        ua_sheet_ = std::move(ua_result.stylesheet);
    }
}

void StyleResolver::set_ua_stylesheet(const hound::css::Stylesheet& sheet) {
    ua_sheet_ = sheet;
}

StyledDom StyleResolver::resolve(hound::dom::Node* dom_root,
                                  const std::vector<hound::css::Stylesheet>& author_sheets,
                                  std::string_view base_url) {
    StyledDom result;
    result.base_url = std::string(base_url);
    result.root_font_size = config_.root_font_size;
    
    if (!dom_root) return result;
    
    // Initial style (for root)
    ComputedStyle initial = initial_style();
    initial.font_size = Length::px(config_.root_font_size);
    initial.font_family = config_.default_font_family;
    
    // Build styled tree
    result.root = resolve_node(dom_root, nullptr, initial, author_sheets, base_url, "");
    
    return result;
}

std::unique_ptr<StyledNode> StyleResolver::resolve_node(hound::dom::Node* dom_node,
                                                         StyledNode* parent_styled,
                                                         const ComputedStyle& parent_style,
                                                         const std::vector<hound::css::Stylesheet>& author_sheets,
                                                         std::string_view base_url,
                                                         std::string_view pseudo_type) {
    auto styled = std::make_unique<StyledNode>();
    styled->dom_node = dom_node;
    styled->pseudo_type = std::string(pseudo_type);
    
    if (dom_node->type == hound::dom::NodeType::Text) {
        // Text nodes inherit style
        styled->style = parent_style;
        styled->style.is_inherited = true;
        return styled;
    }
    
    if (dom_node->type == hound::dom::NodeType::Document) {
        styled->style = initial_style();
        styled->style.font_size = Length::px(config_.root_font_size);
        styled->style.font_family = config_.default_font_family;
    } else {
        // Element: cascade styles
        styled->style = parent_style;
        styled->style.is_inherited = true;
        
        // Collect matched rules
        auto matched = collect_matched_rules(dom_node, author_sheets);
        
        // Apply cascade
        apply_declarations(styled->style, matched, &parent_style, dom_node->name == "html");
    }
    
    // Resolve inline style attribute
    if (dom_node->type == hound::dom::NodeType::Element) {
        for (const auto& attr : dom_node->attributes) {
            if (attr.first == "style") {
                parser::Parser inline_parser(attr.second, "inline://");
                auto inline_result = inline_parser.parse();
                for (const auto& rule : inline_result.stylesheet.rules) {
                    for (const auto& decl : rule.declarations) {
                        apply_property(styled->style, decl.property, decl.value, decl.important, &parent_style, false);
                    }
                }
                break;
            }
        }
    }
    
    // Inherit from parent (for inheritable properties not set by cascade)
    inherit_properties(styled->style, parent_style);
    
    // Resolve font-size (needs parent for em/rem)
    if (styled->style.font_size.unit == LengthUnit::Em) {
        float parent_fs = resolve_length(parent_style.font_size, 0, config_.root_font_size);
        styled->style.font_size = Length::px(styled->style.font_size.value * parent_fs);
    } else if (styled->style.font_size.unit == LengthUnit::Rem) {
        styled->style.font_size = Length::px(styled->style.font_size.value * config_.root_font_size);
    }
    
    // Resolve line-height
    if (styled->style.line_height.unit == LengthUnit::Normal) {
        // Normal = ~1.2 * font-size
        float fs = resolve_length(styled->style.font_size, 0, config_.root_font_size);
        styled->style.line_height = Length::px(fs * 1.2f);
    } else if (styled->style.line_height.unit == LengthUnit::Em) {
        float fs = resolve_length(styled->style.font_size, 0, config_.root_font_size);
        styled->style.line_height = Length::px(styled->style.line_height.value * fs);
    } else if (styled->style.line_height.unit == LengthUnit::Rem) {
        styled->style.line_height = Length::px(styled->style.line_height.value * config_.root_font_size);
    }
    
    // Process children
    for (const auto& child : dom_node->children) {
        auto styled_child = resolve_node(child.get(), styled.get(), styled->style, author_sheets, base_url, "");
        if (styled_child) {
            styled->children.push_back(std::move(styled_child));
        }
    }
    
    // Generate ::before and ::after pseudo-elements if content is set
    if (styled->style.content.has_value()) {
        // ::before
        if (styled->style.content.value().find("before") != std::string::npos) {
            auto before = std::make_unique<StyledNode>();
            before->dom_node = dom_node;
            before->pseudo_type = "before";
            before->style = styled->style;
            before->style.display = Display::Inline;
            styled->children.insert(styled->children.begin(), std::move(before));
        }
        // ::after
        if (styled->style.content.value().find("after") != std::string::npos) {
            auto after = std::make_unique<StyledNode>();
            after->dom_node = dom_node;
            after->pseudo_type = "after";
            after->style = styled->style;
            after->style.display = Display::Inline;
            styled->children.push_back(std::move(after));
        }
    }
    
    return styled;
}

std::vector<StyleResolver::MatchedRule> StyleResolver::collect_matched_rules(
    hound::dom::Node* node, const std::vector<hound::css::Stylesheet>& author_sheets) const {
    
    std::vector<MatchedRule> matched;
    
    // UA rules (origin 0)
    for (const auto& rule : ua_sheet_.rules) {
        for (const auto& sel : rule.selectors) {
            if (match_selector(sel, node)) {
                matched.push_back({&rule, sel.specificity, 0, false});
            }
        }
    }
    
    // User stylesheet (origin 1) - not implemented yet
    
    // Author rules (origin 2)
    for (const auto& sheet : author_sheets) {
        for (const auto& rule : sheet.rules) {
            for (const auto& sel : rule.selectors) {
                if (match_selector(sel, node)) {
                    matched.push_back({&rule, sel.specificity, 2, false});
                }
            }
        }
    }
    
    // Sort by origin, then specificity, then order (stable)
    std::stable_sort(matched.begin(), matched.end(), [](const MatchedRule& a, const MatchedRule& b) {
        if (a.origin != b.origin) return a.origin < b.origin;
        if (a.specificity != b.specificity) return a.specificity < b.specificity;
        return false;  // preserve source order
    });
    
    return matched;
}

bool StyleResolver::match_selector(const hound::css::Selector& sel, hound::dom::Node* node) const {
    // Simplified: match rightmost simple selector against node
    // Real implementation would do full tree matching
    if (sel.components.empty()) return false;
    
    const auto& rightmost = sel.components.back();
    return match_simple_selector(rightmost, node);
}

bool StyleResolver::match_simple_selector(const hound::css::SelectorComponent& comp, hound::dom::Node* node) const {
    if (!node || node->type != hound::dom::NodeType::Element) return false;
    
    switch (comp.type) {
        case hound::css::SelectorComponent::Type::Universal:
            return true;
        case hound::css::SelectorComponent::Type::Tag:
            return node->name == comp.value;
        case hound::css::SelectorComponent::Type::Class: {
            for (const auto& attr : node->attributes) {
                if (attr.first == "class") {
                    std::istringstream iss(attr.second);
                    std::string cls;
                    while (iss >> cls) {
                        if (cls == comp.value) return true;
                    }
                }
            }
            return false;
        }
        case hound::css::SelectorComponent::Type::Id: {
            for (const auto& attr : node->attributes) {
                if (attr.first == "id" && attr.second == comp.value) return true;
            }
            return false;
        }
        case hound::css::SelectorComponent::Type::Attribute: {
            for (const auto& attr : node->attributes) {
                if (attr.first == comp.value) {
                    if (comp.attr_operator.empty()) return true;
                    if (comp.attr_operator == "=") return attr.second == comp.attr_value;
                    if (comp.attr_operator == "~=") {
                        std::istringstream iss(attr.second);
                        std::string token;
                        while (iss >> token) if (token == comp.attr_value) return true;
                        return false;
                    }
                    if (comp.attr_operator == "^=") return attr.second.rfind(comp.attr_value, 0) == 0;
                    if (comp.attr_operator == "$=") {
                        if (attr.second.size() < comp.attr_value.size()) return false;
                        return attr.second.substr(attr.second.size() - comp.attr_value.size()) == comp.attr_value;
                    }
                    if (comp.attr_operator == "*=") return attr.second.find(comp.attr_value) != std::string::npos;
                    if (comp.attr_operator == "|=") {
                        return attr.second == comp.attr_value || 
                               attr.second.rfind(comp.attr_value + "-", 0) == 0;
                    }
                }
            }
            return false;
        }
        case hound::css::SelectorComponent::Type::PseudoClass:
            // :first-child, :last-child, :nth-child, :not(), etc.
            // Simplified - not fully implemented
            return false;
        case hound::css::SelectorComponent::Type::PseudoElement:
            return false;  // handled separately
    }
    return false;
}

void StyleResolver::apply_declarations(ComputedStyle& style, const std::vector<MatchedRule>& matched,
                                        const ComputedStyle* parent_style, bool is_root) const {
    for (const auto& mr : matched) {
        for (const auto& decl : mr.rule->declarations) {
            apply_property(style, decl.property, decl.value, decl.important || mr.important, parent_style, is_root);
        }
    }
}

void StyleResolver::apply_property(ComputedStyle& style, const std::string& property,
                                    const hound::css::CssValue& value, bool important,
                                    const ComputedStyle* parent_style, bool is_root) const {
    // Property name normalization (kebab-case already from parser)
    std::string prop = property;
    
    // Display
    if (prop == "display") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "block") style.display = Display::Block;
            else if (v == "inline") style.display = Display::Inline;
            else if (v == "flex") style.display = Display::Flex;
            else if (v == "inline-flex") style.display = Display::InlineFlex;
            else if (v == "grid") style.display = Display::Grid;
            else if (v == "inline-grid") style.display = Display::InlineGrid;
            else if (v == "none") style.display = Display::None;
            else if (v == "table") style.display = Display::Table;
            else if (v == "table-row") style.display = Display::TableRow;
            else if (v == "table-cell") style.display = Display::TableCell;
            else if (v == "list-item") style.display = Display::ListItem;
            else if (v == "flow-root") style.display = Display::FlowRoot;
            else if (v == "contents") style.display = Display::Contents;
        }
    }
    // Box sizing
    else if (prop == "box-sizing") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "border-box") style.box_sizing = BoxSizing::BorderBox;
        }
    }
    // Width/height
    else if (prop == "width") {
        if (std::holds_alternative<Length>(value)) style.width = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") style.width = Length::auto_();
            else if (v == "fit-content") style.width = Length::auto_();  // simplified
        }
    }
    else if (prop == "height") {
        if (std::holds_alternative<Length>(value)) style.height = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") style.height = Length::auto_();
        }
    }
    else if (prop == "min-width") {
        if (std::holds_alternative<Length>(value)) style.min_width = std::get<Length>(value);
    }
    else if (prop == "min-height") {
        if (std::holds_alternative<Length>(value)) style.min_height = std::get<Length>(value);
    }
    else if (prop == "max-width") {
        if (std::holds_alternative<Length>(value)) style.max_width = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "none") style.max_width = Length::none();
        }
    }
    else if (prop == "max-height") {
        if (std::holds_alternative<Length>(value)) style.max_height = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "none") style.max_height = Length::none();
        }
    }
    // Margin
    else if (prop == "margin" || prop == "margin-top" || prop == "margin-right" || 
             prop == "margin-bottom" || prop == "margin-left") {
        int idx = (prop == "margin") ? -1 : (prop == "margin-top") ? 0 : (prop == "margin-right") ? 1 : (prop == "margin-bottom") ? 2 : 3;
        if (std::holds_alternative<Length>(value)) {
            Length len = std::get<Length>(value);
            if (idx == -1) {
                for (int i = 0; i < 4; ++i) style.margin[i] = len;
            } else {
                style.margin[idx] = len;
            }
        } else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") {
                Length len = Length::auto_();
                if (idx == -1) for (int i = 0; i < 4; ++i) style.margin[i] = len;
                else style.margin[idx] = len;
            }
        }
    }
    // Padding
    else if (prop == "padding" || prop == "padding-top" || prop == "padding-right" || 
             prop == "padding-bottom" || prop == "padding-left") {
        int idx = (prop == "padding") ? -1 : (prop == "padding-top") ? 0 : (prop == "padding-right") ? 1 : (prop == "padding-bottom") ? 2 : 3;
        if (std::holds_alternative<Length>(value)) {
            Length len = std::get<Length>(value);
            if (idx == -1) for (int i = 0; i < 4; ++i) style.padding[i] = len;
            else style.padding[idx] = len;
        }
    }
    // Border
    else if (prop == "border-width" || prop == "border-top-width" || prop == "border-right-width" || 
             prop == "border-bottom-width" || prop == "border-left-width") {
        int idx = (prop == "border-width") ? -1 : (prop == "border-top-width") ? 0 : (prop == "border-right-width") ? 1 : (prop == "border-bottom-width") ? 2 : 3;
        if (std::holds_alternative<Length>(value)) {
            Length len = std::get<Length>(value);
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_width[i] = len;
            else style.border_width[idx] = len;
        } else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            Length len;
            if (v == "thin") len = Length::px(1);
            else if (v == "medium") len = Length::px(3);
            else if (v == "thick") len = Length::px(5);
            else len = Length::px(0);
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_width[i] = len;
            else style.border_width[idx] = len;
        }
    }
    else if (prop == "border-style" || prop == "border-top-style" || prop == "border-right-style" || 
             prop == "border-bottom-style" || prop == "border-left-style") {
        int idx = (prop == "border-style") ? -1 : (prop == "border-top-style") ? 0 : (prop == "border-right-style") ? 1 : (prop == "border-bottom-style") ? 2 : 3;
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            BorderStyle bs = BorderStyle::None;
            if (v == "solid") bs = BorderStyle::Solid;
            else if (v == "dashed") bs = BorderStyle::Dashed;
            else if (v == "dotted") bs = BorderStyle::Dotted;
            else if (v == "double") bs = BorderStyle::Double;
            else if (v == "groove") bs = BorderStyle::Groove;
            else if (v == "ridge") bs = BorderStyle::Ridge;
            else if (v == "inset") bs = BorderStyle::Inset;
            else if (v == "outset") bs = BorderStyle::Outset;
            else if (v == "hidden") bs = BorderStyle::Hidden;
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_style[i] = bs;
            else style.border_style[idx] = bs;
        }
    }
    else if (prop == "border-color" || prop == "border-top-color" || prop == "border-right-color" || 
             prop == "border-bottom-color" || prop == "border-left-color") {
        int idx = (prop == "border-color") ? -1 : (prop == "border-top-color") ? 0 : (prop == "border-right-color") ? 1 : (prop == "border-bottom-color") ? 2 : 3;
        if (std::holds_alternative<std::string>(value)) {
            Color c = resolve_color(std::get<std::string>(value));
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_color[i] = c;
            else style.border_color[idx] = c;
        } else if (std::holds_alternative<Color>(value)) {
            Color c = std::get<Color>(value);
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_color[i] = c;
            else style.border_color[idx] = c;
        }
    }
    // Flexbox
    else if (prop == "flex-direction") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "row") style.flex_direction = FlexDirection::Row;
            else if (v == "row-reverse") style.flex_direction = FlexDirection::RowReverse;
            else if (v == "column") style.flex_direction = FlexDirection::Column;
            else if (v == "column-reverse") style.flex_direction = FlexDirection::ColumnReverse;
        }
    }
    else if (prop == "flex-wrap") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "wrap") style.flex_wrap = FlexWrap::Wrap;
            else if (v == "wrap-reverse") style.flex_wrap = FlexWrap::WrapReverse;
        }
    }
    else if (prop == "justify-content") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "flex-start") style.justify_content = JustifyContent::FlexStart;
            else if (v == "flex-end") style.justify_content = JustifyContent::FlexEnd;
            else if (v == "center") style.justify_content = JustifyContent::Center;
            else if (v == "space-between") style.justify_content = JustifyContent::SpaceBetween;
            else if (v == "space-around") style.justify_content = JustifyContent::SpaceAround;
            else if (v == "space-evenly") style.justify_content = JustifyContent::SpaceEvenly;
        }
    }
    else if (prop == "align-items") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "flex-start") style.align_items = AlignItems::FlexStart;
            else if (v == "flex-end") style.align_items = AlignItems::FlexEnd;
            else if (v == "center") style.align_items = AlignItems::Center;
            else if (v == "baseline") style.align_items = AlignItems::Baseline;
            else if (v == "stretch") style.align_items = AlignItems::Stretch;
        }
    }
    else if (prop == "flex-grow") {
        if (std::holds_alternative<float>(value)) style.flex_grow = std::get<float>(value);
    }
    else if (prop == "flex-shrink") {
        if (std::holds_alternative<float>(value)) style.flex_shrink = std::get<float>(value);
    }
    else if (prop == "flex-basis") {
        if (std::holds_alternative<Length>(value)) style.flex_basis = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") style.flex_basis = Length::auto_();
        }
    }
    // Position
    else if (prop == "position") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "static") style.position = Position::Static;
            else if (v == "relative") style.position = Position::Relative;
            else if (v == "absolute") style.position = Position::Absolute;
            else if (v == "fixed") style.position = Position::Fixed;
            else if (v == "sticky") style.position = Position::Sticky;
        }
    }
    else if (prop == "top" || prop == "right" || prop == "bottom" || prop == "left") {
        int idx = (prop == "top") ? 0 : (prop == "right") ? 1 : (prop == "bottom") ? 2 : 3;
        if (std::holds_alternative<Length>(value)) style.inset[idx] = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") style.inset[idx] = Length::auto_();
        }
    }
    else if (prop == "z-index") {
        if (std::holds_alternative<float>(value)) style.z_index = std::get<float>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v != "auto") style.z_index = std::stof(v);
        }
    }
    else if (prop == "float") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "left") style.float_ = Float::Left;
            else if (v == "right") style.float_ = Float::Right;
        }
    }
    else if (prop == "clear") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "left") style.clear = Clear::Left;
            else if (v == "right") style.clear = Clear::Right;
            else if (v == "both") style.clear = Clear::Both;
        }
    }
    // Color
    else if (prop == "color") {
        if (std::holds_alternative<std::string>(value)) style.color = resolve_color(std::get<std::string>(value));
        else if (std::holds_alternative<Color>(value)) style.color = std::get<Color>(value);
    }
    // Font
    else if (prop == "font-family") {
        if (std::holds_alternative<std::string>(value)) style.font_family = std::get<std::string>(value);
    }
    else if (prop == "font-size") {
        if (std::holds_alternative<Length>(value)) style.font_size = std::get<Length>(value);
        else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "xx-small") style.font_size = Length::px(9);
            else if (v == "x-small") style.font_size = Length::px(10);
            else if (v == "small") style.font_size = Length::px(13);
            else if (v == "medium") style.font_size = Length::px(16);
            else if (v == "large") style.font_size = Length::px(18);
            else if (v == "x-large") style.font_size = Length::px(24);
            else if (v == "xx-large") style.font_size = Length::px(32);
            else if (v == "smaller") style.font_size = Length::em(0.83f);
            else if (v == "larger") style.font_size = Length::em(1.2f);
        }
    }
    else if (prop == "font-weight") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "normal") style.font_weight = FontWeight::Normal;
            else if (v == "bold") style.font_weight = FontWeight::Bold;
            else if (v == "bolder") style.font_weight = FontWeight::Bolder;
            else if (v == "lighter") style.font_weight = FontWeight::Lighter;
        } else if (std::holds_alternative<float>(value)) {
            int w = static_cast<int>(std::get<float>(value));
            style.font_weight = static_cast<FontWeight>(w);
        }
    }
    else if (prop == "font-style") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "italic") style.font_style = FontStyle::Italic;
            else if (v == "oblique") style.font_style = FontStyle::Oblique;
        }
    }
    else if (prop == "line-height") {
        if (std::holds_alternative<Length>(value)) style.line_height = std::get<Length>(value);
        else if (std::holds_alternative<float>(value)) {
            style.line_height = Length::em(std::get<float>(value));
        } else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "normal") style.line_height = Length::normal();
        }
    }
    // Text
    else if (prop == "text-align") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "left") style.text_align = TextAlign::Left;
            else if (v == "right") style.text_align = TextAlign::Right;
            else if (v == "center") style.text_align = TextAlign::Center;
            else if (v == "justify") style.text_align = TextAlign::Justify;
        }
    }
    else if (prop == "text-decoration" || prop == "text-decoration-line") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            TextDecorationLine tdl = TextDecorationLine::None;
            if (v.find("underline") != std::string::npos) tdl = static_cast<TextDecorationLine>(static_cast<int>(tdl) | static_cast<int>(TextDecorationLine::Underline));
            if (v.find("overline") != std::string::npos) tdl = static_cast<TextDecorationLine>(static_cast<int>(tdl) | static_cast<int>(TextDecorationLine::Overline));
            if (v.find("line-through") != std::string::npos) tdl = static_cast<TextDecorationLine>(static_cast<int>(tdl) | static_cast<int>(TextDecorationLine::LineThrough));
            style.text_decoration_line = tdl;
        }
    }
    else if (prop == "text-transform") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "capitalize") style.text_transform = TextTransform::Capitalize;
            else if (v == "uppercase") style.text_transform = TextTransform::Uppercase;
            else if (v == "lowercase") style.text_transform = TextTransform::Lowercase;
        }
    }
    else if (prop == "white-space") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "normal") style.white_space = WhiteSpace::Normal;
            else if (v == "pre") style.white_space = WhiteSpace::Pre;
            else if (v == "pre-wrap") style.white_space = WhiteSpace::PreWrap;
            else if (v == "pre-line") style.white_space = WhiteSpace::PreLine;
            else if (v == "nowrap") style.white_space = WhiteSpace::Nowrap;
        }
    }
    // Background
    else if (prop == "background-color") {
        if (std::holds_alternative<std::string>(value)) style.background_color = resolve_color(std::get<std::string>(value));
        else if (std::holds_alternative<Color>(value)) style.background_color = std::get<Color>(value);
    }
    else if (prop == "background-image") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v != "none") style.background_image = v;
        }
    }
    // List
    else if (prop == "list-style-type") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "none") style.list_style_type = ListStyleType::None;
            else if (v == "disc") style.list_style_type = ListStyleType::Disc;
            else if (v == "circle") style.list_style_type = ListStyleType::Circle;
            else if (v == "square") style.list_style_type = ListStyleType::Square;
            else if (v == "decimal") style.list_style_type = ListStyleType::Decimal;
        }
    }
    // Visibility
    else if (prop == "visibility") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "hidden") style.visibility = Visibility::Hidden;
            else if (v == "collapse") style.visibility = Visibility::Collapse;
        }
    }
    // Content (for pseudo-elements)
    else if (prop == "content") {
        if (std::holds_alternative<std::string>(value)) style.content = std::get<std::string>(value);
    }
    // Object fit
    else if (prop == "object-fit") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "fill") style.object_fit = ObjectFit::Fill;
            else if (v == "contain") style.object_fit = ObjectFit::Contain;
            else if (v == "cover") style.object_fit = ObjectFit::Cover;
            else if (v == "none") style.object_fit = ObjectFit::None;
            else if (v == "scale-down") style.object_fit = ObjectFit::ScaleDown;
        }
    }
    // Overflow
    else if (prop == "overflow" || prop == "overflow-x" || prop == "overflow-y") {
        bool is_x = (prop == "overflow-x");
        bool is_y = (prop == "overflow-y");
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            Overflow ov = Overflow::Visible;
            if (v == "hidden") ov = Overflow::Hidden;
            else if (v == "scroll") ov = Overflow::Scroll;
            else if (v == "auto") ov = Overflow::Auto;
            else if (v == "clip") ov = Overflow::Clip;
            if (is_x) style.overflow_x = ov;
            else if (is_y) style.overflow_y = ov;
            else style.overflow_x = style.overflow_y = ov;
        }
    }
}

void StyleResolver::inherit_properties(ComputedStyle& child, const ComputedStyle& parent) const {
    // Inheritable properties (CSS spec)
    if (child.color.a == 0 && child.color.r == 0 && child.color.g == 0 && child.color.b == 0) {
        child.color = parent.color;  // only if not explicitly set
    }
    if (child.font_family.empty()) child.font_family = parent.font_family;
    // font-size already resolved
    // line-height already resolved
    if (child.text_align == TextAlign::Left) child.text_align = parent.text_align;  // simplified
    if (child.white_space == WhiteSpace::Normal) child.white_space = parent.white_space;
    if (child.text_transform == TextTransform::None) child.text_transform = parent.text_transform;
    if (child.direction == Direction::Ltr) child.direction = parent.direction;
    if (child.writing_mode == WritingMode::HorizontalTb) child.writing_mode = parent.writing_mode;
}

ComputedStyle StyleResolver::initial_style() const {
    ComputedStyle s;
    s.font_size = Length::px(config_.root_font_size);
    s.font_family = config_.default_font_family;
    s.line_height = Length::normal();
    s.color = Color::rgb(0,0,0);
    s.background_color = std::nullopt;
    return s;
}

float StyleResolver::resolve_length(const Length& len, float containing_width, float font_size) const {
    switch (len.unit) {
        case LengthUnit::Px: return len.value;
        case LengthUnit::Em: return len.value * font_size;
        case LengthUnit::Rem: return len.value * config_.root_font_size;
        case LengthUnit::Percent: return containing_width * len.value / 100.0f;
        case LengthUnit::Auto: return 0;  // caller handles
        case LengthUnit::None: return 0;
        case LengthUnit::Normal: return font_size * 1.2f;
        case LengthUnit::Ex: return len.value * font_size * 0.5f;  // approximate
        case LengthUnit::Ch: return len.value * font_size * 0.5f;  // approximate
        case LengthUnit::Vw: return len.value * config_.viewport_width / 100.0f;
        case LengthUnit::Vh: return len.value * config_.viewport_height / 100.0f;
        case LengthUnit::Vmin: return len.value * std::min(config_.viewport_width, config_.viewport_height) / 100.0f;
        case LengthUnit::Vmax: return len.value * std::max(config_.viewport_width, config_.viewport_height) / 100.0f;
        case LengthUnit::Cm: return len.value * 37.8f;  // 1cm = 37.8px at 96dpi
        case LengthUnit::Mm: return len.value * 3.78f;
        case LengthUnit::In: return len.value * 96.0f;
        case LengthUnit::Pt: return len.value * 1.333f;  // 1pt = 1/72in = 96/72 px
        case LengthUnit::Pc: return len.value * 16.0f;  // 1pc = 12pt
        default: return len.value;
    }
}

float StyleResolver::resolve_font_size(const Length& len, float parent_font_size) const {
    return resolve_length(len, 0, parent_font_size);
}

Color StyleResolver::resolve_color(const std::string& color_str) const {
    // Simplified color parsing
    std::string s = color_str;
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    
    if (s == "transparent") return Color::transparent();
    if (s == "black") return Color::rgb(0,0,0);
    if (s == "white") return Color::rgb(255,255,255);
    if (s == "red") return Color::rgb(255,0,0);
    if (s == "green") return Color::rgb(0,128,0);
    if (s == "blue") return Color::rgb(0,0,255);
    if (s == "gray" || s == "grey") return Color::rgb(128,128,128);
    
    if (s[0] == '#') {
        if (s.size() == 4 || s.size() == 5) {  // #RGB or #RGBA
            int r = std::stoi(s.substr(1,1), nullptr, 16) * 17;
            int g = std::stoi(s.substr(2,1), nullptr, 16) * 17;
            int b = std::stoi(s.substr(3,1), nullptr, 16) * 17;
            int a = 255;
            if (s.size() == 5) a = std::stoi(s.substr(4,1), nullptr, 16) * 17;
            return Color::rgba(r, g, b, a);
        }
        if (s.size() == 7 || s.size() == 9) {  // #RRGGBB or #RRGGBBAA
            int r = std::stoi(s.substr(1,2), nullptr, 16);
            int g = std::stoi(s.substr(3,2), nullptr, 16);
            int b = std::stoi(s.substr(5,2), nullptr, 16);
            int a = 255;
            if (s.size() == 9) a = std::stoi(s.substr(7,2), nullptr, 16);
            return Color::rgba(r, g, b, a);
        }
    }
    
    if (s.rfind("rgb", 0) == 0) {
        // rgb(r, g, b) or rgba(r, g, b, a)
        size_t start = s.find('(');
        size_t end = s.find(')');
        if (start != std::string::npos && end != std::string::npos) {
            std::string vals = s.substr(start + 1, end - start - 1);
            std::istringstream iss(vals);
            std::string token;
            int r=0, g=0, b=0, a=255;
            int i = 0;
            while (std::getline(iss, token, ',')) {
                token.erase(0, token.find_first_not_of(" \t"));
                token.erase(token.find_last_not_of(" \t") + 1);
                if (token.back() == '%') {
                    int pct = std::stoi(token.substr(0, token.size()-1));
                    int val = pct * 255 / 100;
                    if (i == 0) r = val;
                    else if (i == 1) g = val;
                    else if (i == 2) b = val;
                } else {
                    int val = std::stoi(token);
                    if (i == 0) r = val;
                    else if (i == 1) g = val;
                    else if (i == 2) b = val;
                    else if (i == 3) a = static_cast<int>(std::stof(token) * 255);
                }
                i++;
            }
            return Color::rgba(r, g, b, a);
        }
    }
    
    return Color::rgb(0,0,0);
}

std::string StyleResolver::resolve_url(std::string_view base, std::string_view ref) const {
    // Simplified URL resolution
    if (ref.empty()) return "";
    if (ref[0] == '/' || ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0 || ref.rfind("file://", 0) == 0) {
        return std::string(ref);
    }
    // Relative URL - append to base
    std::string b(base);
    size_t last_slash = b.find_last_of('/');
    if (last_slash != std::string::npos) {
        b = b.substr(0, last_slash + 1);
    }
    return b + std::string(ref);
}

} // namespace hound::css::resolver