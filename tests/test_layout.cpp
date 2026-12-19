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

// Approximates the render layer's real line-height: font-size * 1.2, so
// block spacing can be asserted for mixed heading/paragraph sizes.
layout::InlineMetrics rhythm_metrics() {
    layout::InlineMetrics m;
    m.width = [](const layout::Box&, std::string_view t) -> int {
        return static_cast<int>(t.size()) * 8;
    };
    m.line_height = [](const layout::Box& b) -> int {
        const int fs = b.style.font_size_px.value_or(16);
        return static_cast<int>(fs * 1.2);
    };
    m.ascent = [](const layout::Box& b) -> int {
        const int fs = b.style.font_size_px.value_or(16);
        return static_cast<int>(fs * 0.8);
    };
    return m;
}

const layout::Box* find_child(const layout::Box& parent, const std::string& tag) {
    for (const auto& c : parent.children) {
        if (c->tag == tag) return c.get();
    }
    return nullptr;
}

const layout::Box* find_last_child(const layout::Box& parent, const std::string& tag) {
    const layout::Box* found = nullptr;
    for (const auto& c : parent.children) {
        if (c->tag == tag) found = c.get();
    }
    return found;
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

// `position: fixed` positions against the viewport (the containing width
// passed to layout_boxes), not against the document root's padding box, and
// its inline text flows into line boxes instead of being treated as
// out-of-flow itself.
static void test_position_fixed() {
    std::cout << "test_position_fixed" << std::endl;
    auto doc = html::parse(
        "<html><body>"
        "<div style=\"position:fixed; top:10px; right:10px; width:100px; height:50px;\">fixed box</div>"
        "</body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics(), 800, 600);
    const layout::Box* body = find_box(dl.root, "body");
    const layout::Box* fixed = body ? find_child(*body, "div") : nullptr;
    CHECK(body && fixed);
    if (!body || !fixed) return;

    // Fixed box is positioned against the viewport width (800px):
    // right:10px, width:100px → border right edge at 800-10=790, border left
    // edge at 790-100=690.
    CHECK(fixed->border_box.x == 690);
    CHECK(fixed->border_box.y == 10);  // top:10px
    CHECK(fixed->content_box.x == 690);
    CHECK(fixed->content_box.y == 10);
    CHECK(fixed->content_box.w == 100);
    CHECK(fixed->content_box.h == 50);

    // Its inline text flows into line boxes (not dropped as out-of-flow).
    CHECK(fixed->line_boxes.size() >= 1);
    bool saw_text = false;
    for (const auto& lb : fixed->line_boxes) {
        for (const auto& run : lb.runs) {
            if (!run.text.empty()) saw_text = true;
        }
    }
    CHECK(saw_text);
}

// `position: sticky` is treated like `position: relative` for layout: the
// element stays in normal flow and gets a visual offset from its insets.
// True sticking to the viewport during scroll requires scroll-aware layout
// (deferred; see HORIZON.md D.2).
static void test_position_sticky() {
    std::cout << "test_position_sticky" << std::endl;
    auto doc = html::parse(
        "<html><body>"
        "<div style=\"position:sticky; top:20px; left:40px; width:150px; height:80px;\">sticky box</div>"
        "</body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics(), 800, 600);
    const layout::Box* body = find_box(dl.root, "body");
    const layout::Box* sticky = body ? find_child(*body, "div") : nullptr;
    CHECK(body && sticky);
    if (!body || !sticky) return;

    // Sticky stays in normal flow (not out-of-flow): it occupies its slot.
    CHECK(sticky->line_boxes.size() >= 1);
    bool saw_text = false;
    for (const auto& lb : sticky->line_boxes) {
        for (const auto& run : lb.runs) {
            if (!run.text.empty()) saw_text = true;
        }
    }
    CHECK(saw_text);

    // Visual offset from insets: body content starts at (8,8).
    // left:40px → 8+40=48, top:20px → 8+20=28.
    CHECK(sticky->content_box.x == 48);
    CHECK(sticky->content_box.y == 28);
    CHECK(sticky->content_box.w == 150);
    CHECK(sticky->content_box.h == 80);
}

// Overflow values (hidden/scroll/auto/clip) bridge from the resolver to the
// layout DTO and clip content to the padding box at paint time.
static void test_overflow_clip() {
    std::cout << "test_overflow_clip" << std::endl;
    auto doc = html::parse(
        "<html><body>"
        "<div style=\"overflow:hidden; width:100px; height:50px;\">overflowing content</div>"
        "<div style=\"overflow:scroll; width:100px; height:50px;\">scrolling content</div>"
        "<div style=\"overflow:auto; width:100px; height:50px;\">auto content</div>"
        "<div style=\"overflow:clip; width:100px; height:50px;\">clip content</div>"
        "</body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());

    const layout::Box* body = find_box(dl.root, "body");
    CHECK(body != nullptr);
    if (!body) return;

    int hidden_count = 0, scroll_count = 0, auto_count = 0, clip_count = 0;
    for (const auto& child : body->children) {
        if (child->tag != "div") continue;
        if (child->style.overflow_x == css::Overflow::Hidden) hidden_count++;
        if (child->style.overflow_x == css::Overflow::Scroll) scroll_count++;
        if (child->style.overflow_x == css::Overflow::Auto) auto_count++;
        if (child->style.overflow_x == css::Overflow::Clip) clip_count++;
    }
    CHECK(hidden_count == 1);
    CHECK(scroll_count == 1);
    CHECK(auto_count == 1);
    CHECK(clip_count == 1);
}

// Combined positioning: relative offset from normal flow, absolute against
// nearest positioned ancestor, fixed against viewport.

static void test_float_wrap_and_alignment() {
    std::cout << "test_float_wrap_and_alignment" << std::endl;
    auto doc = html::parse(
        "<html><body style=\"margin:0;\">"
        "<h2 style=\"margin:0 0 20px 0; font-size:16px; line-height:20px;\">Header</h2>"
        "<div style=\"float:left; width:100px; height:50px; margin:0 10px 10px 0;\">Float</div>"
        "<p style=\"margin:0; font-size:16px; line-height:20px;\">Text should wrap around this floated box and continue below it.</p>"
        "</body></html>");

    auto layout_doc = layout::build(doc);
    layout::InlineMetrics metrics = stub_metrics();
    metrics.line_height = [](const layout::Box& b) -> int {
        return b.style.font_size_px.value_or(16) * 12 / 10;
    };
    metrics.ascent = [](const layout::Box& b) -> int {
        return b.style.font_size_px.value_or(16) * 8 / 10;
    };

    layout::layout_boxes(layout_doc.root, 240, metrics, 240, 300);

    const layout::Box* h2 = find_box(layout_doc.root, "h2");
    const layout::Box* p = find_box(layout_doc.root, "p");
    CHECK(h2 != nullptr);
    CHECK(p != nullptr);
    if (!h2 || !p) return;

    const layout::Box* float_box = nullptr;
    std::function<void(const layout::Box&)> walk = [&](const layout::Box& b) {
        if (!float_box && b.tag == "div" && b.style.float_ == css::Float::Left) {
            float_box = &b;
            return;
        }
        for (const auto& c : b.children) walk(*c);
    };
    walk(layout_doc.root);
    CHECK(float_box != nullptr);
    if (!float_box) return;

    CHECK(float_box->border_box.y == p->content_box.y);
    CHECK(!p->line_boxes.empty());
    if (p->line_boxes.empty()) return;
    CHECK(!p->line_boxes.front().runs.empty());
    if (p->line_boxes.front().runs.empty()) return;

    CHECK(p->line_boxes.front().runs.front().x == 110);
    bool found_full_width_line = false;
    for (const auto& lb : p->line_boxes) {
        if (!lb.runs.empty() && lb.runs.front().x == 0) {
            found_full_width_line = true;
            break;
        }
    }
    CHECK(found_full_width_line);
}

static void test_float_right_wrap() {
    std::cout << "test_float_right_wrap" << std::endl;
    auto doc = html::parse(
        "<html><body style=\"margin:0;\">"
        "<div style=\"float:right; width:80px; height:30px; margin:0 0 0 10px;\">R</div>"
        "<p style=\"margin:0; font-size:16px; line-height:20px;\">Text should wrap around right float and continue below.</p>"
        "</body></html>");
    auto layout_doc = layout::build(doc);
    layout::InlineMetrics metrics = stub_metrics();
    metrics.line_height = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 12 / 10; };
    metrics.ascent = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 8 / 10; };
    layout::layout_boxes(layout_doc.root, 240, metrics, 240, 300);

    const layout::Box* p = find_box(layout_doc.root, "p");
    const layout::Box* float_box = nullptr;
    std::function<void(const layout::Box&)> walk = [&](const layout::Box& b) {
        if (!float_box && b.tag == "div" && b.style.float_ == css::Float::Right) { float_box = &b; return; }
        for (const auto& c : b.children) walk(*c);
    };
    walk(layout_doc.root);
    CHECK(p != nullptr);
    CHECK(float_box != nullptr);
    if (!p || !float_box) return;
    CHECK(float_box->border_box.y == p->content_box.y);
    CHECK(!p->line_boxes.empty());
    if (p->line_boxes.empty()) return;
    CHECK(p->line_boxes.front().runs.front().x == 0);
    // Right float should sit at right edge.
    CHECK(float_box->margin_box.x + float_box->margin_box.w == 240);
}

static void test_float_child_moves_with_float() {
    std::cout << "test_float_child_moves_with_float" << std::endl;
    auto doc = html::parse(
        "<html><body style=\"margin:0;\">"
        "<div style=\"float:right; width:100px; margin-left:10px; border:2px solid #333; padding:4px;\">"
        "<div style=\"height:10px;\">inner</div>"
        "</div>"
        "<p style=\"margin:0;\">Text</p>"
        "</body></html>");
    auto layout_doc = layout::build(doc);
    layout::InlineMetrics metrics = stub_metrics();
    metrics.line_height = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 12 / 10; };
    metrics.ascent = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 8 / 10; };
    layout::layout_boxes(layout_doc.root, 300, metrics, 300, 200);

    const layout::Box* float_box = nullptr;
    std::function<void(const layout::Box&)> walk = [&](const layout::Box& b) {
        if (!float_box && b.tag == "div" && b.style.float_ == css::Float::Right) { float_box = &b; return; }
        for (const auto& c : b.children) walk(*c);
    };
    walk(layout_doc.root);
    CHECK(float_box != nullptr);
    if (!float_box) return;
    CHECK(!float_box->children.empty());
    if (float_box->children.empty()) return;
    const auto& inner = *float_box->children[0];
    // Inner block should be inside float content box (not left at original layout x).
    CHECK(inner.content_box.x == float_box->content_box.x);
    CHECK(inner.content_box.y >= float_box->content_box.y);
}

static void test_float_stacking_and_drop() {
    std::cout << "test_float_stacking_and_drop" << std::endl;
    // Two left floats that don't fit side-by-side: second should drop below first.
    auto doc = html::parse(
        "<html><body style=\"margin:0;\">"
        "<div id=\"a\" style=\"float:left; width:80px; height:30px; margin:0 10px 0 0;\">A</div>"
        "<div id=\"b\" style=\"float:left; width:80px; height:20px; margin:0 10px 0 0;\">B</div>"
        "<p style=\"margin:0; font-size:16px; line-height:20px;\">Text after floats</p>"
        "</body></html>");
    auto layout_doc = layout::build(doc);
    layout::InlineMetrics metrics = stub_metrics();
    metrics.line_height = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 12 / 10; };
    metrics.ascent = [](const layout::Box& b) -> int { return b.style.font_size_px.value_or(16) * 8 / 10; };
    layout::layout_boxes(layout_doc.root, 120, metrics, 120, 200); // only room for one 90px margin box

    std::vector<const layout::Box*> floats;
    std::function<void(const layout::Box&)> walk = [&](const layout::Box& b) {
        if (b.tag == "div" && b.style.float_ == css::Float::Left) floats.push_back(&b);
        for (const auto& c : b.children) walk(*c);
    };
    walk(layout_doc.root);
    CHECK(floats.size() == 2);
    if (floats.size() != 2) return;
    CHECK(floats[0]->margin_box.x == 0);
    CHECK(floats[0]->margin_box.y == 0);
    // Second can't fit beside first (90+90 > 120), so it drops below.
    CHECK(floats[1]->margin_box.x == 0);
    CHECK(floats[1]->margin_box.y == floats[0]->margin_box.y + floats[0]->margin_box.h);
}


static void test_box_sizing_border_box_height() {
    std::cout << "test_box_sizing_border_box_height" << std::endl;
    auto dl = layout_html(
        "<div style=\"width:120px; height:120px; padding:10px; border:2px solid black; "
        "box-sizing:border-box\">x</div>",
        500);
    const layout::Box* d = find_box(dl.root, "div");
    CHECK(d != nullptr);
    if (d) {
        CHECK(d->content_box.w == 96);   // 120 - 2*10 - 2*2
        CHECK(d->content_box.h == 96);
        CHECK(d->border_box.w == 120);
        CHECK(d->border_box.h == 120);
    }
}
static void test_positioning_combined() {
    std::cout << "test_positioning_combined" << std::endl;
    auto doc = html::parse(
        "<html><body>"
        "<div style=\"position:relative; width:300px; height:200px;\">"
        "  <div style=\"position:relative; top:10px; left:20px;\">rel child</div>"
        "  <div style=\"position:absolute; top:30px; left:40px; width:60px; height:40px;\">abs child</div>"
        "</div>"
        "<div style=\"position:fixed; top:10px; right:10px; width:80px; height:40px;\">fixed box</div>"
        "</body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics(), 800, 600);

    const layout::Box* body = find_box(dl.root, "body");
    CHECK(body != nullptr);
    if (!body) return;

    // Find the relative container div (first div child of body)
    const layout::Box* container = nullptr;
    for (const auto& child : body->children) {
        if (child->tag == "div" && child->style.position == css::Position::Relative) {
            container = child.get();
            break;
        }
    }
    CHECK(container != nullptr);
    if (!container) return;

    // Find rel child: offset from its normal flow position by (20, 10)
    const layout::Box* rel_child = nullptr;
    for (const auto& child : container->children) {
        if (child->style.position == css::Position::Relative) {
            rel_child = child.get();
            break;
        }
    }
    CHECK(rel_child != nullptr);
    if (rel_child) {
        // Container content starts at (8,8). Relative offset moves content
        // box by left:20px, top:10px → (8+20, 8+10) = (28, 18).
        CHECK(rel_child->content_box.x == 28);   // container x(8) + left offset(20)
        CHECK(rel_child->content_box.y == 18);   // container y(8) + top offset(10)
    }

    // Find abs child: positioned relative to container's padding box
    const layout::Box* abs_child = nullptr;
    for (const auto& child : container->children) {
        if (child->style.position == css::Position::Absolute) {
            abs_child = child.get();
            break;
        }
    }
    CHECK(abs_child != nullptr);
    if (abs_child) {
        // Container padding box starts at (8,8). left:40px → 8+40=48,
        // top:30px → 8+30=38.
        CHECK(abs_child->content_box.x == 48);   // container padding x(8) + left(40)
        CHECK(abs_child->content_box.y == 38);   // container padding y(8) + top(30)
        CHECK(abs_child->content_box.w == 60);   // explicit width
        CHECK(abs_child->content_box.h == 40);   // explicit height
    }

    // Find fixed div: positioned against viewport (800px wide)
    const layout::Box* fixed_div = nullptr;
    for (const auto& child : body->children) {
        if (child->tag == "div" && child->style.position == css::Position::Fixed) {
            fixed_div = child.get();
            break;
        }
    }
    CHECK(fixed_div != nullptr);
    if (fixed_div) {
        // right:10px means right edge at 800-10=790, left edge at 790-80=710
        CHECK(fixed_div->content_box.x == 710);
        CHECK(fixed_div->content_box.y == 10);   // top:10px
        CHECK(fixed_div->content_box.w == 80);
        CHECK(fixed_div->content_box.h == 40);
    }
}

// Vertical rhythm for basic text tags: headings get UA font-size/margins,
// paragraphs are separated, hr gets breathing room, lists indent via padding,
// and adjacent boxes never overlap.
static void test_vertical_rhythm() {
    std::cout << "test_vertical_rhythm" << std::endl;
    auto doc = html::parse(
        "<html><body>"
        "<h1>Title</h1><p>Paragraph text.</p><hr><h2>Section</h2>"
        "<ul><li>one</li><li>two</li></ul>"
        "<p>After list.</p>"
        "</body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());

    const layout::Box* body = find_box(dl.root, "body");
    CHECK(body != nullptr);
    if (!body) return;
    const layout::Box* h1 = find_child(*body, "h1");
    const layout::Box* p = find_child(*body, "p");
    const layout::Box* hr = find_child(*body, "hr");
    const layout::Box* h2 = find_child(*body, "h2");
    const layout::Box* ul = find_child(*body, "ul");
    CHECK(h1 && p && hr && h2 && ul);
    if (!h1 || !p || !hr || !h2 || !ul) return;

    CHECK(h1->style.font_size_px.value_or(0) == 32);
    CHECK(h2->style.font_size_px.value_or(0) == 24);
    CHECK(p->style.font_size_px.value_or(16) == 16);
    CHECK(h1->line_boxes.size() == 1 && h1->line_boxes[0].height == 38);
    CHECK(h2->line_boxes.size() == 1 && h2->line_boxes[0].height == 28);
    CHECK(p->line_boxes.size() == 1 && p->line_boxes[0].height == 19);

    const int h1_gap = p->border_box.y - (h1->border_box.y + h1->border_box.h);
    const int p_gap = hr->border_box.y - (p->border_box.y + p->border_box.h);
    const int hr_gap = h2->border_box.y - (hr->border_box.y + hr->border_box.h);
    const int h2_gap = ul->border_box.y - (h2->border_box.y + h2->border_box.h);
    CHECK(h1_gap >= 16);  // h1 bottom margin ~21px
    CHECK(p_gap >= 12);   // p bottom margin 16px
    CHECK(hr_gap >= 12);  // hr + h2 margins
    CHECK(h2_gap >= 16);  // h2 bottom margin ~19px

    // UA list indentation comes from ul padding-left (40px), not li margin.
    CHECK(ul->content_box.x - body->content_box.x == 40);
    const layout::Box* li = find_child(*ul, "li");
    CHECK(li != nullptr && li->content_box.x == ul->content_box.x);

    // Collapsed margins belong to the parent's margin edge, not inside its
    // content height: body's border bottom meets the last child's border bottom.
    const layout::Box* last_p = find_last_child(*body, "p");
    CHECK(last_p != nullptr);
    if (last_p) {
        CHECK(body->border_box.y + body->border_box.h ==
              last_p->border_box.y + last_p->border_box.h);
        // body margin-top 8px collapses to h1's 21px; margin-bottom 8px
        // collapses to the last p's 16px.
        CHECK(body->margin_box.y == 0);
        CHECK(body->margin_box.h == body->border_box.h + 21 + 16);
    }
}

// Block children must start at margin + padding + border, not at the margin
// edge: layout_box receives a content-box origin.
static void test_block_edge_geometry() {
    std::cout << "test_block_edge_geometry" << std::endl;
    auto doc = html::parse(R"HTML(
        <html><body>
          <div style="margin:20px 0 0 20px; padding:10px;
                      border:5px solid black; width:100px">x</div>
        </body></html>)HTML");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());

    const layout::Box* body = find_box(dl.root, "body");
    const layout::Box* d = body ? find_child(*body, "div") : nullptr;
    CHECK(body && d);
    if (!body || !d) return;

    // body margin-top 8px collapses with the div's 20px margin.
    CHECK(d->border_box.x == body->content_box.x + 20);
    CHECK(d->padding_box.x == d->border_box.x + 5);
    CHECK(d->content_box.x == d->padding_box.x + 10);
    CHECK(d->border_box.y == body->border_box.y);
    CHECK(d->padding_box.y == d->border_box.y + 5);
    CHECK(d->content_box.y == d->padding_box.y + 10);
}

// Auto horizontal margins center a block and respect padding/border frames.
static void test_block_auto_margins() {
    std::cout << "test_block_auto_margins" << std::endl;
    auto doc = html::parse(R"HTML(
        <html><body>
          <div style="width:100px; margin-left:auto; margin-right:auto">x</div>
        </body></html>)HTML");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());

    const layout::Box* body = find_box(dl.root, "body");
    const layout::Box* d = body ? find_child(*body, "div") : nullptr;
    CHECK(body && d);
    if (!body || !d) return;
    CHECK(d->content_box.x ==
          body->content_box.x + (body->content_box.w - d->content_box.w) / 2);
}

// Absolutely/fixed positioned blocks must still flow their inline text into
// line boxes: text runs inherit text style but not non-inherited layout
// properties such as position/float, so they stay in the positioned box's
// inline flow instead of being treated as out-of-flow themselves.
static void test_positioned_block_flows_inline_text() {
    std::cout << "test_positioned_block_flows_inline_text" << std::endl;
    auto doc = html::parse(R"HTML(
        <html><body>
          <div style="position:absolute; top:40px; left:300px; width:120px;">
            hello world test
          </div>
        </body></html>)HTML");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());

    const layout::Box* body = find_box(dl.root, "body");
    const layout::Box* div = body ? find_child(*body, "div") : nullptr;
    CHECK(body && div);
    if (!body || !div) return;

    // The positioned block keeps its insets.
    CHECK(div->border_box.x == 300);
    CHECK(div->border_box.y == 40);
    // Its inline text is flowed into line boxes (not dropped as out-of-flow).
    CHECK(div->line_boxes.size() >= 1);
    bool saw_text = false;
    for (const auto& lb : div->line_boxes) {
        for (const auto& run : lb.runs) {
            if (!run.text.empty()) saw_text = true;
        }
    }
    CHECK(saw_text);
    // The text run sits at the block's content origin, not double-offset by
    // the insets.
    if (!div->line_boxes.empty() && !div->line_boxes[0].runs.empty()) {
        CHECK(div->line_boxes[0].runs[0].x == 0);
        CHECK(div->line_boxes[0].runs[0].y == 0);
    }
}

// Text nodes must not inherit their parent's border/background box.
static void test_inline_text_no_border() {
    std::cout << "test_inline_text_no_border" << std::endl;
    auto doc = html::parse(R"HTML(
        <html><body>
          <div style="border:2px solid #333; padding:4px">hello</div>
        </body></html>)HTML");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());
    const layout::Box* div = find_box(dl.root, "div");
    CHECK(div && !div->children.empty());
    if (!div || div->children.empty()) return;
    const auto& t = *div->children.front();
    CHECK(t.display == layout::BoxDisplay::Inline);
    CHECK(!t.style.border_color.has_value());
    CHECK(!t.style.border_widths.top.has_value());
}

// Inline-element decorations (e.g. <span style="border">) still paint on runs.
static void test_inline_span_border_kept() {
    std::cout << "test_inline_span_border_kept" << std::endl;
    auto doc = html::parse(R"HTML(
        <html><body><p>hi <span style="border:1px solid red">box</span></p></body></html>)HTML");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());
    const layout::Box* span = find_box(dl.root, "span");
    CHECK(span && !span->children.empty());
    if (!span || span->children.empty()) return;
    const auto& t = *span->children.front();
    CHECK(t.style.border_color.has_value() || t.style.border_widths.top.has_value());
}

// A larger inline span grows the struck line box so text cannot overlap.
static void test_inline_line_height() {
    std::cout << "test_inline_line_height" << std::endl;
    auto doc = html::parse(
        "<html><body><p>normal <span style=\"font-size:24px\">large span</span> normal</p></body></html>");
    auto dl = layout::build(doc);
    layout::layout_boxes(dl.root, 800, rhythm_metrics());
    const layout::Box* p = find_box(dl.root, "p");
    CHECK(p != nullptr);
    if (!p || p->line_boxes.empty()) return;
    CHECK(p->line_boxes[0].height == 28);  // 24px * 1.2
    // Baseline alignment: the 16px runs are shifted down so their baselines
    // line up with the larger 24px span (ascent 19px), not top-aligned.
    bool saw_small = false;
    bool saw_large = false;
    for (const auto& run : p->line_boxes[0].runs) {
        const int fs = run.box ? run.box->style.font_size_px.value_or(16) : 16;
        if (fs == 16) { saw_small = true; CHECK(run.y == 7); }
        if (fs == 24) { saw_large = true; CHECK(run.y == 0); }
    }
    CHECK(saw_small && saw_large);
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
    test_position_fixed();
    test_position_sticky();
    test_float_wrap_and_alignment();
    test_float_right_wrap();
    test_float_child_moves_with_float();
    test_float_stacking_and_drop();
    test_box_sizing_border_box_height();
    test_positioning_combined();
    test_overflow_clip();
    test_position_z_index();
    test_vertical_rhythm();
    test_inline_line_height();
    test_block_edge_geometry();
    test_block_auto_margins();
    test_positioned_block_flows_inline_text();
    test_inline_text_no_border();
    test_inline_span_border_kept();
    test_image_load();
    if (g_failures) {
        std::cerr << "=== " << g_failures << " FAILURE(S) ===" << std::endl;
        return 1;
    }
    std::cout << "=== ALL LAYOUT TESTS PASSED ===" << std::endl;
    return 0;
}