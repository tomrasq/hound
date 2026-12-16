#pragma once

#include "../types/values.h"
#include "tokenizer.h"

#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <functional>

namespace hound::css::parser {

struct ParseError {
    std::string message;
    int line = 0, column = 0;
    std::string context;
};

struct ParseResult {
    Stylesheet stylesheet;
    std::vector<ParseError> errors;
    bool has_fatal_error = false;
};

class Parser {
public:
    explicit Parser(std::string_view source, std::string_view source_url = "");
    
    ParseResult parse();
    
    // Parse a bare declaration list — the content of a style="" attribute
    // (no selector, no braces). Declarations run until ';' / '}' / EOF.
    std::vector<Declaration> parse_inline_declarations();
    
    // Error handling
    void set_error_handler(std::function<void(const ParseError&)> handler);
    
private:
    Tokenizer tokenizer_;
    std::string source_url_;
    std::function<void(const ParseError&)> error_handler_;
    
    // Current token
    Token current_;
    
    // Set by parse_selector_component when its compound chain ended after
    // consuming whitespace: the next component is descendant-separated.
    // (parse_selector needs this to detect `div p` vs `divp`.)
    bool compound_trailing_space_ = false;
    
    // Error collection
    std::vector<ParseError> errors_;
    bool has_fatal_error_ = false;
    
    // Helpers
    void advance();
    void skip_trivia();                                  // whitespace + comments
    void expect(TokenType type, const char* context);
    bool match(TokenType type);
    bool match_delim(char c);                            // match a specific delimiter
    bool expect_delim(char c, const char* context);      // match or report error
    bool match_ident(std::string_view ident);            // case-insensitive
    
    // Grammar entry points
    Stylesheet parse_stylesheet();
    std::vector<Rule> parse_rule_list();
    Rule parse_rule();
    std::vector<Selector> parse_selector_list();
    Selector parse_selector();
    // Parses one compound selector into its chained simple selectors
    // (e.g. "div.foo#bar:hover" -> [Tag, Class, Id, PseudoClass]).
    std::vector<SelectorComponent> parse_selector_component();
    std::vector<Declaration> parse_declaration_list();
    Declaration parse_declaration();
    CssValue parse_value();
    CssValue parse_component_value();
    
    // At-rules
    std::string take_prelude_text();   // tokens as text up to '{' ';' or EOF
    AtRule parse_at_rule();
    AtRule parse_import_rule();
    AtRule parse_media_rule();
    AtRule parse_supports_rule();
    AtRule parse_font_face_rule();
    AtRule parse_keyframes_rule();
    AtRule parse_layer_rule();
    AtRule parse_property_rule();
    AtRule parse_counter_style_rule();
    
    // Selectors
    std::vector<SelectorComponent> parse_pseudo_args();
    
    // Values
    Length parse_length();
    hound::css::Color parse_color();
    std::string parse_string();
    std::string parse_url();
    std::vector<CssValue> parse_value_list();
    
    // Media queries
    std::vector<MediaQuery> parse_media_query_list();
    MediaQuery parse_media_query();
    MediaCondition parse_media_condition();
    
    // Supports
    SupportsCondition parse_supports_condition();
    
    // Specificity
    int compute_specificity(const Selector&);
    
    // Error reporting
    void error(const std::string& msg);
    void error_at_current(const std::string& msg);
    void recover_to_semicolon();
    void recover_to_brace();
};

} // namespace hound::css::parser