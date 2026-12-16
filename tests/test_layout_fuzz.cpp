// Fuzz / robustness harness for the layout pipeline: layout::build (parse →
// resolve → bridge → style pass) and layout_boxes (geometry), driven by mutated
// and random CSS over a rich fixed DOM. Asserts nothing throws, crashes, or
// hangs. Deterministic by default (fixed seed); --seed / --iterations explore.
// Run under ctest (TIMEOUT is the hang backstop); HOUND_FUZZ_TRACE=1 traces.
//
// Complements test_css_fuzz (which stops at the resolver). This one exercises
// the css_style_from_resolver bridge in src/layout/document_layout.cpp and the
// box-tree passes — the integration surface where computed styles become
// geometry. See docs/HORIZON.md (A.3) and docs/FIXES.md.

#include "layout/document_layout.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace hound;

namespace {

// --- deterministic PRNG (splitmix64) ----------------------------------------

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed)
        : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    std::uint64_t next() {
        s += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    std::uint32_t below(std::uint32_t n) {
        return n ? static_cast<std::uint32_t>(next() % n) : 0;
    }
};

// --- seed corpus: layout-affecting CSS plus known-hostile patterns ----------

const std::vector<std::string>& corpus() {
    static const std::vector<std::string> c = {
        "div { display: flex; justify-content: space-between; align-items: center; gap: 8px; }",
        "body { margin: 0 auto; padding: 10px; font-size: 16px; }",
        "#main > p { text-align: center; width: 50%; }",
        ".card { border: 2px solid blue; background: #fafafa; }",
        "ul { list-style: square; } li { margin-left: 20px; }",
        "img { width: 100px; height: auto; display: block; }",
        "a { color: #00e; text-decoration: underline; float: left; }",
        "h1 { font-size: 2em; margin: 0.67em 0; }",
        "blockquote { margin: 1em 40px; }",
        ".flex > div { flex: 1 1 auto; min-width: 0; }",
        // hostile / degenerate
        "div { display: none; }",
        "p { position: absolute; top: calc(1px); z-index: var(--z); }",
        "span { font-size: 1em; } q { font-size: 100%; }",
        "r { width: 50%; height: 50%; margin: 0 auto; padding: 1px 2px; }",
        "s { display: inline-block; overflow: hidden; }",
        "broken { display: ",
        "t { margin: ",
        "{{{",
        "!!!",
        "",
    };
    return c;
}

const char* kPool =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
    " \t\n{}();:,>*+~.#@!%\"'/\\-=_|[]^$?&";

std::string mutate(const std::string& in, Rng& rng) {
    std::string s = in.empty() ? std::string("a:{};") : in;
    const int ops = 1 + static_cast<int>(rng.below(3));
    const std::size_t pool_len = std::strlen(kPool);
    for (int op = 0; op < ops && !s.empty(); ++op) {
        switch (rng.below(6)) {
            case 0: {
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size()));
                s.erase(i, 1);
                break;
            }
            case 1: {
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size() + 1));
                s.insert(i, 1, kPool[rng.below(static_cast<std::uint32_t>(pool_len))]);
                break;
            }
            case 2: {
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size()));
                s[i] = kPool[rng.below(static_cast<std::uint32_t>(pool_len))];
                break;
            }
            case 3: {
                s.resize(rng.below(static_cast<std::uint32_t>(s.size())));
                break;
            }
            case 4: {
                if (s.size() >= 2) {
                    std::size_t a = rng.below(static_cast<std::uint32_t>(s.size() - 1));
                    std::size_t b = a + 1 + rng.below(static_cast<std::uint32_t>(s.size() - a));
                    s.insert(b, s.substr(a, b - a));
                }
                break;
            }
            case 5: {
                if (s.size() >= 2) {
                    std::size_t a = rng.below(static_cast<std::uint32_t>(s.size()));
                    std::size_t b = rng.below(static_cast<std::uint32_t>(s.size()));
                    std::swap(s[a], s[b]);
                }
                break;
            }
        }
    }
    return s;
}

std::string random_garbage(Rng& rng) {
    std::string s;
    const std::size_t n = rng.below(64);
    const std::size_t pool_len = std::strlen(kPool);
    for (std::size_t i = 0; i < n; ++i) {
        if (rng.below(8) == 0) {
            s.push_back(static_cast<char>(rng.below(256)));
        } else {
            s.push_back(kPool[rng.below(static_cast<std::uint32_t>(pool_len))]);
        }
    }
    return s;
}

// --- a rich fixed DOM exercising the box-tree passes ------------------------

void set_parents(dom::Node& n) {
    for (auto& c : n.children) {
        c->parent = &n;
        set_parents(*c);
    }
}

std::unique_ptr<dom::Node> build_rich_dom() {
    auto doc = dom::make_document_ptr();
    auto html = dom::make_element_ptr("html");
    auto head = dom::make_element_ptr("head");
    auto title = dom::make_element_ptr("title");
    title->children.push_back(dom::make_text_ptr("T"));
    auto body = dom::make_element_ptr("body");

    auto main_div = dom::make_element_ptr("div");
    main_div->attributes.push_back({"id", "main"});
    main_div->attributes.push_back({"class", "card"});

    auto h1 = dom::make_element_ptr("h1");
    h1->children.push_back(dom::make_text_ptr("Heading"));

    auto p = dom::make_element_ptr("p");
    p->children.push_back(dom::make_text_ptr("Text "));
    auto a = dom::make_element_ptr("a");
    a->attributes.push_back({"href", "#"});
    auto span = dom::make_element_ptr("span");
    span->children.push_back(dom::make_text_ptr("link"));
    a->children.push_back(std::move(span));
    p->children.push_back(std::move(a));

    auto ul = dom::make_element_ptr("ul");
    for (int i = 0; i < 3; ++i) {
        auto li = dom::make_element_ptr("li");
        li->children.push_back(dom::make_text_ptr("item"));
        ul->children.push_back(std::move(li));
    }

    auto img = dom::make_element_ptr("img");
    img->attributes.push_back({"src", "x.png"});
    img->attributes.push_back({"alt", "X"});

    auto flex = dom::make_element_ptr("div");
    flex->attributes.push_back({"class", "flex"});
    auto fa = dom::make_element_ptr("div");
    fa->children.push_back(dom::make_text_ptr("a"));
    auto fb = dom::make_element_ptr("div");
    fb->children.push_back(dom::make_text_ptr("b"));
    flex->children.push_back(std::move(fa));
    flex->children.push_back(std::move(fb));

    auto bq = dom::make_element_ptr("blockquote");
    bq->children.push_back(dom::make_text_ptr("quoted"));

    main_div->children.push_back(std::move(h1));
    main_div->children.push_back(std::move(p));
    main_div->children.push_back(std::move(ul));
    main_div->children.push_back(std::move(img));
    main_div->children.push_back(std::move(flex));
    main_div->children.push_back(std::move(bq));

    body->children.push_back(std::move(main_div));
    head->children.push_back(std::move(title));
    html->children.push_back(std::move(head));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));

    set_parents(*doc);
    return doc;
}

void walk_boxes(const layout::Box& b, long& count) {
    ++count;
    volatile int fs = b.style.font_size_px.value_or(0);
    (void)fs;
    volatile int d = static_cast<int>(b.display);
    (void)d;
    volatile int lb = static_cast<int>(b.line_boxes.size());
    (void)lb;
    for (const auto& c : b.children) walk_boxes(*c, count);
}

}  // namespace

int main(int argc, char** argv) {
    std::uint64_t seed = 0xC0FFEE0000DEADull;  // fixed default => reproducible
    int iterations = 2000;
    const bool trace = std::getenv("HOUND_FUZZ_TRACE") != nullptr;

    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = std::strtoull(argv[++i], nullptr, 10);
        } else if (!std::strcmp(argv[i], "--iterations") && i + 1 < argc) {
            iterations = std::atoi(argv[++i]);
            if (iterations < 1) iterations = 1;
        }
    }

    auto doc = build_rich_dom();

    // Stub font metrics so layout_boxes stays font-agnostic and never sees a
    // zero/negative size (which could loop). Bounded to be safe.
    layout::InlineMetrics metrics;
    metrics.width = [](const layout::Box&, std::string_view text) -> int {
        int w = static_cast<int>(text.size()) * 8;
        return w < 1 ? 1 : (w > 100000 ? 100000 : w);
    };
    metrics.line_height = [](const layout::Box& box) -> int {
        int fs = box.style.font_size_px.value_or(16);
        int lh = fs > 0 ? fs + 4 : 20;
        return lh < 1 ? 1 : (lh > 1000 ? 1000 : lh);
    };

    Rng rng(seed);
    std::size_t failures = 0;
    long boxes_seen = 0;

    for (int it = 0; it < iterations; ++it) {
        std::string input;
        const std::uint32_t mode = rng.below(10);
        const std::uint32_t pick =
            rng.below(static_cast<std::uint32_t>(corpus().size()));
        if (mode < 6) {
            input = mutate(corpus()[pick], rng);
        } else if (mode < 8) {
            input = random_garbage(rng);
        } else {
            input = corpus()[pick];
        }

        if (trace) {
            std::fprintf(stderr, "layout-fuzz seed=%llu iter=%d mode=%u len=%zu\n",
                         static_cast<unsigned long long>(seed), it, mode,
                         input.size());
            std::fflush(stderr);
        }

        try {
            auto dl = layout::build(*doc, {input});       // parse→resolve→bridge→style
            layout::layout_boxes(dl.root, 800, metrics);  // geometry pass
            long count = 0;
            walk_boxes(dl.root, count);
            boxes_seen += count;
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                         "LAYOUT-FUZZ FAILURE: seed=%llu iter=%d exception: %s\nINPUT:\n%s\n---\n",
                         static_cast<unsigned long long>(seed), it, e.what(),
                         input.c_str());
            if (++failures >= 5) break;
        } catch (...) {
            std::fprintf(stderr,
                         "LAYOUT-FUZZ FAILURE: seed=%llu iter=%d unknown exception\nINPUT:\n%s\n---\n",
                         static_cast<unsigned long long>(seed), it, input.c_str());
            if (++failures >= 5) break;
        }
    }

    if (failures) {
        std::fprintf(stderr, "layout-fuzz: %zu failure(s), seed=%llu\n",
                     failures, static_cast<unsigned long long>(seed));
        return 1;
    }
    std::printf("layout-fuzz: %d iterations (seed=%llu), %ld boxes visited, 0 failures\n",
                iterations, static_cast<unsigned long long>(seed), boxes_seen);
    return 0;
}