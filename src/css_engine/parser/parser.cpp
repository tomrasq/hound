#include "parser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace hound::css::parser {

Parser::Parser(std::string_view source, std::string_view source_url)
    : tokenizer_(source), source_url_(source_url) {
    advance();  // prime first token
}

void Parser::set_error_handler(std::function<void(const ParseError&)> handler) {
    error_handler_ = handler;
}

// --- Token helpers ----------------------------------------------------------

void Parser::advance() {
    current_ = tokenizer_.next();
}

void Parser::skip_trivia() {
    while (current_.type == TokenType::Whitespace || current_.type == TokenType::Comment) {
        advance();
    }
}

void Parser::expect(TokenType type, const char* context) {
    if (current_.type != type) {
        std::ostringstream oss;
        oss << "Expected " << static_cast<int>(type) << " in " << context
            << ", got " << static_cast<int>(current_.type) << " (" << current_.value << ")";
        error_at_current(oss.str());
    } else {
        advance();
    }
}

bool Parser::match(TokenType type) {
    if (current_.type == type) {
        advance();
        return true;
    }
    return false;
}

bool Parser::match_delim(char c) {
    if (current_.type == TokenType::Delim && current_.value.size() == 1 &&
        current_.value[0] == c) {
        advance();
        return true;
    }
    return false;
}

bool Parser::expect_delim(char c, const char* context) {
    if (match_delim(c)) return true;
    std::ostringstream oss;
    oss << "Expected '" << c << "' in " << context << ", got "
        << static_cast<int>(current_.type) << " (" << current_.value << ")";
    error_at_current(oss.str());
    return false;
}

bool Parser::match_ident(std::string_view ident) {
    if (current_.type == TokenType::Ident && ident_is(current_.value, ident)) {
        advance();
        return true;
    }
    return false;
}

// At-keyword token values include the '@'; strip it for name comparison.
static std::string at_keyword_name(std::string_view value) {
    if (!value.empty() && value[0] == '@') value.remove_prefix(1);
    return to_lower(value);
}

// --- Stylesheet -------------------------------------------------------------

ParseResult Parser::parse() {
    ParseResult result;
    result.stylesheet = parse_stylesheet();
    result.errors = errors_;
    result.has_fatal_error = has_fatal_error_;
    return result;
}

std::vector<Declaration> Parser::parse_inline_declarations() {
    skip_trivia();
    if (current_.type == TokenType::Eof || match_delim('}')) {
        return {};
    }
    return parse_declaration_list();
}

Stylesheet Parser::parse_stylesheet() {
    Stylesheet sheet;
    sheet.source_url = source_url_;
    
    skip_trivia();
    
    // @charset must be first
    if (current_.type == TokenType::AtKeyword && at_keyword_name(current_.value) == "charset") {
        sheet.at_rules.push_back(parse_at_rule());
    }
    
    // @import rules before other rules
    while (current_.type == TokenType::AtKeyword && at_keyword_name(current_.value) == "import") {
        AtRule import = parse_at_rule();
        if (!import.prelude.empty()) {
            sheet.imports.push_back(import.prelude);
        }
        sheet.at_rules.push_back(std::move(import));
        skip_trivia();
    }
    
    // Parse rules and at-rules
    while (current_.type != TokenType::Eof) {
        if (current_.type == TokenType::Whitespace || current_.type == TokenType::Comment) {
            advance();
            continue;
        }
        
        if (current_.type == TokenType::AtKeyword) {
            sheet.at_rules.push_back(parse_at_rule());
        } else {
            Rule rule = parse_rule();
            if (!rule.selectors.empty()) {
                sheet.rules.push_back(std::move(rule));
            }
        }
    }
    
    return sheet;
}

std::vector<Rule> Parser::parse_rule_list() {
    std::vector<Rule> rules;
    while (current_.type != TokenType::Eof &&
           !(current_.type == TokenType::Delim && current_.value == "}")) {
        skip_trivia();
        if (current_.type == TokenType::Eof ||
            (current_.type == TokenType::Delim && current_.value == "}")) {
            break;
        }
        if (current_.type == TokenType::AtKeyword) {
            // Nested at-rules: not supported in this simplified parser
            break;
        }
        Rule rule = parse_rule();
        if (!rule.selectors.empty()) {
            rules.push_back(std::move(rule));
        }
    }
    return rules;
}

Rule Parser::parse_rule() {
    Rule rule;
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    rule.selectors = parse_selector_list();
    
    // Compute specificity for each selector
    for (auto& sel : rule.selectors) {
        sel.specificity = compute_specificity(sel);
    }
    
    if (!match_delim('{')) {
        error_at_current("Expected '{' after selector");
        recover_to_brace();
    }
    
    rule.declarations = parse_declaration_list();
    
    if (!match_delim('}')) {
        error_at_current("Expected '}' after rule");
        recover_to_semicolon();
        if (current_.type == TokenType::Delim && current_.value == "}") {
            advance();
        }
    }
    
    return rule;
}

// --- Selectors --------------------------------------------------------------

std::vector<Selector> Parser::parse_selector_list() {
    std::vector<Selector> selectors;
    
    while (true) {
        selectors.push_back(parse_selector());
        
        skip_trivia();
        
        if (match_delim(',')) {
            skip_trivia();
            continue;
        }
        break;
    }
    
    return selectors;
}

Selector Parser::parse_selector() {
    Selector selector;
    std::vector<SelectorComponent> components;
    bool carry_space = false;  // whitespace consumed inside the last component
    
    while (true) {
        // Consume trivia, remembering whether whitespace separated components
        bool had_space = carry_space;
        carry_space = false;
        while (current_.type == TokenType::Whitespace || current_.type == TokenType::Comment) {
            had_space = had_space || current_.type == TokenType::Whitespace;
            advance();
        }
        
        // Stop tokens
        if (current_.type == TokenType::Eof ||
            (current_.type == TokenType::Delim &&
             (current_.value == "{" || current_.value == "," || current_.value == "}"))) {
            break;
        }
        
        // Combinator between components: consumed only if it really is one,
        // so that e.g. the '.' of "body.highlight" is left for the component.
        if (!components.empty()) {
            SelectorCombinator combinator = SelectorCombinator::None;
            if (current_.type == TokenType::Column) {
                advance();
                combinator = SelectorCombinator::Column;
            } else if (current_.type == TokenType::Delim) {
                if (current_.value == ">") { advance(); combinator = SelectorCombinator::Child; }
                else if (current_.value == "+") { advance(); combinator = SelectorCombinator::NextSibling; }
                else if (current_.value == "~") { advance(); combinator = SelectorCombinator::SubsequentSibling; }
            } else if (had_space) {
                combinator = SelectorCombinator::Descendant;
            }
            if (combinator != SelectorCombinator::None) {
                components.back().combinator = combinator;
            }
        }
        
        std::size_t pos_before = tokenizer_.position();
        auto comps = parse_selector_component();
        for (auto& c : comps) {
            components.push_back(std::move(c));
        }
        // The component chain may have eaten the separating whitespace; carry
        // that knowledge into the next iteration's combinator detection.
        carry_space = compound_trailing_space_;
        // Guarantee progress on malformed input
        if (comps.empty() && tokenizer_.position() == pos_before &&
            current_.type != TokenType::Eof) {
            advance();
        }
    }
    
    selector.components = std::move(components);
    return selector;
}

std::vector<SelectorComponent> Parser::parse_selector_component() {
    std::vector<SelectorComponent> comps;
    compound_trailing_space_ = false;
    
    skip_trivia();
    
    // Universal selector
    if (match_delim('*')) {
        SelectorComponent comp;
        comp.type = SelectorComponent::Type::Universal;
        comp.value = "*";
        comps.push_back(std::move(comp));
        return comps;
    }
    
    // Base simple selector: .class, #id, or tag
    {
        SelectorComponent comp;
        if (match_delim('.')) {
            if (current_.type != TokenType::Ident) {
                return comps;  // malformed: '.' without an ident
            }
            comp.type = SelectorComponent::Type::Class;
            comp.value = std::string(current_.value);
            advance();
        } else if (current_.type == TokenType::Hash) {
            comp.type = SelectorComponent::Type::Id;
            comp.value = std::string(current_.value);
            advance();
        } else if (current_.type == TokenType::Ident) {
            comp.type = SelectorComponent::Type::Tag;
            comp.value = std::string(current_.value);
            advance();
        } else {
            // Nothing selector-like here. Leave the token to the caller,
            // which handles stop tokens, combinators, and progress.
            return comps;
        }
        comps.push_back(std::move(comp));
    }
    
    // Chain simple selectors: .class #id :pseudo [attr] ::pseudo-element
    while (true) {
        bool saw_space = false;
        while (current_.type == TokenType::Whitespace || current_.type == TokenType::Comment) {
            saw_space = saw_space || current_.type == TokenType::Whitespace;
            advance();
        }
        SelectorComponent comp;
        bool have_comp = false;
        
        if (match_delim(':')) {
            if (match_delim(':')) {
                // Pseudo-element
                if (current_.type == TokenType::Ident) {
                    comp.type = SelectorComponent::Type::PseudoElement;
                    comp.value = std::string(current_.value);
                    advance();
                    if (match_delim('(')) {
                        comp.pseudo_args = parse_pseudo_args();
                        expect_delim(')', "pseudo-element");
                    }
                    have_comp = true;
                }
            } else if (current_.type == TokenType::Ident) {
                // Pseudo-class
                comp.type = SelectorComponent::Type::PseudoClass;
                comp.value = std::string(current_.value);
                advance();
                if (match_delim('(')) {
                    comp.pseudo_args = parse_pseudo_args();
                    expect_delim(')', "pseudo-class");
                }
                have_comp = true;
            }
        } else if (match_delim('.')) {
            if (current_.type == TokenType::Ident) {
                comp.type = SelectorComponent::Type::Class;
                comp.value = std::string(current_.value);
                advance();
                have_comp = true;
            }
        } else if (match_delim('#')) {
            if (current_.type == TokenType::Ident) {
                comp.type = SelectorComponent::Type::Id;
                comp.value = std::string(current_.value);
                advance();
                have_comp = true;
            }
        } else if (match_delim('[')) {
            // Attribute selector
            comp.type = SelectorComponent::Type::Attribute;
            
            skip_trivia();
            if (current_.type == TokenType::Ident) {
                comp.value = std::string(current_.value);
                advance();
            }
            
            skip_trivia();
            if (match_delim('=')) {
                comp.attr_operator = "=";
            } else if (match(TokenType::IncludeMatch)) {
                comp.attr_operator = "|=";
            } else if (match(TokenType::DashMatch)) {
                comp.attr_operator = "~=";
            } else if (match(TokenType::PrefixMatch)) {
                comp.attr_operator = "^=";
            } else if (match(TokenType::SuffixMatch)) {
                comp.attr_operator = "$=";
            } else if (match(TokenType::SubstringMatch)) {
                comp.attr_operator = "*=";
            } else if (match(TokenType::Column)) {
                comp.attr_operator = "||";
            }
            
            if (!comp.attr_operator.empty()) {
                skip_trivia();
                if (current_.type == TokenType::String || current_.type == TokenType::Ident) {
                    comp.attr_value = std::string(current_.value);
                    advance();
                }
                
                skip_trivia();
                if (match_ident("i")) {
                    comp.attr_case_insensitive = true;
                }
            }
            
            expect_delim(']', "attribute selector");
            have_comp = true;
        } else {
            // Not a simple-selector continuation: leave the token for the
            // caller (stop tokens and combinators are handled there). If we
            // just consumed whitespace, the next compound is separated by a
            // descendant combinator — report it upward.
            compound_trailing_space_ = saw_space;
            break;
        }
        
        if (have_comp) {
            comps.push_back(std::move(comp));
        }
    }
    
    return comps;
}

std::vector<SelectorComponent> Parser::parse_pseudo_args() {
    std::vector<SelectorComponent> args;
    
    skip_trivia();
    if (match_delim(')')) {
        return args;
    }
    
    // Parse the (simplified) selector/function-argument list inside (),
    // e.g. :not(.a, .b), :nth-child(2n + 1)
    while (true) {
        if (current_.type == TokenType::Eof) {
            break;
        }
        
        std::size_t pos_before = tokenizer_.position();
        auto comps = parse_selector_component();
        for (auto& c : comps) {
            args.push_back(std::move(c));
        }
        
        skip_trivia();
        
        if (match_delim(',')) {
            skip_trivia();
            continue;
        }
        if (match_delim(')')) {
            break;
        }
        
        // Unrecognized token: skip it to guarantee progress
        if (comps.empty() && tokenizer_.position() == pos_before &&
            current_.type != TokenType::Eof) {
            advance();
        }
    }
    
    return args;
}

// --- Declarations -----------------------------------------------------------

std::vector<Declaration> Parser::parse_declaration_list() {
    std::vector<Declaration> decls;
    
    while (true) {
        skip_trivia();
        
        if (current_.type == TokenType::Eof ||
            (current_.type == TokenType::Delim && current_.value == "}")) {
            break;
        }
        
        // Empty declaration (";;") — skip
        if (match_delim(';')) {
            continue;
        }
        
        if (current_.type == TokenType::AtKeyword) {
            error_at_current("Unexpected at-rule in declaration list");
            recover_to_semicolon();
            continue;
        }
        
        decls.push_back(parse_declaration());
    }
    
    return decls;
}

Declaration Parser::parse_declaration() {
    Declaration decl;
    decl.source_url = source_url_;
    decl.line = current_.line;
    decl.column = current_.column;
    
    // Property name (plain ident or --custom-property)
    if (current_.type == TokenType::Ident) {
        decl.property = std::string(current_.value);
        advance();
    } else {
        error_at_current("Expected property name");
        recover_to_semicolon();
        return decl;
    }
    
    skip_trivia();
    
    if (!match_delim(':')) {
        error_at_current("Expected ':' after property name");
        recover_to_semicolon();
        return decl;
    }
    
    decl.value = parse_value();
    
    skip_trivia();
    
    // !important
    if (match_delim('!')) {
        skip_trivia();
        if (match_ident("important")) {
            decl.important = true;
        }
    }
    
    // Semicolon (optional before '}')
    match_delim(';');
    
    return decl;
}

// --- Values -----------------------------------------------------------------

static std::string css_value_to_string(const CssValue& v) {
    if (const auto* s = std::get_if<std::string>(&v)) return *s;
    if (const auto* i = std::get_if<int>(&v)) return std::to_string(*i);
    if (const auto* f = std::get_if<float>(&v)) {
        std::ostringstream oss;
        oss << *f;
        return oss.str();
    }
    if (std::holds_alternative<Length>(v)) {
        const Length& len = std::get<Length>(v);
        std::ostringstream oss;
        oss << len.value;
        switch (len.unit) {
            case LengthUnit::Px: oss << "px"; break;
            case LengthUnit::Em: oss << "em"; break;
            case LengthUnit::Rem: oss << "rem"; break;
            case LengthUnit::Percent: oss << "%"; break;
            case LengthUnit::Ex: oss << "ex"; break;
            case LengthUnit::Ch: oss << "ch"; break;
            case LengthUnit::Vw: oss << "vw"; break;
            case LengthUnit::Vh: oss << "vh"; break;
            case LengthUnit::Vmin: oss << "vmin"; break;
            case LengthUnit::Vmax: oss << "vmax"; break;
            default: break;
        }
        return oss.str();
    }
    return "";
}

static bool is_value_start(const Token& t) {
    switch (t.type) {
        case TokenType::Ident:
        case TokenType::String:
        case TokenType::Url:
        case TokenType::Number:
        case TokenType::Percentage:
        case TokenType::Dimension:
        case TokenType::Hash:
        case TokenType::Function:
            return true;
        default:
            return false;
    }
}

// A declaration value is one or more component values separated by whitespace
// and/or commas (e.g. "0 auto", "url(a.png) format(\"png\")", "Arial, serif").
// A single component keeps its typed CssValue; multiple components are
// serialized to a space/comma-separated string.
CssValue Parser::parse_value() {
    std::optional<CssValue> first;
    std::string text;
    int part_count = 0;
    bool after_comma = false;
    
    while (true) {
        skip_trivia();
        if (current_.type == TokenType::Eof) break;
        if (current_.type == TokenType::Delim) {
            std::string_view v = current_.value;
            if (v == "!" || v == ";" || v == "}" || v == ")") break;
            if (v == ",") {
                if (part_count == 0) break;  // leading comma: malformed
                after_comma = true;
                advance();
                continue;
            }
        }
        
        CssValue part = parse_component_value();
        if (std::holds_alternative<std::monostate>(part)) break;
        if (part_count == 0) first = part;
        
        std::string piece = css_value_to_string(part);
        if (part_count == 0) {
            text = std::move(piece);
        } else {
            text += after_comma ? ", " : " ";
            text += piece;
        }
        ++part_count;
        after_comma = false;
        
        // Separator lookahead: a comma (consumed at the loop top) or another
        // component value continues the value; anything else ends it.
        skip_trivia();
        if (!(current_.type == TokenType::Delim && current_.value == ",") &&
            !is_value_start(current_)) {
            break;
        }
    }
    
    if (!first || part_count == 0) {
        return std::monostate{};
    }
    // Single component keeps its typed value; multiple serialize to a string
    if (part_count == 1) {
        return *first;
    }
    return text;
}

CssValue Parser::parse_component_value() {
    skip_trivia();
    
    // Value-terminating tokens: return without consuming so the caller
    // (!important, ';', '}', ')', ',') can act on them.
    if (current_.type == TokenType::Delim) {
        std::string_view v = current_.value;
        if (v == "!" || v == ";" || v == "}" || v == ")" || v == ",") {
            return std::monostate{};
        }
    }
    
    if (current_.type == TokenType::Ident) {
        std::string ident = to_lower(current_.value);
        advance();
        return ident;
    }
    
    if (current_.type == TokenType::String) {
        std::string s(current_.value);
        advance();
        return s;
    }
    
    if (current_.type == TokenType::Url) {
        std::string url(current_.value);
        advance();
        return url;
    }
    
    if (current_.type == TokenType::Number) {
        float val = static_cast<float>(current_.number_value);
        advance();
        return val;
    }
    
    if (current_.type == TokenType::Percentage) {
        Length len = Length::percent(static_cast<float>(current_.number_value));
        advance();
        return len;
    }
    
    if (current_.type == TokenType::Dimension) {
        std::string num_str(current_.value);
        std::string unit = to_lower(current_.unit);
        float val = static_cast<float>(current_.number_value);
        advance();
        
        Length len;
        len.value = val;
        if (unit == "px") len.unit = LengthUnit::Px;
        else if (unit == "em") len.unit = LengthUnit::Em;
        else if (unit == "rem") len.unit = LengthUnit::Rem;
        else if (unit == "ex") len.unit = LengthUnit::Ex;
        else if (unit == "ch") len.unit = LengthUnit::Ch;
        else if (unit == "vw") len.unit = LengthUnit::Vw;
        else if (unit == "vh") len.unit = LengthUnit::Vh;
        else if (unit == "vmin") len.unit = LengthUnit::Vmin;
        else if (unit == "vmax") len.unit = LengthUnit::Vmax;
        else if (unit == "cm") len.unit = LengthUnit::Cm;
        else if (unit == "mm") len.unit = LengthUnit::Mm;
        else if (unit == "in") len.unit = LengthUnit::In;
        else if (unit == "pt") len.unit = LengthUnit::Pt;
        else if (unit == "pc") len.unit = LengthUnit::Pc;
        else if (unit == "cap") len.unit = LengthUnit::Cap;
        else if (unit == "ic") len.unit = LengthUnit::Ic;
        else if (unit == "lh") len.unit = LengthUnit::Lh;
        else if (unit == "rlh") len.unit = LengthUnit::Rlh;
        // Angle/time/frequency/resolution units are kept as strings for now
        else if (unit == "deg" || unit == "grad" || unit == "rad" || unit == "turn" ||
                 unit == "s" || unit == "ms" || unit == "hz" || unit == "khz" ||
                 unit == "dpi" || unit == "dpcm" || unit == "dppx") {
            return num_str + unit;
        }
        else len.unit = LengthUnit::Px;  // unknown, default to px
        
        return len;
    }
    
    if (current_.type == TokenType::Hash) {
        // Color hash
        std::string color = "#" + std::string(current_.value);
        advance();
        return color;
    }
    
    // Function: ident '(' args ')'
    if (current_.type == TokenType::Function) {
        std::string func = to_lower(current_.value);
        advance();
        
        std::vector<CssValue> args;
        if (match_delim('(')) {
            while (true) {
                skip_trivia();
                if (current_.type == TokenType::Eof) break;
                if (match_delim(')')) break;
                if (current_.type == TokenType::Delim &&
                    (current_.value == "!" || current_.value == ";" ||
                     current_.value == "}" || current_.value == ",")) {
                    break;  // malformed; leave the token for the caller
                }
                args.push_back(parse_component_value());
                skip_trivia();
                match_delim(',');
            }
        }
        
        std::string out = func + "(";
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (i > 0) out += ", ";
            out += css_value_to_string(args[i]);
        }
        out += ")";
        return out;
    }
    
    if (match_delim('+')) {
        CssValue val = parse_component_value();
        if (std::holds_alternative<float>(val)) {
            return std::get<float>(val);
        }
        if (std::holds_alternative<Length>(val)) {
            auto len = std::get<Length>(val);
            len.value = +len.value;
            return len;
        }
        return val;
    }
    
    if (match_delim('-')) {
        CssValue val = parse_component_value();
        if (std::holds_alternative<float>(val)) {
            return -std::get<float>(val);
        }
        if (std::holds_alternative<Length>(val)) {
            auto len = std::get<Length>(val);
            len.value = -len.value;
            return len;
        }
        return val;
    }
    
    // Fallback: consume the token so callers always make progress
    advance();
    return std::string("");
}

// --- At-Rules ---------------------------------------------------------------

// Collect prelude tokens as text, stopping at '{', ';', or EOF.
std::string Parser::take_prelude_text() {
    std::string text;
    while (current_.type != TokenType::Eof &&
           !(current_.type == TokenType::Delim &&
             (current_.value == "{" || current_.value == ";"))) {
        if (current_.type == TokenType::Whitespace) {
            text += ' ';
        } else if (current_.type == TokenType::Dimension) {
            text += std::string(current_.value);
            text += std::string(current_.unit);
        } else if (current_.type == TokenType::Percentage) {
            text += std::string(current_.value);
            text += '%';
        } else {
            text += std::string(current_.value);
        }
        advance();
    }
    return text;
}

AtRule Parser::parse_at_rule() {
    std::string name = at_keyword_name(current_.value);
    advance();
    
    if (name == "import") return parse_import_rule();
    if (name == "media") return parse_media_rule();
    if (name == "supports") return parse_supports_rule();
    if (name == "font-face") return parse_font_face_rule();
    if (name == "keyframes" || name == "-webkit-keyframes") return parse_keyframes_rule();
    if (name == "layer") return parse_layer_rule();
    if (name == "property") return parse_property_rule();
    if (name == "counter-style") return parse_counter_style_rule();
    if (name == "charset") {
        AtRule rule;
        rule.type = AtRuleType::Charset;
        rule.name = "@charset";
        skip_trivia();
        if (current_.type == TokenType::String) {
            rule.prelude = std::string(current_.value);
            advance();
        }
        match_delim(';');
        return rule;
    }
    
    // Unknown at-rule: consume prelude until ';' or '{'
    AtRule rule;
    rule.type = AtRuleType::Import;  // placeholder
    rule.name = "@" + name;
    rule.prelude = take_prelude_text();
    
    if (match_delim('{')) {
        while (current_.type != TokenType::Eof &&
               !(current_.type == TokenType::Delim && current_.value == "}")) {
            skip_trivia();
            if (current_.type == TokenType::Eof ||
                (current_.type == TokenType::Delim && current_.value == "}")) {
                break;
            }
            if (current_.type == TokenType::AtKeyword) {
                parse_at_rule();  // nested at-rule: consume, simplified
                continue;
            }
            rule.rules.push_back(parse_rule());
        }
        expect_delim('}', "at-rule block");
    } else {
        match_delim(';');
    }
    
    return rule;
}

AtRule Parser::parse_import_rule() {
    AtRule rule;
    rule.type = AtRuleType::Import;
    rule.name = "@import";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    // URL or string, plus optional media queries, up to ';'
    rule.prelude = take_prelude_text();
    match_delim(';');
    return rule;
}

AtRule Parser::parse_media_rule() {
    AtRule rule;
    rule.type = AtRuleType::Media;
    rule.name = "@media";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    rule.prelude = take_prelude_text();
    
    if (!expect_delim('{', "@media")) {
        return rule;
    }
    rule.rules = parse_rule_list();
    expect_delim('}', "@media");
    
    return rule;
}

AtRule Parser::parse_supports_rule() {
    AtRule rule;
    rule.type = AtRuleType::Supports;
    rule.name = "@supports";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    rule.prelude = take_prelude_text();
    
    if (!expect_delim('{', "@supports")) {
        return rule;
    }
    rule.rules = parse_rule_list();
    expect_delim('}', "@supports");
    
    return rule;
}

AtRule Parser::parse_font_face_rule() {
    AtRule rule;
    rule.type = AtRuleType::FontFace;
    rule.name = "@font-face";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    skip_trivia();
    if (!expect_delim('{', "@font-face")) {
        return rule;
    }
    rule.declarations = parse_declaration_list();
    expect_delim('}', "@font-face");
    
    return rule;
}

AtRule Parser::parse_keyframes_rule() {
    AtRule rule;
    rule.type = AtRuleType::Keyframes;
    rule.name = "@keyframes";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    // Animation name
    skip_trivia();
    if (current_.type == TokenType::Ident) {
        rule.prelude = std::string(current_.value);
        advance();
        skip_trivia();
    }
    
    if (!expect_delim('{', "@keyframes")) {
        return rule;
    }
    
    // Keyframe rules: "from"/"to"/percentage selectors
    while (current_.type != TokenType::Eof &&
           !(current_.type == TokenType::Delim && current_.value == "}")) {
        skip_trivia();
        if (current_.type == TokenType::Eof ||
            (current_.type == TokenType::Delim && current_.value == "}")) {
            break;
        }
        
        if (current_.type == TokenType::Ident || current_.type == TokenType::Percentage) {
            Rule kf;
            kf.source_url = source_url_;
            
            Selector sel;
            SelectorComponent comp;
            comp.type = SelectorComponent::Type::Tag;
            comp.value = std::string(current_.value) +
                         (current_.type == TokenType::Percentage ? "%" : "");
            advance();
            sel.components.push_back(std::move(comp));
            kf.selectors.push_back(std::move(sel));
            
            if (!expect_delim('{', "keyframe")) {
                break;
            }
            kf.declarations = parse_declaration_list();
            expect_delim('}', "keyframe");
            
            rule.rules.push_back(std::move(kf));
        } else {
            advance();
        }
    }
    
    expect_delim('}', "@keyframes");
    return rule;
}

AtRule Parser::parse_layer_rule() {
    AtRule rule;
    rule.type = AtRuleType::Layer;
    rule.name = "@layer";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    // Layer name
    skip_trivia();
    if (current_.type == TokenType::Ident) {
        rule.prelude = std::string(current_.value);
        advance();
        skip_trivia();
    }
    
    if (match_delim('{')) {
        rule.rules = parse_rule_list();
        expect_delim('}', "@layer");
    } else {
        match_delim(';');
    }
    
    return rule;
}

AtRule Parser::parse_property_rule() {
    AtRule rule;
    rule.type = AtRuleType::Property;
    rule.name = "@property";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    skip_trivia();
    if (!expect_delim('{', "@property")) {
        return rule;
    }
    rule.declarations = parse_declaration_list();
    expect_delim('}', "@property");
    
    return rule;
}

AtRule Parser::parse_counter_style_rule() {
    AtRule rule;
    rule.type = AtRuleType::CounterStyle;
    rule.name = "@counter-style";
    rule.source_url = source_url_;
    rule.line = current_.line;
    rule.column = current_.column;
    
    skip_trivia();
    if (current_.type == TokenType::Ident) {
        rule.prelude = std::string(current_.value);
        advance();
        skip_trivia();
    }
    
    if (!expect_delim('{', "@counter-style")) {
        return rule;
    }
    rule.declarations = parse_declaration_list();
    expect_delim('}', "@counter-style");
    
    return rule;
}

std::string Parser::parse_string() {
    if (current_.type == TokenType::String) {
        std::string s(current_.value);
        advance();
        return s;
    }
    if (current_.type == TokenType::Url) {
        std::string url(current_.value);
        advance();
        return url;
    }
    return "";
}

// --- Specificity ------------------------------------------------------------

int Parser::compute_specificity(const Selector& sel) {
    int a = 0, b = 0, c = 0;
    
    for (const auto& comp : sel.components) {
        switch (comp.type) {
            case SelectorComponent::Type::Id: a++; break;
            case SelectorComponent::Type::Class:
            case SelectorComponent::Type::Attribute:
            case SelectorComponent::Type::PseudoClass: b++; break;
            case SelectorComponent::Type::Tag:
            case SelectorComponent::Type::PseudoElement: c++; break;
            default: break;
        }
        // Recurse into pseudo args (:not, :is, :where)
        for (const auto& arg : comp.pseudo_args) {
            // :where() has zero specificity
            if (comp.value != "where") {
                int sub_a = 0, sub_b = 0, sub_c = 0;
                if (arg.type == SelectorComponent::Type::Id) sub_a++;
                else if (arg.type == SelectorComponent::Type::Class ||
                         arg.type == SelectorComponent::Type::Attribute ||
                         arg.type == SelectorComponent::Type::PseudoClass) sub_b++;
                else if (arg.type == SelectorComponent::Type::Tag ||
                         arg.type == SelectorComponent::Type::PseudoElement) sub_c++;
                a += sub_a; b += sub_b; c += sub_c;
            }
        }
    }
    
    return a * 10000 + b * 100 + c;
}

// --- Error Handling ---------------------------------------------------------

void Parser::error(const std::string& msg) {
    ParseError err;
    err.message = msg;
    err.line = current_.line;
    err.column = current_.column;
    err.context = tokenizer_.context();
    errors_.push_back(err);
    if (error_handler_) error_handler_(err);
}

void Parser::error_at_current(const std::string& msg) {
    ParseError err;
    err.message = msg;
    err.line = current_.line;
    err.column = current_.column;
    err.context = tokenizer_.context();
    errors_.push_back(err);
    if (error_handler_) error_handler_(err);
}

void Parser::recover_to_semicolon() {
    // Skip to the next ';' (consumed) or '}' (left for the caller), or EOF.
    while (current_.type != TokenType::Eof &&
           !(current_.type == TokenType::Delim &&
             (current_.value == ";" || current_.value == "}"))) {
        advance();
    }
    if (current_.type == TokenType::Delim && current_.value == ";") {
        advance();
    }
}

void Parser::recover_to_brace() {
    // Skip to the next '{' (consumed) or '}' (left for the caller), or EOF.
    while (current_.type != TokenType::Eof &&
           !(current_.type == TokenType::Delim &&
             (current_.value == "{" || current_.value == "}"))) {
        advance();
    }
    if (current_.type == TokenType::Delim && current_.value == "{") {
        advance();
    }
}

} // namespace hound::css::parser