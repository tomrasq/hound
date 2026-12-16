// Layout unit tests: box-model resolution. Drives html::parse ->
// layout::build -> layout_boxes and asserts the resulting geometry.
//
// Lives in the top-level tests/ dir (cross-module: html + layout + css_engine)
// and compiles the layout/DTO sources directly, mirroring test_layout_fuzz.

#include "layout/document_layout.h"
#include "html/parser.h"

#include <iostream>
#include <string>
#include <string_view>

using namespace hound;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::cerr << "  FAIL " << __LINE__ << ": " #cond << "\n";        \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

const layout::Box* find_box(const layout::Box& b, const std::string& tag) {
    if (b.tag == tag) return &b;
    for (const auto& c : b.children) {
        if (const layout::Box* r = find_box(*c, tag)) return r;
    }
    return nullptr;
}

layout::InlineMetrics stub_metrics() {
    layout::InlineMetrics m;
    m.width = [](const layout::Box&, std::string_view t) -> int {
        int w = static_cast<int>(t.size()) * 8;
        return w < 1 ? 1 : w;
    };
    m.line_height = [](const layout::Box&) -> int { return 20; };
    return m;
}

layout::DocumentLayout layout_html(const std::string& html, int containing_width) {
    auto doc = html::parse(html);
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, containing_width, stub_metrics());
    return dl;
}

}  // namespace

// Default (content-box): `width` is the CONTENT width; padding and border are
// added on top, so the border box is wider than the specified width.
static void test_box_sizing_content_box() {
    std::cout << "test_box_sizing_content_box" << std::endl;
    auto dl = layout_html(
        "<div style=\"width:100px; padding:10px; border:5px solid black\">x</div>",
        500);
    const layout::Box* d = find_box(dl.root, "div");
    CHECK(d != nullptr);
    if (d) {
        CHECK(d->content_box.w == 100);   // width is the content width
        CHECK(d->border_box.w == 130);    // 100 + 2*10 + 2*5
    }
}

// border-box: `width` INCLUDES padding and border, so the content width is
// reduced. This is what nearly every modern site's CSS reset relies on.
static void test_box_sizing_border_box() {
    std::cout << "test_box_sizing_border_box" << std::endl;
    auto dl = layout_html(
        "<div style=\"width:100px; padding:10px; border:5px solid black; "
        "box-sizing:border-box\">x</div>",
        500);
    const layout::Box* d = find_box(dl.root, "div");
    CHECK(d != nullptr);
    if (d) {
        CHECK(d->content_box.w == 70);    // 100 - 2*10 - 2*5
        CHECK(d->border_box.w == 100);    // border box equals the specified width
    }
}

// Percentage width under border-box: the percentage resolves against the
// containing width to give the BORDER box, from which padding+border are
// subtracted for the content width.
static void test_box_sizing_percent_border_box() {
    std::cout << "test_box_sizing_percent_border_box" << std::endl;
    // Root fills the 500px containing width; the div is 50% of it => 250px
    // border box, 220px content (250 - 2*10 - 2*5).
    auto dl = layout_html(
        "<div style=\"width:50%; padding:10px; border:5px solid black; "
        "box-sizing:border-box\">x</div>",
        500);
    const layout::Box* d = find_box(dl.root, "div");
    CHECK(d != nullptr);
    if (d) {
        CHECK(d->border_box.w == 250);
        CHECK(d->content_box.w == 220);
    }
}

int main() {
    std::cout << "=== layout tests ===" << std::endl;
    test_box_sizing_content_box();
    test_box_sizing_border_box();
    test_box_sizing_percent_border_box();
    if (g_failures) {
        std::cerr << "=== " << g_failures << " FAILURE(S) ===" << std::endl;
        return 1;
    }
    std::cout << "=== ALL LAYOUT TESTS PASSED ===" << std::endl;
    return 0;
}