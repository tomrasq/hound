// Layout unit tests: box-model resolution. Drives html::parse ->
// layout::build -> layout_boxes and asserts the resulting geometry.
//
// Lives in the top-level tests/ dir (cross-module: html + layout + css_engine)
// and compiles the layout/DTO sources directly, mirroring test_layout_fuzz.

#include "layout/document_layout.h"
#include "html/parser.h"
#include "gfx/image.h"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// flex-wrap: wrap — items that don't fit the container width move to a new
// line. 200px container with three 100px items => two per line, two lines.
static void test_flex_wrap() {
    std::cout << "test_flex_wrap" << std::endl;
    auto dl = layout_html(
        "<div style=\"display:flex; flex-wrap:wrap; width:200px\">"
        "<div style=\"width:100px; height:20px\">a</div>"
        "<div style=\"width:100px; height:20px\">b</div>"
        "<div style=\"width:100px; height:20px\">c</div>"
        "</div>",
        500);
    const layout::Box* c = find_box(dl.root, "div");  // the flex container
    CHECK(c != nullptr);
    if (!c || c->children.size() != 3) {
        CHECK(c != nullptr && c->children.size() == 3);
        return;
    }
    const layout::Box* a = c->children[0].get();
    const layout::Box* b = c->children[1].get();
    const layout::Box* d = c->children[2].get();
    // a and b share the first line; c wraps to a second line below.
    CHECK(a->content_box.y == b->content_box.y);
    CHECK(d->content_box.y > a->content_box.y);
    // Within a line, items sit side by side.
    CHECK(a->content_box.x < b->content_box.x);
    // Two lines make the container taller than a single item.
    CHECK(c->content_box.h > a->content_box.h);
}

// position: relative offsets the box from its normal flow position without
// affecting siblings. Measured against its container's content origin.
static void test_position_relative() {
    std::cout << "test_position_relative" << std::endl;
    auto dl = layout_html(
        "<div style=\"width:200px\">"
        "<div style=\"position:relative; left:30px; top:15px; width:40px; height:40px\">R</div>"
        "</div>",
        500);
    const layout::Box* c = find_box(dl.root, "div");       // container
    CHECK(c != nullptr && c->children.size() == 1);
    if (!c || c->children.size() != 1) return;
    const layout::Box* r = c->children[0].get();
    CHECK(r->content_box.x - c->content_box.x == 30);
    CHECK(r->content_box.y - c->content_box.y == 15);
}

// position: absolute places the box against its containing block (nearest
// positioned ancestor) using top/left insets, out of normal flow.
static void test_position_absolute() {
    std::cout << "test_position_absolute" << std::endl;
    auto dl = layout_html(
        "<div style=\"position:relative; width:200px; height:200px\">"
        "<div style=\"position:absolute; top:10px; left:20px; width:50px; height:30px\">x</div>"
        "</div>",
        500);
    const layout::Box* cb = find_box(dl.root, "div");      // containing block
    CHECK(cb != nullptr && cb->children.size() == 1);
    if (!cb || cb->children.size() != 1) return;
    const layout::Box* a = cb->children[0].get();
    CHECK(a->content_box.x - cb->content_box.x == 20);     // left:20px
    CHECK(a->content_box.y - cb->content_box.y == 10);     // top:10px
    CHECK(a->content_box.w == 50);                         // explicit width
    CHECK(a->content_box.h == 30);                         // explicit height
}

// z-index stacking: positioned children paint in z-index order. Lower
// z-index first; z-index: auto (0) paints in tree order between negatives
// and positives.
static void test_position_z_index() {
    std::cout << "test_position_z_index" << std::endl;
    auto dl = layout_html(
        "<div style=\"position:relative; width:300px; height:300px\">"
        "<div style=\"position:absolute; z-index:2; top:0; left:0; width:40px; height:40px\">top</div>"
        "<div style=\"position:absolute; z-index:-1; top:0; left:0; width:40px; height:40px\">bot</div>"
        "<div style=\"position:absolute; z-index:1; top:0; left:0; width:40px; height:40px\">mid</div>"
        "<div style=\"position:absolute; top:0; left:0; width:40px; height:40px\">auto</div>"
        "</div>",
        500);
    const layout::Box* cb = find_box(dl.root, "div");   // positioned container
    CHECK(cb != nullptr && cb->children.size() == 4);
    if (!cb || cb->children.size() != 4) return;

    // Children are stored in DOM order: top(z:2), bot(z:-1), mid(z:1), auto(z:0).
    // z-index values are stored on each box; verify them directly by index.
    std::vector<const layout::Box*> ch;
    for (const auto& c : cb->children) ch.push_back(c.get());
    CHECK(ch.size() == 4);
    if (ch.size() != 4) return;

    // Verify z-index values are correctly bridged from the resolver.
    CHECK(ch[0]->style.z_index == 2);  // top
    CHECK(ch[1]->style.z_index == -1); // bot
    CHECK(ch[2]->style.z_index == 1);  // mid
    CHECK(ch[3]->style.z_index == 0);  // auto (unset -> 0)
}

// Image loading: a small PNG decodes to the expected RGBA dimensions.
static void test_image_load() {
    std::cout << "test_image_load" << std::endl;
    const char* candidates[] = {"tests/fixtures/tiny.png", "../tests/fixtures/tiny.png",
                                "../../tests/fixtures/tiny.png"};
    std::optional<hound::gfx::Image> img;
    for (const char* p : candidates) {
        auto loaded = hound::gfx::load_image(p);
        if (loaded) {
            img = std::move(*loaded);
            break;
        }
    }
    CHECK(img.has_value());
    if (img) {
        CHECK(img->width == 50);
        CHECK(img->height == 30);
        CHECK(img->loaded);
        CHECK(img->rgba.size() == static_cast<std::size_t>(50 * 30 * 4));
    }
}

int main() {
    std::cout << "=== layout tests ===" << std::endl;
    test_box_sizing_content_box();
    test_box_sizing_border_box();
    test_box_sizing_percent_border_box();
    test_flex_wrap();
    test_position_relative();
    test_position_absolute();
    test_position_z_index();
    test_image_load();
    if (g_failures) {
        std::cerr << "=== " << g_failures << " FAILURE(S) ===" << std::endl;
        return 1;
    }
    std::cout << "=== ALL LAYOUT TESTS PASSED ===" << std::endl;
    return 0;
}