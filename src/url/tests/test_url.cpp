// URL resolution tests. Verifies that resolve() correctly handles:
// - Absolute path references (/test) keeping scheme+host from base
// - Relative path references (test.html) merging against base directory
// - Absolute URL references (http://...) returned as-is
// - file:// and http:// schemes

#include <iostream>
#include <cassert>
#include <string>
#include "url/url.h"

using namespace hound::url;

static int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::cerr << "  FAIL " << __LINE__ << ": " #cond << "\n";        \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

static void check_resolve(const Url& base, std::string_view ref,
                          std::string_view expected) {
    auto resolved = resolve(base, ref);
    CHECK(resolved.has_value());
    if (resolved) {
        CHECK(resolved->to_string() == expected);
        std::cout << "  resolve(" << base.to_string() << ", " << ref
                  << ") = " << resolved->to_string() << "\n";
    }
}

int main() {
    std::cout << "test_url_resolve" << std::endl;

    auto base_file = parse("file:///home/user/page.html");
    CHECK(base_file.has_value());
    if (base_file) {
        check_resolve(*base_file, "/test", "file:///test");
        check_resolve(*base_file, "other.html", "file:///home/user/other.html");
        check_resolve(*base_file, "sub/page.html", "file:///home/user/sub/page.html");
        check_resolve(*base_file, "/", "file:///");
    }

    auto base_http = parse("http://example.com/page.html");
    CHECK(base_http.has_value());
    if (base_http) {
        check_resolve(*base_http, "/test", "http://example.com/test");
        check_resolve(*base_http, "other.html", "http://example.com/other.html");
        check_resolve(*base_http, "sub/page.html", "http://example.com/sub/page.html");
        check_resolve(*base_http, "/", "http://example.com/");
        check_resolve(*base_http, "http://other.com/page.html", "http://other.com/page.html");
        check_resolve(*base_http, "https://other.com/", "https://other.com/");
    }

    auto base_root = parse("file:///");
    CHECK(base_root.has_value());
    if (base_root) {
        check_resolve(*base_root, "test.html", "file:///test.html");
        check_resolve(*base_root, "/test.html", "file:///test.html");
    }

    // Empty reference returns base unchanged
    if (base_file) {
        auto resolved = resolve(*base_file, "");
        CHECK(resolved.has_value());
        if (resolved) {
            CHECK(resolved->to_string() == base_file->to_string());
        }
    }

    if (g_failures) {
        std::cerr << "=== " << g_failures << " FAILURE(S) ===" << std::endl;
        return 1;
    }
    std::cout << "=== ALL URL TESTS PASSED ===" << std::endl;
    return 0;
}
