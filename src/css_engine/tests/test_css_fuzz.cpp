// Fuzz / robustness harness for the css_engine parser + resolver.
//
// Feeds mutated and random CSS to Parser::parse() and
// StyleResolver::resolve() (plus the inline style="" path) and asserts that
// neither throws, crashes, nor hangs. Deterministic by default (fixed seed) so
// a CI failure reproduces exactly; pass --seed N / --iterations N to explore.
// Run under ctest, which enforces a TIMEOUT as a hang backstop. Set
// HOUND_FUZZ_TRACE=1 to print each input's seed/iteration before processing
// (the last line then identifies a hanging input).
//
// Why this exists: real-world CSS (duckduckgo.com) crashed the resolver with an
// uncaught std::invalid_argument (z-index: calc(...)) and produced 0px fonts
// (em under a percent base) — see docs/FIXES.md. Both are the kind of bug a
// fuzzer should catch before a user does.

#include "parser/parser.h"
#include "resolver/resolver.h"
#include "node.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace hound::css;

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

// --- seed corpus: realistic CSS plus the known-hostile patterns -------------

const std::vector<std::string>& corpus() {
    static const std::vector<std::string> c = {
        "body { color: #333; font-size: 16px; margin: 0 auto; }",
        ".a > .b + .c ~ .d { display: flex; gap: 4px; }",
        "@media screen and (min-width: 768px) { .x { width: 50%; } }",
        "@font-face { font-family: 'F'; src: url('f.woff2') format('woff2'); }",
        "a:hover, a:focus { color: rgb(10, 20, 30); text-decoration: underline; }",
        "div { z-index: calc(2 + 1); z-index: var(--z); }",   // hostile: non-numeric z-index
        "p { color: #ggg; background: #12g456; }",            // hostile: bad hex
        "q { color: rgb(255, 0); }",                          // hostile: short rgb()
        "r { font-size: 1em; } s { font-size: 100%; }",       // em / percent font-size
        "t { border: 2px solid blue; margin: 0 auto; padding: 1px 2px 3px; }",
        "u[attr='v'], w[data-x^=pre] { list-style: square inside; }",
        "@keyframes spin { from { transform: rotate(0); } to { transform: rotate(360deg); } }",
        "v { flex: 1 1 auto; } x { float: left; clear: both; }",
        "/* c */ y { content: \"::before\"; } z { --custom: 10px; }",
        "broken { color: red",          // unclosed block
        "no-select { ",                  // unclosed
        "@media { ",                     // incomplete at-rule
        "!!! {{{ }}} !!!",              // symbol soup
        "color: red; margin: 0 auto",   // bare declaration list (inline-style shape)
        "",
    };
    return c;
}

// Byte pool for insertions / replacements.
const char* kPool =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
    " \t\n{}();:,>*+~.#@!%\"'/\\-=_|[]^$?&";

std::string mutate(const std::string& in, Rng& rng) {
    std::string s = in.empty() ? std::string("a:{};") : in;
    const int ops = 1 + static_cast<int>(rng.below(3));
    const std::size_t pool_len = std::strlen(kPool);
    for (int op = 0; op < ops && !s.empty(); ++op) {
        switch (rng.below(6)) {
            case 0: {  // delete a char
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size()));
                s.erase(i, 1);
                break;
            }
            case 1: {  // insert a pool char
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size() + 1));
                s.insert(i, 1, kPool[rng.below(static_cast<std::uint32_t>(pool_len))]);
                break;
            }
            case 2: {  // replace a char
                std::size_t i = rng.below(static_cast<std::uint32_t>(s.size()));
                s[i] = kPool[rng.below(static_cast<std::uint32_t>(pool_len))];
                break;
            }
            case 3: {  // truncate
                s.resize(rng.below(static_cast<std::uint32_t>(s.size())));
                break;
            }
            case 4: {  // duplicate a span
                if (s.size() >= 2) {
                    std::size_t a = rng.below(static_cast<std::uint32_t>(s.size() - 1));
                    std::size_t b = a + 1 + rng.below(static_cast<std::uint32_t>(s.size() - a));
                    s.insert(b, s.substr(a, b - a));
                }
                break;
            }
            case 5: {  // swap two chars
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
            s.push_back(static_cast<char>(rng.below(256)));  // arbitrary byte
        } else {
            s.push_back(kPool[rng.below(static_cast<std::uint32_t>(pool_len))]);
        }
    }
    return s;
}

// Touch the styled tree so resolver output is actually materialized.
void walk(const resolver::StyledNode* n, int& count) {
    if (!n) return;
    ++count;
    volatile float fs = n->style.font_size.value;  // force field access
    (void)fs;
    for (const auto& c : n->children) walk(c.get(), count);
}

}  // namespace

int main(int argc, char** argv) {
    std::uint64_t seed = 0x1234567890abcdefull;  // fixed default => reproducible
    int iterations = 5000;
    const bool trace = std::getenv("HOUND_FUZZ_TRACE") != nullptr;

    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = std::strtoull(argv[++i], nullptr, 10);
        } else if (!std::strcmp(argv[i], "--iterations") && i + 1 < argc) {
            iterations = std::atoi(argv[++i]);
            if (iterations < 1) iterations = 1;
        }
    }

    // --- fixed DOM for the resolver to walk ---------------------------------
    auto doc = hound::dom::make_document_ptr();
    auto html = hound::dom::make_element_ptr("html");
    auto body = hound::dom::make_element_ptr("body");
    auto card = hound::dom::make_element_ptr("div");
    card->attributes.push_back({"class", "card"});
    auto span = hound::dom::make_element_ptr("span");
    auto link = hound::dom::make_element_ptr("a");
    link->attributes.push_back({"href", "#"});
    auto probe = hound::dom::make_element_ptr("p");  // inline style="" probe

    hound::dom::Node* n_html = html.get();
    hound::dom::Node* n_body = body.get();
    hound::dom::Node* n_card = card.get();
    hound::dom::Node* n_probe = probe.get();

    card->children.push_back(std::move(span));
    card->children.push_back(std::move(link));
    body->children.push_back(std::move(card));
    body->children.push_back(std::move(probe));
    html->children.push_back(std::move(body));
    doc->children.push_back(std::move(html));

    n_card->parent = n_body;
    n_probe->parent = n_body;
    n_body->parent = n_html;
    n_html->parent = doc.get();
    for (auto& c : n_card->children) c->parent = n_card;

    // --- run -----------------------------------------------------------------
    Rng rng(seed);
    resolver::ResolverConfig config;
    resolver::StyleResolver resolver(config);  // reused; resolve() is read-only

    std::size_t failures = 0;
    std::size_t nodes_seen = 0;
    for (int it = 0; it < iterations; ++it) {
        std::string input;
        const std::uint32_t mode = rng.below(10);
        const std::uint32_t pick = rng.below(static_cast<std::uint32_t>(corpus().size()));
        if (mode < 6) {
            input = mutate(corpus()[pick], rng);
        } else if (mode < 8) {
            input = random_garbage(rng);
        } else {
            input = corpus()[pick];
        }

        if (trace) {
            std::fprintf(stderr, "fuzz seed=%llu iter=%d mode=%u len=%zu\n",
                         static_cast<unsigned long long>(seed), it, mode, input.size());
            std::fflush(stderr);
        }

        // Exercise the inline style="" path with the same input.
        n_probe->attributes.clear();
        n_probe->attributes.push_back({"style", input});

        try {
            parser::Parser p(input, "fuzz://");
            auto result = p.parse();
            auto styled = resolver.resolve(doc.get(), {result.stylesheet}, "fuzz://");
            int count = 0;
            walk(styled.root.get(), count);
            nodes_seen += static_cast<std::size_t>(count);
        } catch (const std::exception& e) {
            std::fprintf(stderr,
                         "FUZZ FAILURE: seed=%llu iter=%d exception: %s\nINPUT:\n%s\n---\n",
                         static_cast<unsigned long long>(seed), it, e.what(), input.c_str());
            if (++failures >= 5) break;  // bail after a few; don't spam
        } catch (...) {
            std::fprintf(stderr,
                         "FUZZ FAILURE: seed=%llu iter=%d unknown exception\nINPUT:\n%s\n---\n",
                         static_cast<unsigned long long>(seed), it, input.c_str());
            if (++failures >= 5) break;
        }
    }

    if (failures) {
        std::fprintf(stderr, "fuzz: %zu failure(s), seed=%llu\n",
                     failures, static_cast<unsigned long long>(seed));
        return 1;
    }
    std::printf("fuzz: %d iterations (seed=%llu), %zu styled nodes visited, 0 failures\n",
                iterations, static_cast<unsigned long long>(seed), nodes_seen);
    return 0;
}