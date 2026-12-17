#include "media_query.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string_view>

namespace hound::css::media {
namespace detail {

std::string trim(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

// Split a string on a top-level separator string (respecting parens).
std::vector<std::string_view> split_top_str(std::string_view s, std::string_view sep) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    int depth = 0;
    for (std::size_t i = 0; i + 1 <= s.size(); ++i) {
        if (s[i] == '(') ++depth;
        else if (s[i] == ')') --depth;
        else if (depth == 0 && s.compare(i, sep.size(), sep) == 0) {
            out.push_back(s.substr(start, i - start));
            i += sep.size() - 1;
            start = i + 1;
        }
    }
    out.push_back(s.substr(start));
    return out;
}

} // namespace detail

// Accepts "600px" or "600". Returns nullopt on anything else (conservative).
std::optional<Length> parse_length_px(std::string_view v) {
    std::string s = detail::trim(v);
    std::size_t digits = 0;
    while (digits < s.size() && std::isdigit(static_cast<unsigned char>(s[digits]))) ++digits;
    if (digits == 0) return std::nullopt;
    long val = std::strtol(s.substr(0, digits).c_str(), nullptr, 10);
    std::string unit = detail::trim(s.substr(digits));
    if (!unit.empty() && unit != "px") return std::nullopt;  // only px for now
    return Length::px(static_cast<float>(val));
}

MediaQueryList parse_media_query_list(std::string_view prelude) {
    MediaQueryList list;
    // Comma separates queries (OR).
    for (std::string_view q : detail::split_top_str(prelude, ",")) {
        q = detail::trim(q);
        if (q.empty()) continue;
        MediaQuery mq;

        // Tokenize on whitespace (parens are already balanced inside features).
        std::vector<std::string_view> tokens;
        std::size_t cur = 0;
        int depth = 0;
        for (std::size_t i = 0; i < q.size(); ++i) {
            if (q[i] == '(') ++depth;
            else if (q[i] == ')') --depth;
            else if (depth == 0 && std::isspace(static_cast<unsigned char>(q[i]))) {
                if (i > cur) tokens.push_back(q.substr(cur, i - cur));
                cur = i + 1;
            }
        }
        if (cur < q.size()) tokens.push_back(q.substr(cur));

        std::size_t ti = 0;
        // Optional leading "not".
        if (ti < tokens.size() && detail::lower(tokens[ti]) == "not") {
            mq.not_ = true;
            ++ti;
        }
        // Optional media type ("screen", "all", "print", ...).
        if (ti < tokens.size() && tokens[ti].find('(') == std::string_view::npos) {
            mq.type = detail::lower(tokens[ti]);
            ++ti;
        }
        // Remaining tokens are features joined by "and".
        std::vector<std::string_view> feat_tokens;
        for (; ti < tokens.size(); ++ti) {
            if (detail::lower(tokens[ti]) == "and") continue;
            feat_tokens.push_back(tokens[ti]);
        }
        for (std::string_view ft : feat_tokens) {
            std::string_view f = detail::trim(ft);
            if (f.size() >= 2 && f.front() == '(' && f.back() == ')') {
                std::string_view inner = f.substr(1, f.size() - 2);
                std::size_t colon = inner.find(':');
                if (colon != std::string_view::npos) {
                    MediaFeature mf;
                    mf.name = detail::lower(detail::trim(inner.substr(0, colon)));
                    mf.value = detail::trim(inner.substr(colon + 1));
                    mf.has_value = true;
                    mq.features.push_back(std::move(mf));
                }
            }
        }
        list.queries.push_back(std::move(mq));
    }
    return list;
}

MediaResult evaluate(const MediaQueryList& list, int viewport_width,
                     int viewport_height) {
    if (list.queries.empty()) return MediaResult::Match;
    bool any_match = false;
    for (const auto& mq : list.queries) {
        bool query_match = true;
        // Media type: "screen"/"all" match; others (print, speech) don't.
        if (!mq.type.empty() && mq.type != "all" && mq.type != "screen") {
            query_match = false;
        }
        // Feature expressions (AND semantics).
        for (const auto& f : mq.features) {
            bool feat_match = false;
            std::string n = detail::lower(f.name);
            if (n == "min-width") {
                if (auto l = parse_length_px(f.value)) {
                    feat_match = viewport_width >= static_cast<int>(l->value);
                }
            } else if (n == "max-width") {
                if (auto l = parse_length_px(f.value)) {
                    feat_match = viewport_width <= static_cast<int>(l->value);
                }
            } else if (n == "min-height") {
                if (auto l = parse_length_px(f.value)) {
                    feat_match = viewport_height >= static_cast<int>(l->value);
                }
            } else if (n == "max-height") {
                if (auto l = parse_length_px(f.value)) {
                    feat_match = viewport_height <= static_cast<int>(l->value);
                }
            } else if (n == "orientation") {
                bool is_landscape = viewport_width >= viewport_height;
                feat_match = (detail::lower(f.value) == "landscape") == is_landscape;
            }
            // Unknown features: treat as not matching (conservative).
            if (!feat_match) { query_match = false; break; }
        }
        if (mq.not_) query_match = !query_match;
        if (query_match) { any_match = true; break; }
    }
    return any_match ? MediaResult::Match : MediaResult::NoMatch;
}

} // namespace hound::css::media
