#pragma once

#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../types/values.h"

namespace hound::css::media {

// Result of evaluating a media query against the viewport.
enum class MediaResult { Unknown, Match, NoMatch };

// A single media feature expression, e.g. "(min-width: 600px)".
struct MediaFeature {
    std::string name;      // "min-width", "max-width", "min-height", "max-height", "orientation"
    std::string value;     // "600px", "landscape", ...
    bool has_value = false;
};

// A media query: an optional media type ("screen", "all") plus a list of
// feature expressions joined by "and". Multiple queries separated by "," are
// OR'd together at the MediaQueryList level.
struct MediaQuery {
    std::string type;      // "screen", "all", or empty (=> "all")
    std::vector<MediaFeature> features;
    bool not_ = false;     // leading "not"
};

// A full media query list: comma-separated MediaQueries, OR'd together.
struct MediaQueryList {
    std::vector<MediaQuery> queries;
};

// Parse a media query list from a stylesheet at-rule prelude (e.g.
// "screen and (min-width: 600px), (max-width: 400px)").
MediaQueryList parse_media_query_list(std::string_view prelude);

// Evaluate a media query list against the viewport. Returns Match if any
// comma-separated query matches (OR semantics).
MediaResult evaluate(const MediaQueryList& list, int viewport_width,
                     int viewport_height);

} // namespace hound::css::media
