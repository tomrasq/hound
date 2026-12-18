#include "resolver.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>
#include <unordered_set>

#include "../../dom/node.h"
#include "../media_query.h"
#include "../parser/parser.h"

namespace hound::css::resolver {

namespace {
namespace media = hound::css::media;

// Parse an unsigned hexadecimal string (no '#'). Returns false if any
// character is not a hex digit. Never throws — real-world CSS contains
// malformed colors that must not take down the page.
bool hex_value(std::string_view s, int& out) {
    if (s.empty()) return false;
    int val = 0;
    for (char c : s) {
        int d;
        if (c >= '0' && c <= '9')      d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        val = val * 16 + d;
    }
    out = val;
    return true;
}

// Parse a leading floating-point number. Returns false if there is no
// numeric prefix (e.g. "calc(...)", "var(--x)", ""). Never throws.
bool float_value(std::string_view s, float& out) {
    if (s.empty()) return false;
    try {
        std::size_t pos = 0;
        float v = std::stof(std::string(s), &pos);
        if (pos == 0) return false;  // nothing consumed
        out = v;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// Clamp a float into [0,255] for a color byte. NaN-safe.
uint8_t clamp_byte(float v) {
    if (!(v > 0.0f)) return 0;   // catches NaN and negatives
    if (v > 255.0f) return 255;
    return static_cast<uint8_t>(static_cast<int>(v + 0.5f));
}

} // namespace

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
            div, header, footer, nav, main, section, article, aside, title,
            form, fieldset, address, figure, figcaption, details, summary,
            dl, dt, dd, center, hgroup, menu { display: block; }
            p, pre, blockquote, figure, ul, ol, menu, dir, dl { display: block; margin: 1em 0; }
            blockquote { margin: 1em 40px; }
            ul, ol, menu, dir { padding-left: 40px; }
            dd { margin-left: 40px; }
            h1 { display: block; font-size: 2em; margin: 0.67em 0; font-weight: bold; }
            h2 { display: block; font-size: 1.5em; margin: 0.83em 0; font-weight: bold; }
            h3 { display: block; font-size: 1.17em; margin: 1em 0; font-weight: bold; }
            h4 { display: block; font-size: 1em; margin: 1.33em 0; font-weight: bold; }
            h5 { display: block; font-size: 0.83em; margin: 1.67em 0; font-weight: bold; }
            h6 { display: block; font-size: 0.67em; margin: 2.33em 0; font-weight: bold; }
            h1, h2, h3, h4, h5, h6 { line-height: normal; }
            span, a, strong, em, b, i, u, small, code, cite, abbr, sub, sup, label, q, s, del, ins, mark { display: inline; }
            b, strong { font-weight: bold; }
            i, em, cite, var { font-style: italic; }
            small { font-size: 80%; }
            code, pre, kbd, samp, tt { font-family: monospace; }
            pre { white-space: pre; }
            img { display: inline; }
            br { display: inline; }
            hr { display: block; margin: 0.5em auto; border: 1px inset; }
            table { display: table; border-collapse: separate; }
            tr { display: table-row; }
            td, th { display: table-cell; padding: 1px; }
            th { font-weight: bold; text-align: center; }
            caption { display: table-caption; }
            input, button, select, textarea { display: inline-block; }
            li { display: block; }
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
    
    // Bucket rules by rightmost selector once per document (see RuleIndex).
    RuleIndex index = build_rule_index(author_sheets);
    
    // Initial style (for root)
    ComputedStyle initial = initial_style();
    initial.font_size = Length::px(config_.root_font_size);
    initial.font_family = config_.default_font_family;
    
    // Build styled tree
    result.root = resolve_node(dom_root, nullptr, initial, index, base_url, "");
    
    return result;
}

std::unique_ptr<StyledNode> StyleResolver::resolve_node(hound::dom::Node* dom_node,
                                                         StyledNode* parent_styled,
                                                         const ComputedStyle& parent_style,
                                                         const RuleIndex& index,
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
        // Element: start from the initial style, seed only the inheritable
        // properties from the parent, then let the cascade override. Starting
        // from a full parent copy would leak non-inherited properties
        // (margin, background, display, ...) into every descendant.
        styled->style = initial_style();
        seed_inheritable(styled->style, parent_style);
        
        // Collect matched rules and apply the cascade
        auto matched = collect_matched_rules(dom_node, index);
        apply_declarations(styled->style, matched, &parent_style, dom_node->name == "html");
    }
    
    // Resolve inline style attribute. The attribute holds a bare declaration
    // list ("color: red; margin: 0 auto"), not a stylesheet — parsing it as
    // one yielded nothing and silently dropped every inline style.
    if (dom_node->type == hound::dom::NodeType::Element) {
        for (const auto& attr : dom_node->attributes) {
            if (attr.first == "style") {
                parser::Parser inline_parser(attr.second, "inline://");
                for (const auto& decl : inline_parser.parse_inline_declarations()) {
                    apply_property(styled->style, decl.property, decl.value,
                                   decl.important, &parent_style, false);
                }
                break;
            }
        }
    }
    
    // Resolve font-size to an absolute px value. em/rem/percent/ex/ch are
    // relative to the parent's computed font-size. This runs before recursing
    // into children, so every parent's font_size is already px when its
    // children resolve. Resolving percent here is essential: a percent base
    // left unresolved would make the em resolution below read
    // resolve_length(percent, containing_width=0) == 0 and collapse every
    // em-sized descendant to 0px (invisible text — e.g. duckduckgo links).
    {
        auto& fs = styled->style.font_size;
        const float root_fs = config_.root_font_size;
        const float parent_fs_px = (parent_style.font_size.unit == LengthUnit::Px)
                                       ? parent_style.font_size.value
                                       : resolve_length(parent_style.font_size, 0, root_fs);
        float px = fs.value;
        switch (fs.unit) {
            case LengthUnit::Em:      px = fs.value * parent_fs_px; break;
            case LengthUnit::Rem:     px = fs.value * root_fs; break;
            case LengthUnit::Percent: px = fs.value / 100.0f * parent_fs_px; break;
            case LengthUnit::Ex:      px = fs.value * parent_fs_px * 0.5f; break;
            case LengthUnit::Ch:      px = fs.value * parent_fs_px * 0.5f; break;
            case LengthUnit::Px:      px = fs.value; break;
            default:                  px = resolve_length(fs, 0, root_fs); break;
        }
        // Guard: a computed 0/negative/NaN would render invisible text.
        if (!(px > 0.0f)) px = root_fs;
        fs = Length::px(px);
    }
    
    // Resolve line-height em/rem. `Normal` is kept as-is: the layout/paint
    // layers map it to the font's default line height.
    if (styled->style.line_height.unit == LengthUnit::Em) {
        float fs = resolve_length(styled->style.font_size, 0, config_.root_font_size);
        styled->style.line_height = Length::px(styled->style.line_height.value * fs);
    } else if (styled->style.line_height.unit == LengthUnit::Rem) {
        styled->style.line_height = Length::px(styled->style.line_height.value * config_.root_font_size);
    } else if (styled->style.line_height.unit == LengthUnit::Number && styled->style.line_height.value > 0) {
        // Unitless line-height (e.g. 1.5) is a multiplier of the element's
        // own font-size. Resolve it to px here so layout and paint agree.
        float fs = resolve_length(styled->style.font_size, 0, config_.root_font_size);
        styled->style.line_height = Length::px(styled->style.line_height.value * fs);
    }
    
    // Resolve em/rem in the remaining length-bearing properties.
    // Per CSS, em lengths (except font-size itself, resolved above) are relative
    // to the element's own computed font-size.
    {
        const float own_fs = resolve_length(styled->style.font_size, 0, config_.root_font_size);
        const float root_fs = config_.root_font_size;
        auto rl = [&](Length& l) {
            if (l.unit == LengthUnit::Em) l = Length::px(l.value * own_fs);
            else if (l.unit == LengthUnit::Rem) l = Length::px(l.value * root_fs);
        };
        auto& s = styled->style;
        rl(s.width); rl(s.height); rl(s.min_width); rl(s.min_height);
        rl(s.max_width); rl(s.max_height);
        for (auto& l : s.margin) rl(l);
        for (auto& l : s.padding) rl(l);
        for (auto& l : s.border_width) rl(l);
        for (auto& l : s.inset) rl(l);
        rl(s.flex_basis); rl(s.row_gap); rl(s.column_gap);
    }
    
    // Process children
    for (const auto& child : dom_node->children) {
        auto styled_child = resolve_node(child.get(), styled.get(), styled->style, index, base_url, "");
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

StyleResolver::RuleIndex StyleResolver::build_rule_index(
    const std::vector<hound::css::Stylesheet>& sheets) const {
    
    RuleIndex index;
    int order_counter = 0;

    // Add every rule in `rules` to the index (used for top-level rules and for
    // nested rules inside matching @media blocks).
    auto add_rules = [&](const std::vector<hound::css::Rule>& rules, int origin) {
        for (const auto& rule : rules) {
            for (const auto& sel : rule.selectors) {
                if (sel.components.empty()) continue;
                const auto& rightmost = sel.components.back();
                RuleEntry entry{&rule, &sel, origin, order_counter++};
                switch (rightmost.type) {
                    case hound::css::SelectorComponent::Type::Tag:
                        index.by_tag[rightmost.value].push_back(entry);
                        break;
                    case hound::css::SelectorComponent::Type::Id:
                        index.by_id[rightmost.value].push_back(entry);
                        break;
                    case hound::css::SelectorComponent::Type::Class:
                        index.by_class[rightmost.value].push_back(entry);
                        break;
                    case hound::css::SelectorComponent::Type::Universal:
                        index.universal.push_back(entry);
                        break;
                    default:
                        // Attribute/pseudo-class rightmost: no cheap bucket
                        index.always.push_back(entry);
                        break;
                }
            }
        }
    };

    auto add_sheet = [&](const hound::css::Stylesheet& sheet, int origin) {
        add_rules(sheet.rules, origin);
        // C.2: evaluate @media at-rules against the viewport; only rules inside
        // matching media queries are added to the cascade.
        for (const auto& at : sheet.at_rules) {
            if (at.type != hound::css::AtRuleType::Media) continue;
            auto mq = media::parse_media_query_list(at.prelude);
            if (media::evaluate(mq, config_.viewport_width, config_.viewport_height) ==
                media::MediaResult::Match) {
                add_rules(at.rules, origin);
            }
        }
    };

    add_sheet(ua_sheet_, 0);
    for (const auto& sheet : sheets) {
        add_sheet(sheet, 2);
    }

    return index;
}

std::vector<StyleResolver::MatchedRule> StyleResolver::collect_matched_rules(
    hound::dom::Node* node, const RuleIndex& index) const {
    
    std::vector<MatchedRule> matched;
    if (!node || node->type != hound::dom::NodeType::Element) {
        return matched;
    }
    
    // Gather candidates from the buckets that can apply to this node.
    std::vector<RuleEntry> candidates;
    auto collect = [&](const std::vector<RuleEntry>& entries) {
        candidates.insert(candidates.end(), entries.begin(), entries.end());
    };
    
    if (auto it = index.by_tag.find(node->name); it != index.by_tag.end()) {
        collect(it->second);
    }
    for (const auto& [name, value] : node->attributes) {
        if (name == "id") {
            if (auto it = index.by_id.find(value); it != index.by_id.end()) {
                collect(it->second);
            }
        } else if (name == "class") {
            std::istringstream iss(value);
            std::string cls;
            while (iss >> cls) {
                if (auto it = index.by_class.find(cls); it != index.by_class.end()) {
                    collect(it->second);
                }
            }
        }
    }
    collect(index.universal);
    collect(index.always);
    
    // Test candidates, deduplicating by selector pointer (one selector can be
    // reachable through several buckets, e.g. tag + universal).
    std::unordered_set<const hound::css::Selector*> seen;
    for (const auto& e : candidates) {
        if (!seen.insert(e.selector).second) continue;
        if (match_selector(*e.selector, node)) {
            matched.push_back({e.rule, e.selector, e.selector->specificity,
                               e.origin, e.order, false});
        }
    }
    
    // Cascade order: origin, then specificity, then source order (stable).
    std::stable_sort(matched.begin(), matched.end(), [](const MatchedRule& a, const MatchedRule& b) {
        if (a.origin != b.origin) return a.origin < b.origin;
        if (a.specificity != b.specificity) return a.specificity < b.specificity;
        return a.order < b.order;
    });
    
    return matched;
}

static hound::dom::Node* previous_element_sibling(const hound::dom::Node& node) {
    if (!node.parent) return nullptr;
    const auto& siblings = node.parent->children;
    for (std::size_t i = siblings.size(); i-- > 0;) {
        if (siblings[i].get() == &node) {
            // Walk backwards past non-element nodes
            for (std::size_t j = i; j-- > 0;) {
                if (siblings[j]->type == hound::dom::NodeType::Element) {
                    return siblings[j].get();
                }
            }
            return nullptr;
        }
    }
    return nullptr;
}

bool StyleResolver::match_selector(const hound::css::Selector& sel,
                                   hound::dom::Node* node) const {
    if (sel.components.empty()) return false;
    return match_selector_from(sel.components, sel.components.size() - 1, node);
}

// Right-to-left matching: comps[idx] is matched against `node`; the
// combinator stored on comps[idx-1] describes how comps[idx-1] relates to
// comps[idx] (None = same node, i.e. a compound selector).
bool StyleResolver::match_selector_from(
    const std::vector<hound::css::SelectorComponent>& comps,
    std::size_t idx, hound::dom::Node* node) const {
    
    if (!match_simple_selector(comps[idx], node)) return false;
    if (idx == 0) return true;
    
    const auto& comp = comps[idx - 1];
    switch (comp.combinator) {
        case hound::css::SelectorCombinator::None:
            // Compound: the next component must match the same node
            return match_selector_from(comps, idx - 1, node);
            
        case hound::css::SelectorCombinator::Descendant:
            for (hound::dom::Node* a = node->parent; a; a = a->parent) {
                if (match_selector_from(comps, idx - 1, a)) return true;
            }
            return false;
            
        case hound::css::SelectorCombinator::Child:
            return node->parent && match_selector_from(comps, idx - 1, node->parent);
            
        case hound::css::SelectorCombinator::NextSibling: {
            hound::dom::Node* prev = previous_element_sibling(*node);
            return prev && match_selector_from(comps, idx - 1, prev);
        }
            
        case hound::css::SelectorCombinator::SubsequentSibling: {
            for (hound::dom::Node* s = previous_element_sibling(*node); s;
                 s = previous_element_sibling(*s)) {
                if (match_selector_from(comps, idx - 1, s)) return true;
            }
            return false;
        }
            
        case hound::css::SelectorCombinator::Column:
            return false;  // '||' column combinator: not supported
    }
    return false;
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
    // Two passes: normal declarations in cascade order first, then `!important`
    // ones in the same order — so an author !important beats a later normal
    // declaration of higher specificity, per the cascade spec.
    for (int important_pass = 0; important_pass <= 1; ++important_pass) {
        for (const auto& mr : matched) {
            for (const auto& decl : mr.rule->declarations) {
                if (decl.important != (important_pass == 1)) continue;
                // Defense in depth: a single malformed declaration must never
                // crash the page. Skip it and keep cascading the rest.
                try {
                    apply_property(style, decl.property, decl.value,
                                   decl.important || mr.important, parent_style, is_root);
                } catch (const std::exception&) {
                }
            }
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
            else if (v == "inline-block") style.display = Display::InlineBlock;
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
        if (auto l = as_length(value)) {
            style.width = *l;
        } else if (const auto* s = std::get_if<std::string>(&value)) {
            if (*s == "fit-content" || *s == "max-content" || *s == "min-content") {
                style.width = Length::auto_();  // simplified
            }
        }
    }
    else if (prop == "height") {
        if (auto l = as_length(value)) style.height = *l;
    }
    else if (prop == "min-width") {
        if (auto l = as_length(value)) style.min_width = *l;
    }
    else if (prop == "min-height") {
        if (auto l = as_length(value)) style.min_height = *l;
    }
    else if (prop == "max-width") {
        if (auto l = as_length(value)) style.max_width = *l;
        // "none" keeps the default Length::none()
    }
    else if (prop == "max-height") {
        if (auto l = as_length(value)) style.max_height = *l;
    }
    // Margin
    else if (prop == "margin" || prop == "margin-top" || prop == "margin-right" || 
             prop == "margin-bottom" || prop == "margin-left") {
        int idx = (prop == "margin") ? -1 : (prop == "margin-top") ? 0 : (prop == "margin-right") ? 1 : (prop == "margin-bottom") ? 2 : 3;
        Length edges[4];
        if (as_edge_list(value, edges)) {
            if (idx == -1) for (int i = 0; i < 4; ++i) style.margin[i] = edges[i];
            else style.margin[idx] = edges[idx];
        }
    }
    // Padding
    else if (prop == "padding" || prop == "padding-top" || prop == "padding-right" || 
             prop == "padding-bottom" || prop == "padding-left") {
        int idx = (prop == "padding") ? -1 : (prop == "padding-top") ? 0 : (prop == "padding-right") ? 1 : (prop == "padding-bottom") ? 2 : 3;
        Length edges[4];
        if (as_edge_list(value, edges)) {
            if (idx == -1) for (int i = 0; i < 4; ++i) style.padding[i] = edges[i];
            else style.padding[idx] = edges[idx];
        }
    }
    // Border
    else if (prop == "border-width" || prop == "border-top-width" || prop == "border-right-width" || 
             prop == "border-bottom-width" || prop == "border-left-width") {
        int idx = (prop == "border-width") ? -1 : (prop == "border-top-width") ? 0 : (prop == "border-right-width") ? 1 : (prop == "border-bottom-width") ? 2 : 3;
        Length edges[4];
        bool ok = false;
        if (const auto* s = std::get_if<std::string>(&value)) {
            if (*s == "thin") { for (auto& e : edges) e = Length::px(1); ok = true; }
            else if (*s == "medium") { for (auto& e : edges) e = Length::px(3); ok = true; }
            else if (*s == "thick") { for (auto& e : edges) e = Length::px(5); ok = true; }
            else ok = as_edge_list(value, edges);
        } else {
            ok = as_edge_list(value, edges);
        }
        if (ok) {
            if (idx == -1) for (int i = 0; i < 4; ++i) style.border_width[i] = edges[i];
            else style.border_width[idx] = edges[idx];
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
    // Border shorthands: `border: [width] [style] [color]` in any order,
    // plus per-side `border-top` / `border-right` / `border-bottom` / `border-left`.
    else if (prop == "border" || prop == "border-top" || prop == "border-right" ||
             prop == "border-bottom" || prop == "border-left") {
        int idx = (prop == "border") ? -1
                  : (prop == "border-top") ? 0
                  : (prop == "border-right") ? 1
                  : (prop == "border-bottom") ? 2 : 3;
        
        std::vector<std::string> tokens;
        if (const auto* s = std::get_if<std::string>(&value)) {
            std::istringstream iss(*s);
            std::string t;
            while (iss >> t) tokens.push_back(t);
        }
        
        Length w[4] = {};
        BorderStyle bs[4] = {};
        Color col[4] = {};
        bool has_w[4] = {}, has_bs[4] = {}, has_col[4] = {};
        
        auto parse_style_kw = [](const std::string& t, BorderStyle& out) {
            if (t == "none") { out = BorderStyle::None; return true; }
            if (t == "hidden") { out = BorderStyle::Hidden; return true; }
            if (t == "dotted") { out = BorderStyle::Dotted; return true; }
            if (t == "dashed") { out = BorderStyle::Dashed; return true; }
            if (t == "solid") { out = BorderStyle::Solid; return true; }
            if (t == "double") { out = BorderStyle::Double; return true; }
            if (t == "groove") { out = BorderStyle::Groove; return true; }
            if (t == "ridge") { out = BorderStyle::Ridge; return true; }
            if (t == "inset") { out = BorderStyle::Inset; return true; }
            if (t == "outset") { out = BorderStyle::Outset; return true; }
            return false;
        };
        
        for (const auto& t : tokens) {
            BorderStyle style_kw;
            Color c;
            if (parse_style_kw(t, style_kw)) {
                for (int i = 0; i < 4; ++i) { bs[i] = style_kw; has_bs[i] = true; }
            } else if (try_color_token(t, c)) {
                for (int i = 0; i < 4; ++i) { col[i] = c; has_col[i] = true; }
            } else if (auto l = parse_length_token(t)) {
                for (int i = 0; i < 4; ++i) { w[i] = *l; has_w[i] = true; }
            }
            // Unknown tokens are ignored
        }
        
        for (int i = 0; i < 4; ++i) {
            if (idx != -1 && i != idx) continue;
            if (has_w[i]) style.border_width[i] = w[i];
            if (has_bs[i]) style.border_style[i] = bs[i];
            if (has_col[i]) style.border_color[i] = col[i];
        }
    }
    // Background shorthand: extracts a color and/or url(...) image; other
    // keywords (repeat/position/size/attachment) are ignored for now.
    else if (prop == "background") {
        std::vector<std::string> tokens;
        if (const auto* s = std::get_if<std::string>(&value)) {
            std::istringstream iss(*s);
            std::string t;
            while (iss >> t) tokens.push_back(t);
        }
        for (const auto& t : tokens) {
            Color c;
            if (t.rfind("url(", 0) == 0) {
                auto open = t.find('(');
                auto close = t.rfind(')');
                if (open != std::string::npos && close != std::string::npos && close > open) {
                    std::string url = t.substr(open + 1, close - open - 1);
                    if (url.size() >= 2 &&
                        ((url.front() == '"' && url.back() == '"') ||
                         (url.front() == '\'' && url.back() == '\''))) {
                        url = url.substr(1, url.size() - 2);
                    }
                    style.background_image = url;
                }
            } else if (try_color_token(t, c)) {
                style.background_color = c;
            }
        }
    }
    // list-style shorthand: type and/or position keyword
    else if (prop == "list-style") {
        std::vector<std::string> tokens;
        if (const auto* s = std::get_if<std::string>(&value)) {
            std::istringstream iss(*s);
            std::string t;
            while (iss >> t) tokens.push_back(t);
        }
        for (const auto& t : tokens) {
            if (t == "none") style.list_style_type = ListStyleType::None;
            else if (t == "disc") style.list_style_type = ListStyleType::Disc;
            else if (t == "circle") style.list_style_type = ListStyleType::Circle;
            else if (t == "square") style.list_style_type = ListStyleType::Square;
            else if (t == "decimal") style.list_style_type = ListStyleType::Decimal;
            else if (t == "decimal-leading-zero") style.list_style_type = ListStyleType::DecimalLeadingZero;
            else if (t == "lower-roman") style.list_style_type = ListStyleType::LowerRoman;
            else if (t == "upper-roman") style.list_style_type = ListStyleType::UpperRoman;
            else if (t == "lower-alpha" || t == "lower-latin") style.list_style_type = ListStyleType::LowerAlpha;
            else if (t == "upper-alpha" || t == "upper-latin") style.list_style_type = ListStyleType::UpperAlpha;
            else if (t == "lower-greek") style.list_style_type = ListStyleType::LowerGreek;
            else if (t == "outside") style.list_style_position = ListStylePosition::Outside;
            else if (t == "inside") style.list_style_position = ListStylePosition::Inside;
        }
    }
    // flex shorthand: <grow> <shrink> <basis> keywords or numbers
    else if (prop == "flex") {
        std::vector<std::string> tokens;
        if (const auto* s = std::get_if<std::string>(&value)) {
            std::istringstream iss(*s);
            std::string t;
            while (iss >> t) tokens.push_back(t);
        } else if (std::holds_alternative<float>(value)) {
            tokens.push_back(std::to_string(std::get<float>(value)));
        }
        bool grow_set = false;
        for (const auto& t : tokens) {
            if (t == "none") {
                style.flex_grow = 0; style.flex_shrink = 0;
                style.flex_basis = Length::auto_();
            } else if (t == "auto") {
                style.flex_grow = 1; style.flex_shrink = 1;
                style.flex_basis = Length::auto_();
            } else if (t == "initial") {
                style.flex_grow = 0; style.flex_shrink = 1;
                style.flex_basis = Length::auto_();
            } else if (!grow_set && !t.empty() &&
                       (std::isdigit(static_cast<unsigned char>(t[0])) ||
                        t[0] == '.' || t[0] == '+' || t[0] == '-')) {
                try {
                    style.flex_grow = std::stof(t);
                    grow_set = true;
                } catch (const std::exception&) {
                }
            } else if (auto l = parse_length_token(t)) {
                style.flex_basis = *l;
            }
        }
    }
    // Gap (flex/grid containers)
    else if (prop == "gap" || prop == "row-gap" || prop == "column-gap") {
        Length edges[4];
        if (as_edge_list(value, edges)) {
            if (prop == "gap") {
                style.row_gap = edges[0];
                style.column_gap = edges[1];
            } else if (prop == "row-gap") {
                style.row_gap = edges[0];
            } else {
                style.column_gap = edges[0];
            }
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
    else if (prop == "align-self") {
        if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "auto") style.align_self = AlignSelf::Auto;
            else if (v == "flex-start") style.align_self = AlignSelf::FlexStart;
            else if (v == "flex-end") style.align_self = AlignSelf::FlexEnd;
            else if (v == "center") style.align_self = AlignSelf::Center;
            else if (v == "baseline") style.align_self = AlignSelf::Baseline;
            else if (v == "stretch") style.align_self = AlignSelf::Stretch;
        }
    }
    else if (prop == "order") {
        if (std::holds_alternative<int>(value)) style.order = std::get<int>(value);
        else if (std::holds_alternative<float>(value)) style.order = static_cast<int>(std::get<float>(value));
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
        // as_length covers px/em/% Lengths, bare numbers ("top: 0"), and
        // "auto" — the old code dropped numeric insets like `top: 0`.
        if (auto l = as_length(value)) style.inset[idx] = *l;
    }
    else if (prop == "z-index") {
        if (std::holds_alternative<float>(value)) style.z_index = std::get<float>(value);
        else if (std::holds_alternative<std::string>(value)) {
            const std::string& v = std::get<std::string>(value);
            // "auto", calc(...), var(...) etc. are not plain numbers — keep
            // the current value instead of throwing on a bad conversion.
            if (v != "auto") {
                float z = 0;
                if (float_value(v, z)) style.z_index = z;
            }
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
            style.line_height = Length::number(std::get<float>(value));
        } else if (std::holds_alternative<std::string>(value)) {
            std::string v = std::get<std::string>(value);
            if (v == "normal") style.line_height = Length::normal();
            else {
                float f;
                if (float_value(v, f)) style.line_height = Length::number(f);
            }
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

// Seed only the CSS-inheritable properties from the parent. Runs BEFORE the
// cascade, so author rules always override inherited values and
// non-inherited properties (margin, background, display, ...) never leak
// from parent to child.
void StyleResolver::seed_inheritable(ComputedStyle& child, const ComputedStyle& parent) const {
    child.color = parent.color;
    child.font_family = parent.font_family;
    child.font_size = parent.font_size;
    child.font_weight = parent.font_weight;
    child.font_style = parent.font_style;
    child.line_height = parent.line_height;
    child.text_align = parent.text_align;
    child.text_decoration_line = parent.text_decoration_line;
    child.text_decoration_style = parent.text_decoration_style;
    child.text_decoration_color = parent.text_decoration_color;
    child.visibility = parent.visibility;
    child.white_space = parent.white_space;
    child.text_transform = parent.text_transform;
    child.word_break = parent.word_break;
    child.direction = parent.direction;
    child.writing_mode = parent.writing_mode;
    child.list_style_type = parent.list_style_type;
    child.list_style_position = parent.list_style_position;
    child.list_style_image = parent.list_style_image;
    child.border_collapse = parent.border_collapse;
    child.caption_side = parent.caption_side;
    child.empty_cells = parent.empty_cells;
    child.cursor = parent.cursor;
}

// --- Value coercion helpers -------------------------------------------------

// Parse one CSS length token: "0", "16px", "1.5em", "10%", "auto", "2rem",
// "12pt", ... A bare number means px in length context. Multi-token strings
// ("0 auto") are rejected here; as_edge_list splits those first.
std::optional<Length> StyleResolver::parse_length_token(std::string_view tok) {
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.remove_prefix(1);
    while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.remove_suffix(1);
    if (tok.empty()) return std::nullopt;
    if (tok == "auto") return Length::auto_();
    // Must be a single token: no interior whitespace
    if (tok.find_first_of(" \t\n\r") != std::string_view::npos) return std::nullopt;
    
    // Percentage
    if (tok.back() == '%') {
        float v = 0;
        try {
            v = std::stof(std::string(tok.substr(0, tok.size() - 1)));
        } catch (const std::exception&) {
            return std::nullopt;
        }
        return Length::percent(v);
    }
    
    // Split trailing alphabetic unit from the number
    std::size_t split = tok.size();
    while (split > 0 && std::isalpha(static_cast<unsigned char>(tok[split - 1]))) --split;
    if (split == 0) return std::nullopt;  // no numeric part
    std::string_view num_str = tok.substr(0, split);
    std::string unit(tok.substr(split));
    
    float v = 0;
    try {
        v = std::stof(std::string(num_str));
    } catch (const std::exception&) {
        return std::nullopt;
    }
    
    if (unit.empty() || unit == "px") return Length::px(v);
    if (unit == "em") return Length::em(v);
    if (unit == "rem") return Length::rem(v);
    if (unit == "ex") return Length{LengthUnit::Ex, v};
    if (unit == "ch") return Length{LengthUnit::Ch, v};
    if (unit == "pt") return Length{LengthUnit::Pt, v};
    if (unit == "pc") return Length{LengthUnit::Pc, v};
    if (unit == "in") return Length{LengthUnit::In, v};
    if (unit == "cm") return Length{LengthUnit::Cm, v};
    if (unit == "mm") return Length{LengthUnit::Mm, v};
    if (unit == "vw") return Length{LengthUnit::Vw, v};
    if (unit == "vh") return Length{LengthUnit::Vh, v};
    if (unit == "vmin") return Length{LengthUnit::Vmin, v};
    if (unit == "vmax") return Length{LengthUnit::Vmax, v};
    return Length::px(v);  // unknown unit: assume px
}

// Coerce a typed CssValue to a Length: Length passes through, bare numbers
// mean px, strings go through the token parser.
std::optional<Length> StyleResolver::as_length(const hound::css::CssValue& value) {
    if (const auto* l = std::get_if<Length>(&value)) return *l;
    if (const auto* f = std::get_if<float>(&value)) return Length::px(*f);
    if (const auto* i = std::get_if<int>(&value)) return Length::px(static_cast<float>(*i));
    if (const auto* s = std::get_if<std::string>(&value)) return parse_length_token(*s);
    return std::nullopt;
}

// Coerce a CssValue to four edge lengths using the CSS 1/2/3/4-value
// shorthand rules (top right bottom left).
bool StyleResolver::as_edge_list(const hound::css::CssValue& value, Length out[4]) {
    if (auto l = as_length(value)) {
        for (int i = 0; i < 4; ++i) out[i] = *l;
        return true;
    }
    const auto* s = std::get_if<std::string>(&value);
    if (!s) return false;
    
    std::vector<Length> vals;
    std::size_t i = 0;
    while (i < s->size()) {
        while (i < s->size() && std::isspace(static_cast<unsigned char>((*s)[i]))) ++i;
        std::size_t start = i;
        while (i < s->size() && !std::isspace(static_cast<unsigned char>((*s)[i]))) ++i;
        if (i > start) {
            auto l = parse_length_token(s->substr(start, i - start));
            if (!l) return false;  // non-length token in an edge list: reject
            vals.push_back(*l);
        }
    }
    if (vals.empty()) return false;
    
    out[0] = vals[0];                                              // top
    out[1] = vals.size() >= 2 ? vals[1] : vals[0];                 // right
    out[2] = vals.size() >= 3 ? vals[2] : vals[0];                 // bottom
    out[3] = vals.size() >= 4 ? vals[3] : vals[1];                 // left
    return true;
}

// Try to interpret a shorthand token as a color: hex, rgb(), or a known
// named color. Returns false for anything else (lengths, keywords).
bool StyleResolver::try_color_token(std::string_view tok, Color& out) const {
    if (tok.empty()) return false;
    
    if (tok[0] == '#') {
        if (tok.size() != 4 && tok.size() != 5 && tok.size() != 7 && tok.size() != 9) {
            return false;
        }
        for (std::size_t i = 1; i < tok.size(); ++i) {
            if (!std::isxdigit(static_cast<unsigned char>(tok[i]))) return false;
        }
        out = resolve_color(std::string(tok));
        return true;
    }
    
    if (tok.rfind("rgb", 0) == 0 || tok.rfind("rgba", 0) == 0) {
        out = resolve_color(std::string(tok));
        return true;
    }
    
    static const std::vector<std::string> kNamedColors = {
        "transparent", "black", "white", "red", "green", "blue", "gray", "grey"
    };
    std::string lower(tok);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& name : kNamedColors) {
        if (lower == name) {
            out = resolve_color(lower);
            return true;
        }
    }
    return false;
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
        case LengthUnit::Number: return len.value * font_size;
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
    // Exception-safe, UB-safe color parsing. Malformed input falls back to
    // black rather than throwing or reading out of bounds.
    std::string s = color_str;
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    {
        auto b = s.find_first_not_of(" \t\r\n");
        auto e = s.find_last_not_of(" \t\r\n");
        s = (b == std::string::npos) ? std::string() : s.substr(b, e - b + 1);
    }
    
    if (s == "transparent") return Color::transparent();
    if (s == "black") return Color::rgb(0, 0, 0);
    if (s == "white") return Color::rgb(255, 255, 255);
    if (s == "red") return Color::rgb(255, 0, 0);
    if (s == "green") return Color::rgb(0, 128, 0);
    if (s == "blue") return Color::rgb(0, 0, 255);
    if (s == "gray" || s == "grey") return Color::rgb(128, 128, 128);
    
    if (!s.empty() && s[0] == '#') {
        std::string_view hex(s.substr(1));
        int r = 0, g = 0, b = 0, a = 255;
        if (hex.size() == 3 || hex.size() == 4) {  // #RGB / #RGBA
            bool ok = hex_value(hex.substr(0, 1), r) &&
                      hex_value(hex.substr(1, 1), g) &&
                      hex_value(hex.substr(2, 1), b);
            if (ok && hex.size() == 4) ok = hex_value(hex.substr(3, 1), a);
            if (ok) return Color::rgba(r * 17, g * 17, b * 17, a * 17);
        } else if (hex.size() == 6 || hex.size() == 8) {  // #RRGGBB / #RRGGBBAA
            bool ok = hex_value(hex.substr(0, 2), r) &&
                      hex_value(hex.substr(2, 2), g) &&
                      hex_value(hex.substr(4, 2), b);
            if (ok && hex.size() == 8) ok = hex_value(hex.substr(6, 2), a);
            if (ok) return Color::rgba(r, g, b, a);
        }
        return Color::rgb(0, 0, 0);  // invalid hex
    }
    
    if (s.rfind("rgb", 0) == 0) {
        // rgb()/rgba() with comma and/or space separated components;
        // each may be a number or a percentage. Alpha is 0..1.
        auto open = s.find('(');
        auto close = s.rfind(')');
        if (open != std::string::npos && close != std::string::npos && close > open + 1) {
            std::string vals = s.substr(open + 1, close - open - 1);
            float comps[4] = {0, 0, 0, 1};
            int count = 0;
            std::size_t i = 0;
            while (i < vals.size() && count < 4) {
                while (i < vals.size() && (vals[i] == ' ' || vals[i] == '\t' || vals[i] == ',')) ++i;
                std::size_t start = i;
                while (i < vals.size() && vals[i] != ',' && vals[i] != ' ' && vals[i] != '\t') ++i;
                if (i == start) break;
                std::string tok = vals.substr(start, i - start);
                float v = 0;
                if (tok.back() == '%') {
                    float pct = 0;
                    if (float_value(tok.substr(0, tok.size() - 1), pct)) {
                        v = pct * 255.0f / 100.0f;
                    }
                } else if (!float_value(tok, v)) {
                    v = 0;
                }
                comps[count++] = v;
            }
            if (count >= 3) {
                uint8_t a = (count >= 4) ? clamp_byte(comps[3] * 255.0f) : 255;
                return Color::rgba(clamp_byte(comps[0]), clamp_byte(comps[1]),
                                   clamp_byte(comps[2]), a);
            }
        }
    }
    
    return Color::rgb(0, 0, 0);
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