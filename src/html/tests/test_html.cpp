// Unit tests for the HTML parser (src/html/parser.cpp): tree construction,
// void elements, HTML5 implied end tags (auto-closing), raw text, entities,
// and robustness against malformed input. See docs/HORIZON.md (Phase B).

#include "html/parser.h"

#include <iostream>
#include <string>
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

std::vector<std::string> child_tags(const dom::Node& n) {
    std::vector<std::string> out;
    for (const auto& c : n.children) {
        if (c->type == dom::NodeType::Element) out.push_back(c->name);
    }
    return out;
}

const dom::Node* find_first(const dom::Node& n, const std::string& tag) {
    if (n.type == dom::NodeType::Element && n.name == tag) return &n;
    for (const auto& c : n.children) {
        if (const dom::Node* r = find_first(*c, tag)) return r;
    }
    return nullptr;
}

int count_tag(const dom::Node& n, const std::string& tag) {
    int c = (n.type == dom::NodeType::Element && n.name == tag) ? 1 : 0;
    for (const auto& ch : n.children) c += count_tag(*ch, tag);
    return c;
}

std::string text_of(const dom::Node& n) {
    std::string out;
    if (n.type == dom::NodeType::Text) out += n.text;
    for (const auto& c : n.children) out += text_of(*c);
    return out;
}

}  // namespace

// --- baseline tree construction ---------------------------------------------

static void test_basic_nesting() {
    std::cout << "test_basic_nesting" << std::endl;
    auto doc = html::parse("<div><p>hello</p></div>");
    const dom::Node* div = find_first(doc, "div");
    CHECK(div != nullptr);
    if (div) {
        auto ct = child_tags(*div);
        CHECK(ct.size() == 1 && ct[0] == "p");
    }
    const dom::Node* p = find_first(doc, "p");
    CHECK(p != nullptr && text_of(*p) == "hello");
}

static void test_text_merging() {
    std::cout << "test_text_merging" << std::endl;
    auto doc = html::parse("<p>hello world</p>");
    const dom::Node* p = find_first(doc, "p");
    CHECK(p != nullptr && p->children.size() == 1);
    if (p && p->children.size() == 1) {
        CHECK(p->children[0]->type == dom::NodeType::Text);
    }
}

static void test_attributes() {
    std::cout << "test_attributes" << std::endl;
    auto doc = html::parse("<a href=\"http://x\" class='y' hidden>link</a>");
    const dom::Node* a = find_first(doc, "a");
    CHECK(a != nullptr);
    if (a) {
        bool href = false, cls = false, hidden = false;
        for (const auto& [k, v] : a->attributes) {
            if (k == "href" && v == "http://x") href = true;
            if (k == "class" && v == "y") cls = true;
            if (k == "hidden" && v.empty()) hidden = true;
        }
        CHECK(href && cls && hidden);
        CHECK(text_of(*a) == "link");
    }
}

// --- void elements ------------------------------------------------------------

static void test_void_elements() {
    std::cout << "test_void_elements" << std::endl;
    auto doc = html::parse("<div><br><img src=\"x\">after</div>");
    const dom::Node* div = find_first(doc, "div");
    CHECK(div != nullptr);
    if (div) {
        CHECK(count_tag(*div, "br") == 1);
        CHECK(count_tag(*div, "img") == 1);
        CHECK(text_of(*div) == "after");  // "after" is a sibling, not inside img
    }
    const dom::Node* img = find_first(doc, "img");
    CHECK(img != nullptr && img->children.empty());  // void: never has children

    // The full HTML5 void set must not swallow following content.
    auto doc2 = html::parse(
        "<div><col><embed><source><track><wbr><area><base><param>"
        "<span>x</span></div>");
    CHECK(count_tag(doc2, "span") == 1);
    const dom::Node* span = find_first(doc2, "span");
    CHECK(span != nullptr && text_of(*span) == "x");
    const dom::Node* div2 = find_first(doc2, "div");
    CHECK(div2 != nullptr && child_tags(*div2).size() == 9);
}

// --- HTML5 implied end tags (auto-closing) ------------------------------------

static void test_li_implied_close() {
    std::cout << "test_li_implied_close" << std::endl;
    auto doc = html::parse("<ul><li>a<li>b<li>c</ul>");
    const dom::Node* ul = find_first(doc, "ul");
    CHECK(ul != nullptr);
    if (ul) {
        auto ct = child_tags(*ul);
        CHECK(ct.size() == 3);
        for (const auto& t : ct) CHECK(t == "li");  // siblings, not nested
    }
    CHECK(count_tag(doc, "li") == 3);

    // Content inside one <li>, then a new <li> closes it.
    auto doc2 = html::parse("<ul><li><b>x<li>y</ul>");
    const dom::Node* ul2 = find_first(doc2, "ul");
    CHECK(ul2 != nullptr && ul2->children.size() == 2);
    if (ul2 && ul2->children.size() == 2) {
        CHECK(ul2->children[0]->name == "li");
        CHECK(ul2->children[1]->name == "li");
        CHECK(count_tag(*ul2->children[0], "b") == 1);
        CHECK(text_of(*ul2->children[0]) == "x");
        CHECK(text_of(*ul2->children[1]) == "y");
    }
}

static void test_p_implied_close() {
    std::cout << "test_p_implied_close" << std::endl;
    // A block element closes an open <p>.
    auto doc = html::parse("<p>a<div>b</div>");
    const dom::Node* p = find_first(doc, "p");
    const dom::Node* div = find_first(doc, "div");
    CHECK(p != nullptr && div != nullptr);
    if (p && div) {
        CHECK(text_of(*p) == "a");
        CHECK(text_of(*div) == "b");
        CHECK(div->parent != p);          // div is not inside p
        CHECK(p->parent == div->parent);  // siblings
    }
    // <p> closes a preceding <p>.
    auto doc2 = html::parse("<p>a<p>b");
    CHECK(count_tag(doc2, "p") == 2);
}

static void test_table_cells() {
    std::cout << "test_table_cells" << std::endl;
    auto doc = html::parse("<table><tr><td>a<td>b<tr><td>c</table>");
    CHECK(count_tag(doc, "tr") == 2);
    CHECK(count_tag(doc, "td") == 3);
    const dom::Node* table = find_first(doc, "table");
    if (table && !table->children.empty()) {
        const dom::Node* tr1 = table->children[0].get();
        CHECK(tr1->name == "tr");
        CHECK(child_tags(*tr1).size() == 2);  // two <td> in the first row
    }
}

static void test_option_implied_close() {
    std::cout << "test_option_implied_close" << std::endl;
    auto doc = html::parse("<select><option>a<option>b</select>");
    const dom::Node* sel = find_first(doc, "select");
    CHECK(sel != nullptr && count_tag(*sel, "option") == 2);
    if (sel) CHECK(sel->children.size() == 2);
}

static void test_dl_implied_close() {
    std::cout << "test_dl_implied_close" << std::endl;
    auto doc = html::parse("<dl><dt>a<dd>b</dl>");
    const dom::Node* dl = find_first(doc, "dl");
    CHECK(dl != nullptr && dl->children.size() == 2);
    if (dl && dl->children.size() == 2) {
        CHECK(dl->children[0]->name == "dt");
        CHECK(dl->children[1]->name == "dd");
    }
}

// --- raw text, entities, comments --------------------------------------------

static void test_raw_text() {
    std::cout << "test_raw_text" << std::endl;
    auto doc = html::parse("<script>if (a<b) { x++; }</script>");
    const dom::Node* script = find_first(doc, "script");
    CHECK(script != nullptr);
    if (script) CHECK(text_of(*script) == "if (a<b) { x++; }");
    CHECK(count_tag(doc, "b") == 0);  // '<' inside script is not a tag
}

static void test_entities() {
    std::cout << "test_entities" << std::endl;
    auto doc = html::parse("<p>a &amp; b &lt; c &#65;</p>");
    CHECK(text_of(doc) == "a & b < c A");
}

static void test_comments_doctype() {
    std::cout << "test_comments_doctype" << std::endl;
    auto doc = html::parse("<!DOCTYPE html><!-- comment --><div>x</div>");
    CHECK(count_tag(doc, "div") == 1);
    CHECK(text_of(doc) == "x");
}

// --- robustness ---------------------------------------------------------------

static void test_stray_and_malformed() {
    std::cout << "test_stray_and_malformed" << std::endl;
    // Stray end tags are ignored, not crashes.
    auto doc = html::parse("</div></p>text<div>y</div>");
    CHECK(count_tag(doc, "div") == 1);
    CHECK(text_of(doc).find("text") != std::string::npos);

    // Malformed inputs must not crash (if we get here, they didn't).
    html::parse("<");
    html::parse("<div");
    html::parse("<div class=");
    html::parse("<>");
    html::parse("</>");
    html::parse("<div><span></div></span>");  // misnested
    html::parse("");
    html::parse("<<<<>>");
    CHECK(true);
}

int main() {
    std::cout << "=== HTML parser tests ===" << std::endl;
    test_basic_nesting();
    test_text_merging();
    test_attributes();
    test_void_elements();
    test_li_implied_close();
    test_p_implied_close();
    test_table_cells();
    test_option_implied_close();
    test_dl_implied_close();
    test_raw_text();
    test_entities();
    test_comments_doctype();
    test_stray_and_malformed();

    if (g_failures) {
        std::cerr << "=== " << g_failures << " FAILURE(S) ===" << std::endl;
        return 1;
    }
    std::cout << "=== ALL HTML TESTS PASSED ===" << std::endl;
    return 0;
}