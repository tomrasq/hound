#include "tokenizer.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace hound::css::parser {

std::string to_lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool ident_is(std::string_view value, std::string_view lower_ident) {
    if (value.size() != lower_ident.size()) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        char a = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
        if (a != lower_ident[i]) return false;
    }
    return true;
}

Tokenizer::Tokenizer(std::string_view source) : source_(source) {}

static bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

Token Tokenizer::next() {
    if (pushed_back_) {
        Token t = *pushed_back_;
        pushed_back_.reset();
        return t;
    }
    
    if (pos_ >= source_.size()) {
        return {TokenType::Eof, "", line_, column_};
    }
    
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    char c = source_[pos_];
    
    auto at = [&](std::size_t off) -> char {
        return pos_ + off < source_.size() ? source_[pos_ + off] : '\0';
    };
    
    // Whitespace run (emitted as a token; the parser decides where to skip it)
    if (is_ws(c)) {
        while (pos_ < source_.size() && is_ws(source_[pos_])) advance();
        return {TokenType::Whitespace, source_.substr(start, pos_ - start), start_line, start_col};
    }
    
    // Comment: must be checked before the delimiter branch ('/' is a delim)
    if (c == '/' && at(1) == '*') {
        return scan_comment();
    }
    
    // CDO / CDC
    if (c == '<' && at(1) == '!' && at(2) == '-' && at(3) == '-') {
        advance(4);
        return {TokenType::CDO, source_.substr(start, 4), start_line, start_col};
    }
    if (c == '-' && at(1) == '-' && at(2) == '>') {
        advance(3);
        return {TokenType::CDC, source_.substr(start, 3), start_line, start_col};
    }
    
    // String
    if (c == '"' || c == '\'') {
        return scan_string(c);
    }
    
    // Number / Dimension / Percentage (checked before delims so that -5px and
    // .5em tokenize as single number-like tokens)
    if (is_digit(c) ||
        (c == '.' && is_digit(at(1))) ||
        ((c == '+' || c == '-') &&
         (is_digit(at(1)) || (at(1) == '.' && is_digit(at(2)))))) {
        return scan_number();
    }
    
    // Ident / Function: name-start char, escape, or '-' followed by a
    // name-start char, another '-', or an escape (covers --custom-props)
    if (Tokenizer::is_name_start(c) || c == '\\' ||
        (c == '-' && (Tokenizer::is_name_start(at(1)) || at(1) == '-' || at(1) == '\\'))) {
        return scan_ident();
    }
    
    // Hash
    if (c == '#') {
        return scan_hash();
    }
    
    // At-keyword
    if (c == '@') {
        return scan_at_keyword();
    }
    
    // Multi-character attribute-match operators
    if (pos_ + 1 < source_.size()) {
        char n = source_[pos_ + 1];
        if (n == '=') {
            if (c == '|') { advance(2); return {TokenType::IncludeMatch, source_.substr(start, 2), start_line, start_col}; }
            if (c == '^') { advance(2); return {TokenType::PrefixMatch, source_.substr(start, 2), start_line, start_col}; }
            if (c == '$') { advance(2); return {TokenType::SuffixMatch, source_.substr(start, 2), start_line, start_col}; }
            if (c == '*') { advance(2); return {TokenType::SubstringMatch, source_.substr(start, 2), start_line, start_col}; }
            if (c == '~') { advance(2); return {TokenType::DashMatch, source_.substr(start, 2), start_line, start_col}; }
        }
        if (c == '|' && n == '|') {
            advance(2);
            return {TokenType::Column, source_.substr(start, 2), start_line, start_col};
        }
    }
    
    // Anything else: single-character delimiter
    // (. * / , ; : ( ) [ ] { } > ~ + = ! % "etc.)
    advance();
    return {TokenType::Delim, source_.substr(start, 1), start_line, start_col};
}

Token Tokenizer::peek() {
    Token t = next();
    push_back(t);
    return t;
}

void Tokenizer::push_back(const Token& t) {
    pushed_back_ = t;
}

bool Tokenizer::consume(TokenType type) {
    if (peek().type == type) {
        next();
        return true;
    }
    return false;
}

bool Tokenizer::consume_ident(std::string_view ident) {
    Token t = peek();
    if (t.type == TokenType::Ident && ident_is(t.value, ident)) {
        next();
        return true;
    }
    return false;
}

std::size_t Tokenizer::position() const { return pos_; }

std::pair<int, int> Tokenizer::location() const { return {line_, column_}; }

std::string Tokenizer::context(int radius) const {
    std::size_t start = pos_ > static_cast<std::size_t>(radius) ? pos_ - radius : 0;
    std::size_t end = std::min(pos_ + radius, source_.size());
    std::string ctx(source_.substr(start, end - start));
    if (start > 0) ctx = "..." + ctx;
    if (end < source_.size()) ctx += "...";
    return ctx;
}

Token Tokenizer::scan_ident() {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    
    // Handle escaped first char
    if (source_[pos_] == '\\') {
        advance();
        if (pos_ < source_.size()) advance();  // skip escaped char
    } else {
        advance();  // name-start char
    }
    
    while (pos_ < source_.size()) {
        char c = source_[pos_];
        if (is_name_char(c) || c == '\\') {
            if (c == '\\') {
                advance();
                if (pos_ < source_.size()) advance();
            } else {
                advance();
            }
        } else {
            break;
        }
    }
    
    std::string_view value = source_.substr(start, pos_ - start);
    
    // Per CSS Syntax, an ident immediately followed by '(' is a function token.
    // The '(' itself is left for the parser to consume.
    TokenType type = (pos_ < source_.size() && source_[pos_] == '(')
                     ? TokenType::Function
                     : TokenType::Ident;
    
    return {type, value, start_line, start_col};
}

Token Tokenizer::scan_number() {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    
    if (source_[pos_] == '+' || source_[pos_] == '-') {
        advance();
    }
    
    while (pos_ < source_.size() && is_digit(source_[pos_])) {
        advance();
    }
    
    if (pos_ < source_.size() && source_[pos_] == '.') {
        advance();
        while (pos_ < source_.size() && is_digit(source_[pos_])) {
            advance();
        }
    }
    
    // Exponent: only consume 'e'/'E' if real exponent digits follow,
    // otherwise "1em" would swallow the 'e' as a broken exponent.
    if (pos_ < source_.size() && (source_[pos_] == 'e' || source_[pos_] == 'E')) {
        std::size_t save_pos = pos_;
        int save_line = line_, save_col = column_;
        advance();
        // Bounds-check: 'e' may be the last character, leaving pos_ == size().
        if (pos_ < source_.size() && (source_[pos_] == '+' || source_[pos_] == '-')) advance();
        bool has_exp_digits = false;
        while (pos_ < source_.size() && is_digit(source_[pos_])) {
            advance();
            has_exp_digits = true;
        }
        if (!has_exp_digits) {
            pos_ = save_pos;
            line_ = save_line;
            column_ = save_col;
        }
    }
    
    std::string_view num_str = source_.substr(start, pos_ - start);
    double num_value = 0;
    try {
        num_value = std::stod(std::string(num_str));
    } catch (const std::exception&) {
        num_value = 0;
    }
    
    // Check for dimension or percentage
    if (pos_ < source_.size()) {
        char c = source_[pos_];
        if (c == '%') {
            advance();
            return {TokenType::Percentage, num_str, start_line, start_col, num_value};
        }
        if (is_name_start(c) || c == '\\') {
            std::size_t unit_start = pos_;
            if (c == '\\') {
                advance();
                if (pos_ < source_.size()) advance();
            } else {
                advance();
            }
            while (pos_ < source_.size()) {
                c = source_[pos_];
                if (is_name_char(c) || c == '\\') {
                    if (c == '\\') {
                        advance();
                        if (pos_ < source_.size()) advance();
                    } else {
                        advance();
                    }
                } else break;
            }
            std::string_view unit = source_.substr(unit_start, pos_ - unit_start);
            return {TokenType::Dimension, num_str, start_line, start_col, num_value, unit};
        }
    }
    
    return {TokenType::Number, num_str, start_line, start_col, num_value};
}

Token Tokenizer::scan_string(char quote) {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    advance();  // skip opening quote
    
    while (pos_ < source_.size()) {
        char c = source_[pos_];
        if (c == quote) {
            advance();
            break;
        }
        if (c == '\\') {
            advance();
            if (pos_ < source_.size()) advance();
        } else if (c == '\n' || c == '\r' || c == '\f') {
            // Unclosed string - treat as bad string
            return {TokenType::BadString, source_.substr(start, pos_ - start + 1), start_line, start_col};
        } else {
            advance();
        }
    }
    
    std::string_view value = source_.substr(start + 1, pos_ - start - 2);  // without quotes
    return {TokenType::String, value, start_line, start_col};
}

Token Tokenizer::scan_hash() {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    advance();  // skip #
    
    if (pos_ < source_.size() && (is_name_start(source_[pos_]) || source_[pos_] == '\\' || is_digit(source_[pos_]))) {
        // Valid hash
        while (pos_ < source_.size()) {
            char c = source_[pos_];
            if (is_name_char(c) || c == '\\' || is_digit(c)) {
                if (c == '\\') {
                    advance();
                    if (pos_ < source_.size()) advance();
                } else {
                    advance();
                }
            } else break;
        }
        std::string_view value = source_.substr(start + 1, pos_ - start - 1);
        return {TokenType::Hash, value, start_line, start_col};
    }
    
    // Bare # - treat as delim
    return {TokenType::Delim, "#", start_line, start_col};
}

Token Tokenizer::scan_comment() {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    advance(2);  // skip /*
    
    while (pos_ < source_.size()) {
        if (source_[pos_] == '*' && pos_ + 1 < source_.size() && source_[pos_ + 1] == '/') {
            advance(2);
            break;
        }
        advance();
    }
    
    return {TokenType::Comment, source_.substr(start, pos_ - start), start_line, start_col};
}

Token Tokenizer::scan_at_keyword() {
    std::size_t start = pos_;
    int start_line = line_, start_col = column_;
    advance();  // skip @
    
    if (pos_ < source_.size() && (is_name_start(source_[pos_]) || source_[pos_] == '\\')) {
        while (pos_ < source_.size()) {
            char c = source_[pos_];
            if (is_name_char(c) || c == '\\') {
                if (c == '\\') {
                    advance();
                    if (pos_ < source_.size()) advance();
                } else {
                    advance();
                }
            } else break;
        }
        return {TokenType::AtKeyword, source_.substr(start, pos_ - start), start_line, start_col};
    }
    
    return {TokenType::Delim, "@", start_line, start_col};
}

void Tokenizer::advance(std::size_t n) {
    for (std::size_t i = 0; i < n && pos_ < source_.size(); ++i) {
        if (source_[pos_] == '\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        ++pos_;
    }
}

bool Tokenizer::is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

bool Tokenizer::is_name_char(char c) {
    return Tokenizer::is_name_start(c) || (c >= '0' && c <= '9') || c == '-';
}

} // namespace hound::css::parser