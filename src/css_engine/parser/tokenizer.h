#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <optional>

namespace hound::css::parser {

enum class TokenType {
    // Literals
    Ident, Hash, String, Url, Number, Percentage, Dimension,
    
    // Symbols
    Delim,        // single char: + - * / , ; : ( ) [ ] { } > ~ | ^ $ =
    Whitespace,
    Comment,
    
    // At-keywords
    AtKeyword,    // @media, @import, etc.
    
    // Function
    Function,     // rgb(, calc(, etc.
    
    // Special
    BadUrl, BadString,
    
    // End
    Eof,
    
    // CSS-specific (recognized idents)
    Important,    // !important
    IncludeMatch, // |=
    DashMatch,    // |=
    PrefixMatch,  // ^=
    SuffixMatch,  // $=
    SubstringMatch, // *=
    Column,       // ||
    CDO, CDC,     // <!-- -->
};

struct Token {
    TokenType type;
    std::string_view value;      // non-owning view into source
    int line = 1, column = 1;
    
    // For Dimension/Number: numeric value
    double number_value = 0;
    std::string_view unit;       // for Dimension
};

// Case-insensitive identifier comparison. Keeps Token trivially copyable and
// avoids storing lowercased copies (a string_view into a temporary is UB).
std::string to_lower(std::string_view s);
bool ident_is(std::string_view value, std::string_view lower_ident);

class Tokenizer {
public:
    explicit Tokenizer(std::string_view source);
    
    Token next();
    Token peek();
    void push_back(const Token& t);
    
    // Consume if matches
    bool consume(TokenType type);
    bool consume_ident(std::string_view ident);
    
    // Position
    std::size_t position() const;
    std::pair<int, int> location() const;
    
    // Error reporting
    std::string context(int radius = 20) const;

private:
    std::string_view source_;
    std::size_t pos_ = 0;
    int line_ = 1, column_ = 1;
    std::optional<Token> pushed_back_;
    
    void advance(std::size_t n = 1);
    Token scan_ident();
    Token scan_number();
    Token scan_string(char quote);
    Token scan_hash();
    Token scan_comment();
    Token scan_at_keyword();
    
    static bool is_name_start(char c);
    static bool is_name_char(char c);
};

} // namespace hound::css::parser