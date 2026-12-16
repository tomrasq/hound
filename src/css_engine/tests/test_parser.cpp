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
    test_resolver();
    
    std::cout << std::endl << "=== ALL TESTS PASSED ===" << std::endl;
    return 0;
}