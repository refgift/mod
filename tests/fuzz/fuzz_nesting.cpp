#include "fuzz_harness.hpp"

#include "model/document.hpp"
#include "view/nesting.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

bool is_delim(char c) noexcept {
    return c == '(' || c == ')' || c == '{' || c == '}' || c == '[' || c == ']';
}

char matching_delim(char c) noexcept {
    switch (c) {
        case '(': return ')';
        case ')': return '(';
        case '{': return '}';
        case '}': return '{';
        case '[': return ']';
        case ']': return '[';
        default: return '\0';
    }
}

mod::SyntaxProfile rand_profile(mod::fuzz::Rng& rng) noexcept {
    return rng.pick<mod::SyntaxProfile>({
        mod::SyntaxProfile::CLike,
        mod::SyntaxProfile::Lisp,
        mod::SyntaxProfile::Hash,
        mod::SyntaxProfile::Generic,
    });
}

} // namespace

MOD_FUZZ(nesting, "NestingCache incremental equivalence and find_matching_delim involution") {
    auto& rng = ctx.rng;
    mod::Document doc;
    mod::NestingCache cache;
    mod::SyntaxProfile profile = rand_profile(rng);

    // Seed initial multi-line document
    const std::size_t init_lines = rng.range(1, 14);
    std::string init_text;
    for (std::size_t i = 0; i < init_lines; ++i) {
        init_text.append(rng.code_line(profile, 20));
        if (i + 1 < init_lines) {
            init_text.push_back('\n');
        }
    }
    (void)doc.insert_text({0, 0}, init_text);

    const std::size_t rounds = std::max<std::size_t>(1, ctx.steps / 5);
    for (std::size_t step = 0; step < rounds; ++step) {
        // Apply a random mutation (or profile change) and invalidate cache properly
        const std::size_t op = rng.range(0, 99);
        if (op < 45) {
            const std::size_t ln = rng.range(0, doc.line_count() - 1);
            const std::size_t col = rng.range(0, doc.line_length(ln));
            std::string ins = rng.code_line(profile, 14);
            if (rng.chance(1, 3) && doc.line_count() < 40) {
                ins.push_back('\n');
                ins.append(rng.code_line(profile, 10));
            }
            (void)doc.insert_text({ln, col}, ins);
            cache.invalidate_from(ln);
        } else if (op < 80) {
            const std::size_t l1 = rng.range(0, doc.line_count() - 1);
            const std::size_t l2 = rng.range(0, doc.line_count() - 1);
            const mod::Position a{l1, rng.range(0, doc.line_length(l1))};
            const mod::Position b{l2, rng.range(0, doc.line_length(l2))};
            (void)doc.erase_range(a, b);
            cache.invalidate_from(std::min(l1, l2));
        } else if (op < 92) {
            profile = rand_profile(rng);
        } else {
            cache.clear();
        }

        // Query lines in random order via cache to exercise sparse/out-of-order fill
        const std::size_t nlines = doc.line_count();
        std::vector<std::size_t> order(nlines);
        for (std::size_t i = 0; i < nlines; ++i) {
            order[i] = i;
        }
        for (std::size_t i = nlines; i > 1; --i) {
            const std::size_t j = rng.range(0, i - 1);
            std::swap(order[i - 1], order[j]);
        }

        // Compute ground-truth full rescan from line 0
        std::vector<mod::LineHighlights> expected(nlines);
        mod::NestingState fresh_state;
        for (std::size_t i = 0; i < nlines; ++i) {
            expected[i] = mod::scan_line(doc.line_text(i), profile, fresh_state);
        }

        for (const std::size_t ln : order) {
            const mod::LineHighlights cached = cache.highlight_line(doc, ln, profile);
            FUZZ_CHECK(cached.marks == expected[ln].marks,
                       "NestingCache marks differ from full rescan");

            // Marks must be strictly ascending by byte offset and in bounds
            const std::size_t line_len = doc.line_length(ln);
            for (std::size_t m = 0; m < cached.marks.size(); ++m) {
                FUZZ_CHECK(cached.marks[m].first < line_len, "highlight mark offset out of bounds");
                if (m > 0) {
                    FUZZ_CHECK(cached.marks[m - 1].first < cached.marks[m].first,
                               "highlight marks not strictly sorted");
                }
                FUZZ_CHECK_EQ(cached.at(cached.marks[m].first), cached.marks[m].second,
                              "LineHighlights::at lookup mismatch");
            }
        }

        // Test find_matching_delim symmetry (involution) on sampled positions
        for (int probe_i = 0; probe_i < 6; ++probe_i) {
            const std::size_t ln = rng.range(0, nlines - 1);
            const std::string text = doc.line_text(ln);
            const std::size_t col = rng.range(0, text.size());
            const mod::Position cursor{ln, col};

            // Determine the actual delimiter position that find_matching_delim probes
            std::optional<mod::Position> actual_probe;
            if (col < text.size() && is_delim(text[col])) {
                actual_probe = cursor;
            } else if (col > 0 && is_delim(text[col - 1])) {
                actual_probe = mod::Position{ln, col - 1};
            }

            const auto match = mod::find_matching_delim(doc, cursor, profile);
            if (!actual_probe) {
                FUZZ_CHECK(!match.has_value(), "find_matching_delim matched non-delimiter");
                continue;
            }
            if (match) {
                FUZZ_CHECK(match->line < nlines, "match line out of bounds");
                const std::string mline = doc.line_text(match->line);
                FUZZ_CHECK(match->col < mline.size(), "match col out of bounds");
                FUZZ_CHECK(!(*match == *actual_probe), "delimiter matched itself");

                const char src_ch = text[actual_probe->col];
                const char dst_ch = mline[match->col];
                FUZZ_CHECK_EQ(dst_ch, matching_delim(src_ch),
                              "matched delimiter is not complementary");

                const auto back = mod::find_matching_delim(doc, *match, profile);
                FUZZ_CHECK(back.has_value(), "find_matching_delim not symmetric (reverse returned nullopt)");
                FUZZ_CHECK(*back == *actual_probe, "find_matching_delim involution failed");
            }
        }

        ++ctx.ops;
    }
}
