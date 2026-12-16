#include "parser/parser.h"
#include "resolver/resolver.h"
#include "node.h"

#include <iostream>
#include <cassert>

using namespace hound::css;

void test_tokenizer() {
    std::cout << "Testing tokenizer..." << std::endl;
    
    parser::Tokenizer tk("body { color: red; font-size: 16px; }");
    parser::Token t;
    
    int ident_count = 0;
    while ((t = tk.next()).type != parser::TokenType::Eof) {
        if (t.type == parser::TokenType::Ident) ident_count++;
        std::cout << "  Token: " << static_cast<int>(t.type) << " '" << t.value << "'" << std::endl;
    }
    
    assert(ident_count >= 3);  // body, color, font-size
    std::cout << "  PASSED" << std::endl;
}

void test_simple_stylesheet() {
    std::cout << "Testing simple stylesheet parsing..." << std::endl;
    
    const char* css = R"CSS(
        body {
            color: #333;
            font-size: 16px;
            margin: 0;
        }
        .highlight {
            background: yellow;
        }
        #main > p:first-child {
            font-weight: bold;
        }
    )CSS";
    
    parser::Parser p(css, "test://");
    auto result = p.parse();
    
    std::cout << "  Rules: " << result.stylesheet.rules.size() << std::endl;
    std::cout << "  Errors: " << result.errors.size() << std::endl;
    for (const auto& err : result.errors) {
        std::cout << "    Error: " << err.message << " at " << err.line << ":" << err.column << std::endl;
    }
    
    assert(result.stylesheet.rules.size() == 3);
    assert(result.errors.empty());
    std::cout << "  PASSED" << std::endl;
}

void test_media_query() {
    std::cout << "Testing media query parsing..." << std::endl;
    
    const char* css = R"CSS(
        @media screen and (min-width: 768px) {
            .container { width: 750px; }
        }
        @media print {
            .no-print { display: none; }
        }
    )CSS";
    
    parser::Parser p(css, "test://");
    auto result = p.parse();
    
    std::cout << "  At-rules: " << result.stylesheet.at_rules.size() << std::endl;
    assert(result.stylesheet.at_rules.size() == 2);
    assert(result.stylesheet.at_rules[0].type == hound::css::AtRuleType::Media);
    assert(result.stylesheet.at_rules[1].type == hound::css::AtRuleType::Media);
    std::cout << "  PASSED" << std::endl;
}

void test_font_face() {
    std::cout << "Testing @font-face parsing..." << std::endl;
    
    const char* css = R"CSS(
        @font-face {
            font-family: 'CustomFont';
            src: url('font.woff2') format('woff2');
            font-weight: 400;
            font-style: normal;
        }
    )CSS";
    
    parser::Parser p(css, "test://");
    auto result = p.parse();
    
    std::cout << "  At-rules: " << result.stylesheet.at_rules.size() << std::endl;
    assert(result.stylesheet.at_rules.size() == 1);
    assert(result.stylesheet.at_rules[0].type == hound::css::AtRuleType::FontFace);
    assert(result.stylesheet.at_rules[0].declarations.size() >= 3);
    std::cout << "  PASSED" << std::endl;
}

static const resolver::StyledNode* find_styled(
    const resolver::StyledNode* n, const hound::dom::Node* target) {
    if (!n) return nullptr;
    if (n->dom_node == target) return n;
    for (const auto& c : n->children) {
        if (auto r = find_styled(c.get(), target)) return r;
    }
    return nullptr;
}

// Cascade ordering, combinator matching, inheritance isolation, and
// shorthand expansion — the resolver behaviors the browser bridge depends on.
void test_cascade_and_matching() {
    std::cout << "Testing cascade, matching and inheritance..." << std::endl;
    
    using namespace hound;
    auto doc = dom::make_document_ptr();
    auto html = dom::make_element_ptr("html");
    auto body = dom::make_element_ptr("body");
    auto div = dom::make_element_ptr("div");
    div->attributes.push_back({"class", "card"});
    auto span = dom::make_element_ptr("span");
    auto p_out = dom::make_element_ptr("p");  // NOT inside div
    auto p_in = dom::make_element_ptr("p");   // inside div
    
    // Capture raw pointers before the unique_ptrs are moved into parents;
    // the pointed-to Node objects keep their addresses.
    dom::Node* n_html = html.get();
    dom::Node* n_body = body.get();
    dom::Node* n_div = div.get();
    dom::Node* n_span = span.get();
    dom::Node* n_pout = p_out.get();
    dom::Node* n_pin = p_in.get();
    
    // Build bottom-up so each node is moved into its parent exactly once.
    div->children.push_back(std::move(p_in));
    div->children.push_back(std::move(span));
    body->children.push_back(std::move(div));
    body->children.push_back(std::move(p_out));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));
    
    n_html->parent = doc.get();
    n_body->parent = n_html;
    n_div->parent = n_body;
    n_pout->parent = n_body;
    n_pin->parent = n_div;
    n_span->parent = n_div;
    
    const char* css = R"CSS(
        body { color: rgb(10, 20, 30); }
        div span { color: red; }
        div > p { font-weight: bold; }
        .card { border: 2px solid blue; margin: 0 auto; }
        p { color: green !important; }
    )CSS";
    
    parser::Parser p(css, "test://");
    auto parsed = p.parse();
    assert(parsed.errors.empty());
    
    resolver::ResolverConfig config;
    resolver::StyleResolver resolver(config);
    auto styled = resolver.resolve(doc.get(), {parsed.stylesheet}, "test://");
    
    const auto* s_body = find_styled(styled.root.get(), n_body);
    const auto* s_div = find_styled(styled.root.get(), n_div);
    const auto* s_span = find_styled(styled.root.get(), n_span);
    const auto* s_pout = find_styled(styled.root.get(), n_pout);
    const auto* s_pin = find_styled(styled.root.get(), n_pin);
    assert(s_body && s_div && s_span && s_pout && s_pin);
    
    // body sets the color; div inherits it
    assert(s_body->style.color.r == 10 && s_body->style.color.g == 20 &&
           s_body->style.color.b == 30);
    assert(s_div->style.color.r == 10);
    // `div span` descendant match: the span inside div gets red
    assert(s_span->style.color.r == 255 && s_span->style.color.g == 0);
    // `div > p` child match: only the p inside div gets bold
    assert(s_pin->style.font_weight == FontWeight::Bold);
    assert(s_pout->style.font_weight == FontWeight::Normal);
    // `p { color: green !important }` wins over the other color rules
    assert(s_pout->style.color.g == 128);
    assert(s_pin->style.color.g == 128);
    // border shorthand: `border: 2px solid blue`
    assert(s_div->style.border_width[0].value == 2);
    assert(s_div->style.border_style[0] == BorderStyle::Solid);
    assert(s_div->style.border_color[0].b == 255);
    // `margin: 0 auto` -> top 0px, right auto
    assert(s_div->style.margin[0].unit == LengthUnit::Px &&
           s_div->style.margin[0].value == 0);
    assert(s_div->style.margin[1].unit == LengthUnit::Auto);
    // Non-inherited properties must NOT leak from div to its children
    assert(s_span->style.border_width[0].value == 0);
    assert(s_span->style.border_style[0] == BorderStyle::None);
    assert(!s_span->style.background_color.has_value());
    
    std::cout << "  PASSED" << std::endl;
}

// Regression: `font-size: 1em` under a percentage-font-size ancestor used to
// resolve to 0px (em resolution read the percent parent as containing_width=0),
// rendering duckduckgo's links at ~0px. Percent bases must resolve against the
// parent's computed font size, and every level must end up in absolute px.
void test_font_size_resolution() {
    std::cout << "Testing font-size resolution (em/percent/rem chains)..." << std::endl;
    
    using namespace hound;
    auto doc = dom::make_document_ptr();
    auto html = dom::make_element_ptr("html");
    auto body = dom::make_element_ptr("body");
    auto em_link = dom::make_element_ptr("a");
    em_link->attributes.push_back({"class", "em"});
    auto pct = dom::make_element_ptr("a");
    pct->attributes.push_back({"class", "pct"});
    auto nested = dom::make_element_ptr("div");
    nested->attributes.push_back({"class", "outer"});
    auto inner = dom::make_element_ptr("p");
    inner->attributes.push_back({"class", "inner"});
    // Raw pointers captured before the unique_ptrs move; Node addresses
    // are stable.
    dom::Node* n_html = html.get();
    dom::Node* n_body = body.get();
    dom::Node* n_nested = nested.get();
    dom::Node* n_em = em_link.get();
    dom::Node* n_pct = pct.get();
    dom::Node* n_inner = inner.get();
    
    // Build bottom-up so each node is moved into its parent exactly once.
    nested->children.push_back(std::move(inner));
    body->children.push_back(std::move(em_link));
    body->children.push_back(std::move(pct));
    body->children.push_back(std::move(nested));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));
    
    n_em->parent = n_body;
    n_pct->parent = n_body;
    n_nested->parent = n_body;
    n_inner->parent = n_nested;
    n_body->parent = n_html;
    n_html->parent = doc.get();
    
    const char* css = R"CSS(
        body { font-size: 100%; }        /* percent base */
        .em   { font-size: 1em; }        /* was 0px before the fix */
        .pct  { font-size: 90%; }
        .outer { font-size: 2em; }       /* 32px */
        .inner { font-size: 1.5em; }     /* 1.5 * 32 = 48px */
    )CSS";
    
    parser::Parser p(css, "test://");
    auto parsed = p.parse();
    assert(parsed.errors.empty());
    
    resolver::ResolverConfig config;
    resolver::StyleResolver resolver(config);
    auto styled = resolver.resolve(doc.get(), {parsed.stylesheet}, "test://");
    
    const auto* s_em = find_styled(styled.root.get(), n_em);
    const auto* s_pct = find_styled(styled.root.get(), n_pct);
    const auto* s_inner = find_styled(styled.root.get(), n_inner);
    assert(s_em && s_pct && s_inner);
    
    // 1em under a 100% (16px) base -> 16px, never 0
    assert(s_em->style.font_size.unit == LengthUnit::Px);
    assert(s_em->style.font_size.value == 16);
    // 90% of the 16px base -> 14.4px (resolved, not left as a percent)
    assert(s_pct->style.font_size.unit == LengthUnit::Px);
    assert(s_pct->style.font_size.value > 14.0f && s_pct->style.font_size.value < 14.5f);
    // Nested em chain: 2em of 16px = 32px, then 1.5em of 32px = 48px
    assert(s_inner->style.font_size.value == 48);
    
    std::cout << "  PASSED" << std::endl;
}

// Regression: style="" attributes hold a bare declaration list; parsing them
// as full stylesheets silently dropped every inline style.
void test_inline_styles() {
    std::cout << "Testing inline style attributes..." << std::endl;
    
    using namespace hound;
    auto doc = dom::make_document_ptr();
    auto html = dom::make_element_ptr("html");
    auto body = dom::make_element_ptr("body");
    auto div = dom::make_element_ptr("div");
    div->attributes.push_back(
        {"style", "font-size: 20px; color: #ff0000; margin: 0 auto"});
    dom::Node* n_div = div.get();
    
    div->parent = body.get();
    body->parent = html.get();
    html->parent = doc.get();
    body->children.push_back(std::move(div));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));
    
    resolver::ResolverConfig config;
    resolver::StyleResolver resolver(config);
    auto styled = resolver.resolve(doc.get(), {}, "test://");
    
    const auto* s_div = find_styled(styled.root.get(), n_div);
    assert(s_div != nullptr);
    assert(s_div->style.font_size.unit == LengthUnit::Px);
    assert(s_div->style.font_size.value == 20);
    assert(s_div->style.color.r == 255 && s_div->style.color.g == 0 &&
           s_div->style.color.b == 0);
    assert(s_div->style.margin[0].unit == LengthUnit::Px &&
           s_div->style.margin[0].value == 0);
    assert(s_div->style.margin[1].unit == LengthUnit::Auto);
    
    std::cout << "  PASSED" << std::endl;
}

// Regression: real-world CSS (e.g. duckduckgo.com) contains values like
// `z-index: calc(...)`, `var(--x)`, and malformed colors that made the
// resolver throw std::invalid_argument from std::stof/std::stoi, terminating
// the page. These must be skipped/fallen back, never crash.
void test_hostile_css() {
    std::cout << "Testing hostile/malformed CSS does not crash..." << std::endl;
    
    using namespace hound;
    auto doc = dom::make_document_ptr();
    auto html = dom::make_element_ptr("html");
    auto body = dom::make_element_ptr("body");
    auto div = dom::make_element_ptr("div");
    dom::Node* n_div = div.get();
    
    div->parent = body.get();
    body->parent = html.get();
    html->parent = doc.get();
    body->children.push_back(std::move(div));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));
    
    const char* css = R"CSS(
        div {
            z-index: calc(2 + 1);
            z-index: var(--stack);
            color: #ggg;
            color: rgb(255, 0);
            background-color: #12g456;
            width: 100%;
            margin: 0 auto;
            border: 2px solid blue;
        }
    )CSS";
    
    parser::Parser p(css, "test://");
    auto parsed = p.parse();
    
    resolver::ResolverConfig config;
    resolver::StyleResolver resolver(config);
    // Must complete without throwing, even with the malformed values above.
    auto styled = resolver.resolve(doc.get(), {parsed.stylesheet}, "test://");
    
    const auto* s_div = find_styled(styled.root.get(), n_div);
    assert(s_div != nullptr);
    // Hostile z-index values are ignored -> default 0, not a crash/garbage.
    assert(s_div->style.z_index == 0);
    // `#ggg` / `#12g456` are invalid -> fall back to black, no throw.
    assert(s_div->style.color.r == 0 && s_div->style.color.g == 0 &&
           s_div->style.color.b == 0);
    // The well-formed declarations in the same block still apply.
    assert(s_div->style.width.unit == LengthUnit::Percent &&
           s_div->style.width.value == 100);
    assert(s_div->style.border_width[0].value == 2);
    
    std::cout << "  PASSED" << std::endl;
}

void test_resolver() {
    std::cout << "Testing style resolver..." << std::endl;
    
    // Build a simple DOM manually
    auto doc = hound::dom::make_document_ptr();
    auto html = hound::dom::make_element_ptr("html");
    auto body = hound::dom::make_element_ptr("body");
    body->attributes.push_back({"class", "content"});
    auto p = hound::dom::make_element_ptr("p");
    p->attributes.push_back({"id", "intro"});
    auto text = hound::dom::make_text_ptr("Hello world");
    p->children.push_back(std::move(text));
    body->children.push_back(std::move(p));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));
    
    // Set up parent pointers (normally done by parser)
    for (auto& child : doc->children) child->parent = doc.get();
    for (auto& child : doc->children[0]->children) child->parent = doc->children[0].get();
    for (auto& child : doc->children[0]->children[0]->children) child->parent = doc->children[0]->children[0].get();
    
    // Author stylesheet
    const char* css = R"CSS(
        body { color: #1a1a1a; font-size: 18px; margin: 1rem; }
        .content { background: #fafafa; }
        #intro { font-weight: 600; text-align: center; }
    )CSS";
    
    parser::Parser style_parser(css, "test://");
    auto parse_result = style_parser.parse();
    
    resolver::ResolverConfig config;
    config.root_font_size = 16.0f;
    config.default_font_family = "system-ui, sans-serif";
    
    resolver::StyleResolver resolver(config);
    auto styled = resolver.resolve(doc.get(), {parse_result.stylesheet}, "file:///test.html");
    
    std::cout << "  Styled tree built" << std::endl;
    std::cout << "  Root font size: " << styled.root->style.font_size.value << "px" << std::endl;
    std::cout << "  Body color: " << (int)styled.root->children[0]->style.color.r << ","
              << (int)styled.root->children[0]->style.color.g << ","
              << (int)styled.root->children[0]->style.color.b << std::endl;
    
    assert(styled.root != nullptr);
    assert(styled.root->children.size() == 1);  // html
    assert(styled.root->children[0]->children.size() == 1);  // body
    std::cout << "  PASSED" << std::endl;
}

void test_specificity() {
    std::cout << "Testing specificity calculation..." << std::endl;
    
    const char* css = R"CSS(
        div { color: red; }                    /* 0,0,1 */
        .class { color: blue; }                /* 0,1,0 */
        #id { color: green; }                  /* 1,0,0 */
        div.class { color: yellow; }           /* 0,1,1 */
        #id .class { color: purple; }          /* 1,1,0 */
        div#id.class { color: orange; }        /* 1,1,1 */
    )CSS";
    
    parser::Parser p(css, "test://");
    auto result = p.parse();
    
    for (const auto& rule : result.stylesheet.rules) {
        for (const auto& sel : rule.selectors) {
            std::cout << "  Selector: " << sel.raw << " specificity: " << sel.specificity << std::endl;
        }
    }
    
    // Check specificity values
    assert(result.stylesheet.rules[0].selectors[0].specificity == 1);      // div
    assert(result.stylesheet.rules[1].selectors[0].specificity == 100);    // .class
    assert(result.stylesheet.rules[2].selectors[0].specificity == 10000);  // #id
    assert(result.stylesheet.rules[3].selectors[0].specificity == 101);    // div.class
    assert(result.stylesheet.rules[4].selectors[0].specificity == 10100);  // #id .class
    assert(result.stylesheet.rules[5].selectors[0].specificity == 10101);  // div#id.class
    
    std::cout << "  PASSED" << std::endl;
}

int main() {
    std::cout << "=== CSS Engine Tests ===" << std::endl << std::endl;
    
    test_tokenizer();
    test_simple_stylesheet();
    test_media_query();
    test_font_face();
    test_specificity();
    test_cascade_and_matching();
    test_font_size_resolution();
    test_inline_styles();
    test_hostile_css();
    test_resolver();
    
    std::cout << std::endl << "=== ALL TESTS PASSED ===" << std::endl;
    return 0;
}