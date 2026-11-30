#include "fuzz_harness.hpp"

#include "model/document.hpp"
#include "model/gap_buffer.hpp"
#include "model/safety.hpp"
#include "util/utf8.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace {

// Reference flat-string helpers for Document differential oracle.
struct FlatLines {
    std::vector<std::string> lines{1};

    [[nodiscard]] mod::Position clamp(mod::Position p) const noexcept {
        if (lines.empty()) {
            return {0, 0};
        }
        if (p.line >= lines.size()) {
            return {lines.size() - 1, lines.back().size()};
        }
        p.col = std::min(p.col, lines[p.line].size());
        return p;
    }

    [[nodiscard]] std::size_t to_flat_offset(mod::Position p) const noexcept {
        p = clamp(p);
        std::size_t off = 0;
        for (std::size_t i = 0; i < p.line; ++i) {
            off += lines[i].size() + 1; // + '\n'
        }
        return off + p.col;
    }

    [[nodiscard]] mod::Position from_flat_offset(std::size_t off) const noexcept {
        std::size_t rem = off;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (rem <= lines[i].size()) {
                return {i, rem};
            }
            rem -= lines[i].size() + 1;
        }
        return {lines.size() - 1, lines.back().size()};
    }

    [[nodiscard]] std::string all_text() const {
        std::string out;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            out.append(lines[i]);
            if (i + 1 < lines.size()) {
                out.push_back('\n');
            }
        }
        return out;
    }

    void rebuild_from_flat(std::string_view flat) {
        lines.clear();
        std::size_t start = 0;
        while (true) {
            const std::size_t nl = flat.find('\n', start);
            if (nl == std::string_view::npos) {
                lines.emplace_back(flat.substr(start));
                break;
            }
            lines.emplace_back(flat.substr(start, nl - start));
            start = nl + 1;
        }
        if (lines.empty()) {
            lines.emplace_back();
        }
    }

    mod::Position insert_text(mod::Position pos, std::string_view text) {
        pos = clamp(pos);
        std::string flat = all_text();
        const std::size_t off = to_flat_offset(pos);
        flat.insert(off, text);
        rebuild_from_flat(flat);
        return from_flat_offset(off + text.size());
    }

    std::string erase_range(mod::Position a, mod::Position b) {
        a = clamp(a);
        b = clamp(b);
        if (b < a) {
            std::swap(a, b);
        }
        std::string flat = all_text();
        const std::size_t oa = to_flat_offset(a);
        const std::size_t ob = to_flat_offset(b);
        std::string removed = flat.substr(oa, ob - oa);
        flat.erase(oa, ob - oa);
        rebuild_from_flat(flat);
        return removed;
    }

    [[nodiscard]] std::string range_text(mod::Position a, mod::Position b) const {
        a = clamp(a);
        b = clamp(b);
        if (b < a) {
            std::swap(a, b);
        }
        const std::string flat = all_text();
        const std::size_t oa = to_flat_offset(a);
        const std::size_t ob = to_flat_offset(b);
        return flat.substr(oa, ob - oa);
    }
};

} // namespace

MOD_FUZZ(gap_buffer, "Differential oracle: GapBuffer vs std::string") {
    auto& rng = ctx.rng;
    std::string ref = rng.chance(1, 3) ? std::string{} : rng.raw_bytes(64);
    mod::GapBuffer gb(ref);

    for (std::size_t step = 0; step < ctx.steps; ++step) {
        const std::size_t op = rng.range(0, 99);

        if (op < 25) {
            // Insert single char (including out-of-bounds pos clamping)
            const std::size_t pos = rng.chance(1, 10) ? (ref.size() + rng.range(0, 8))
                                                      : rng.range(0, ref.size());
            const char ch = static_cast<char>(rng.range(0, 255));
            gb.insert(pos, ch);
            ref.insert(std::min(pos, ref.size()), 1, ch);
        } else if (op < 55) {
            // Insert string (bounded so single buffer stays fast)
            const std::size_t max_add = (ref.size() > 4096) ? 16u : 128u;
            const std::size_t pos = rng.chance(1, 10) ? (ref.size() + rng.range(0, 8))
                                                      : rng.range(0, ref.size());
            const std::string chunk = rng.raw_bytes(max_add);
            gb.insert(pos, chunk);
            ref.insert(std::min(pos, ref.size()), chunk);
        } else if (op < 80) {
            // Erase range (including zero count and past-end counts)
            const std::size_t pos = rng.chance(1, 10) ? (ref.size() + rng.range(0, 8))
                                                      : rng.range(0, ref.size());
            const std::size_t count = rng.range(0, ref.size() + 8);
            gb.erase(pos, count);
            if (pos < ref.size() && count > 0) {
                ref.erase(pos, std::min(count, ref.size() - pos));
            }
        } else if (op < 92) {
            // split_off: verify both left and tail halves
            const std::size_t pos = rng.chance(1, 10) ? (ref.size() + rng.range(0, 4))
                                                      : rng.range(0, ref.size());
            const std::size_t clamped = std::min(pos, ref.size());
            const std::string expected_left = ref.substr(0, clamped);
            const std::string expected_tail = ref.substr(clamped);

            mod::GapBuffer tail = gb.split_off(pos);
            FUZZ_CHECK_EQ(gb.to_string(), expected_left, "split_off left mismatch");
            FUZZ_CHECK_EQ(tail.to_string(), expected_tail, "split_off tail mismatch");

            if (rng.chance(1, 2)) {
                ref = expected_left;
            } else {
                gb = std::move(tail);
                ref = expected_tail;
            }
        } else {
            // append_range_to verification (including pre-populated out buffer)
            const std::size_t pos = rng.range(0, ref.size() + 4);
            const std::size_t count = rng.range(0, ref.size() + 4);
            std::string actual = "prefix:";
            std::string expected = "prefix:";
            gb.append_range_to(pos, count, actual);
            if (pos < ref.size() && count > 0) {
                expected.append(ref, pos, std::min(count, ref.size() - pos));
            }
            FUZZ_CHECK_EQ(actual, expected, "append_range_to mismatch");
        }

        // Core invariants
        FUZZ_CHECK_EQ(gb.size(), ref.size(), "size mismatch");
        FUZZ_CHECK_EQ(gb.empty(), ref.empty(), "empty mismatch");
        FUZZ_CHECK(gb.capacity_bytes() >= gb.size(), "capacity < size");

        std::string appended;
        gb.append_to(appended);
        FUZZ_CHECK_EQ(appended, ref, "append_to mismatch");
        FUZZ_CHECK_EQ(gb.to_string(), ref, "to_string mismatch");

        // Spot-check random indices via at()
        if (!ref.empty()) {
            for (int k = 0; k < 4; ++k) {
                const std::size_t idx = rng.range(0, ref.size() - 1);
                FUZZ_CHECK_EQ(gb.at(idx), ref[idx], "at() mismatch");
            }
        }
        ++ctx.ops;
    }
}

MOD_FUZZ(document, "Differential oracle: Document vs flat string line model") {
    auto& rng = ctx.rng;
    mod::Document doc;
    FlatLines ref;

    auto rand_pos = [&]() -> mod::Position {
        if (rng.chance(1, 10)) {
            // Deliberately out-of-bounds to test clamping
            return {rng.range(0, ref.lines.size() + 3), rng.range(0, 64)};
        }
        const std::size_t ln = rng.range(0, ref.lines.size() - 1);
        const std::size_t col = rng.range(0, ref.lines[ln].size());
        return {ln, col};
    };

    for (std::size_t step = 0; step < ctx.steps; ++step) {
        const std::size_t op = rng.range(0, 99);

        if (op < 55) {
            const mod::Position pos = rand_pos();
            const std::size_t max_chars = (ref.lines.size() > 80) ? 12u : 48u;
            const std::string text = rng.utf8_text(max_chars, true);
            const mod::Position actual_end = doc.insert_text(pos, text);
            const mod::Position expected_end = ref.insert_text(pos, text);
            FUZZ_CHECK(actual_end == expected_end, "insert_text end position mismatch");
        } else if (op < 90) {
            const mod::Position a = rand_pos();
            const mod::Position b = rand_pos();
            const std::string actual_removed = doc.erase_range(a, b);
            const std::string expected_removed = ref.erase_range(a, b);
            FUZZ_CHECK_EQ(actual_removed, expected_removed, "erase_range removed text mismatch");
        } else {
            const mod::Position a = rand_pos();
            const mod::Position b = rand_pos();
            FUZZ_CHECK_EQ(doc.range_text(a, b), ref.range_text(a, b), "range_text mismatch");
            FUZZ_CHECK(doc.clamp(a) == ref.clamp(a), "clamp mismatch");
        }

        // Verify full structural invariants
        FUZZ_CHECK(doc.line_count() >= 1, "document must always have >= 1 line");
        FUZZ_CHECK_EQ(doc.line_count(), ref.lines.size(), "line_count mismatch");

        const std::string expected_all = ref.all_text();
        FUZZ_CHECK_EQ(doc.all_text(), expected_all, "all_text mismatch");

        for (std::size_t i = 0; i < ref.lines.size(); ++i) {
            FUZZ_CHECK_EQ(doc.line_length(i), ref.lines[i].size(), "line_length mismatch");
            const std::string lt = doc.line_text(i);
            FUZZ_CHECK_EQ(lt, ref.lines[i], "line_text mismatch");
            FUZZ_CHECK(lt.find('\n') == std::string::npos, "line contains embedded newline");
        }

        if (step % 8 == 0) {
            const auto fp_doc = mod::safety::fingerprint_document(doc);
            const auto fp_txt = mod::safety::fingerprint_text(expected_all);
            FUZZ_CHECK(fp_doc == fp_txt, "fingerprint_document != fingerprint_text");
        }
        ++ctx.ops;
    }
}

MOD_FUZZ(utf8, "UTF-8 codec roundtrip, arbitrary-byte safety, and visual column invariants") {
    auto& rng = ctx.rng;

    // 1. Valid and invalid codepoint encode/decode round-trip
    static constexpr std::array<char32_t, 16> kBoundaryCps = {
        0x0000, 0x0001, 0x0009, 0x007F, 0x0080, 0x07FF, 0x0800, 0xD7FF,
        0xD800, 0xDFFF, 0xE000, 0xFFFD, 0xFFFF, 0x10000, 0x10FFFF, 0x110000
    };
    for (std::size_t i = 0; i < 32; ++i) {
        char32_t cp = 0;
        if (i < kBoundaryCps.size()) {
            cp = kBoundaryCps[i];
        } else if (rng.chance(1, 5)) {
            // Random full 24-bit space including surrogates and out-of-range
            cp = static_cast<char32_t>(rng.range(0, 0x150000));
        } else {
            cp = rng.random_codepoint();
        }
        const std::string enc = mod::utf8::encode_one(cp);
        FUZZ_CHECK(!enc.empty() && enc.size() <= 4, "encoded UTF-8 length out of range");

        const auto [dec_cp, dec_len] = mod::utf8::decode(enc, 0);
        FUZZ_CHECK_EQ(dec_len, enc.size(), "decoded byte length != encoded length");
        const bool is_valid_scalar = (cp <= 0x10FFFF) && !(cp >= 0xD800 && cp <= 0xDFFF);
        if (is_valid_scalar) {
            FUZZ_CHECK_EQ(dec_cp, cp, "valid codepoint did not round-trip");
        } else {
            FUZZ_CHECK_EQ(dec_cp, U'\uFFFD', "invalid codepoint did not encode to U+FFFD");
        }

        const int w = mod::utf8::codepoint_width(dec_cp);
        FUZZ_CHECK(w >= 0 && w <= 2, "codepoint_width must be 0, 1, or 2");
        ++ctx.ops;
    }

    // 2. Valid UTF-8 string: forward decode boundaries == reversed prev_char boundaries
    {
        const std::string valid = rng.utf8_text(80, false);
        std::vector<std::size_t> fwd;
        std::size_t pos = 0;
        while (pos < valid.size()) {
            fwd.push_back(pos);
            const auto [cp, len] = mod::utf8::decode(valid, pos);
            (void)cp;
            FUZZ_CHECK(len >= 1 && pos + len <= valid.size(), "invalid forward step on valid UTF-8");
            FUZZ_CHECK_EQ(mod::utf8::char_len(valid, pos), len, "char_len != decode().second");
            pos += len;
        }
        FUZZ_CHECK_EQ(pos, valid.size(), "forward walk did not end at size");

        std::vector<std::size_t> bwd;
        pos = valid.size();
        while (pos > 0) {
            const std::size_t prev = mod::utf8::prev_char(valid, pos);
            FUZZ_CHECK(prev < pos, "prev_char did not strictly decrease");
            bwd.push_back(prev);
            pos = prev;
        }
        std::reverse(bwd.begin(), bwd.end());
        FUZZ_CHECK(fwd == bwd, "prev_char boundaries do not match forward UTF-8 boundaries");

        // snap_to_boundary must always produce a valid UTF-8 boundary <= offset
        for (std::size_t off = 0; off <= valid.size() + 3; ++off) {
            const std::size_t snapped = mod::utf8::snap_to_boundary(valid, off);
            FUZZ_CHECK(snapped <= std::min(off, valid.size()), "snap_to_boundary exceeded offset");
            const bool on_b = (snapped == valid.size()) ||
                              std::binary_search(fwd.begin(), fwd.end(), snapped);
            FUZZ_CHECK(on_b, "snap_to_boundary landed mid-codepoint");
            FUZZ_CHECK_EQ(mod::utf8::snap_to_boundary(valid, snapped), snapped,
                          "snap_to_boundary is not idempotent");
        }

        // Monotonicity of visual_column and byte_offset_for_visual_col
        const int tab_width = rng.pick<int>({-2, 0, 1, 2, 4, 8});
        int prev_vcol = 0;
        for (const std::size_t boundary : fwd) {
            const int vc = mod::utf8::visual_column(valid, boundary, tab_width);
            FUZZ_CHECK(vc >= prev_vcol, "visual_column decreased across boundaries");
            prev_vcol = vc;
        }
        const int max_vcol = mod::utf8::visual_column(valid, valid.size(), tab_width);
        FUZZ_CHECK(max_vcol >= prev_vcol, "visual_column at end decreased");

        std::size_t prev_off = 0;
        for (int target = -2; target <= max_vcol + 4; ++target) {
            const std::size_t off = mod::utf8::byte_offset_for_visual_col(valid, target, tab_width);
            FUZZ_CHECK(off <= valid.size(), "byte_offset_for_visual_col out of bounds");
            FUZZ_CHECK(off >= prev_off, "byte_offset_for_visual_col decreased");
            prev_off = off;
            // Must land on a valid UTF-8 boundary (either in fwd or == size)
            const bool on_boundary = (off == valid.size()) ||
                                     std::binary_search(fwd.begin(), fwd.end(), off);
            FUZZ_CHECK(on_boundary, "byte_offset_for_visual_col landed mid-codepoint");
            const int landed_vc = mod::utf8::visual_column(valid, off, tab_width);
            FUZZ_CHECK(landed_vc <= std::max(0, target), "landed visual_column exceeds target");
        }
        ++ctx.ops;
    }

    // 3. Arbitrary / corrupted byte buffers must never hang, crash, or read OOB
    for (int trial = 0; trial < 8; ++trial) {
        const std::string junk = rng.raw_bytes(96);
        std::size_t pos = 0;
        std::size_t steps = 0;
        while (pos < junk.size()) {
            const auto [cp, len] = mod::utf8::decode(junk, pos);
            (void)cp;
            FUZZ_CHECK(len >= 1 && len <= 4, "decode step out of [1,4]");
            FUZZ_CHECK(pos + len <= junk.size(), "decode stepped past end");
            pos += len;
            ++steps;
            FUZZ_CHECK(steps <= junk.size(), "forward decode loop exceeded length");
        }
        FUZZ_CHECK_EQ(mod::utf8::decode(junk, junk.size()).second, 0u, "decode at end != 0");
        FUZZ_CHECK_EQ(mod::utf8::decode(junk, junk.size() + 5).second, 0u, "decode past end != 0");

        pos = junk.size() + rng.range(0, 4);
        steps = 0;
        while (pos > 0) {
            const std::size_t prev = mod::utf8::prev_char(junk, pos);
            FUZZ_CHECK(prev < std::min(pos, junk.size()) || junk.empty(), "prev_char did not shrink");
            if (junk.empty()) {
                FUZZ_CHECK_EQ(prev, 0u, "prev_char on empty string != 0");
                break;
            }
            pos = prev;
            ++steps;
            FUZZ_CHECK(steps <= junk.size() + 1, "prev_char loop exceeded length");
        }

        const int tw = rng.pick<int>({-1, 0, 1, 4, 8});
        const int vc = mod::utf8::visual_column(junk, rng.range(0, junk.size() + 4), tw);
        FUZZ_CHECK(vc >= 0, "visual_column negative on arbitrary bytes");
        const std::size_t bo = mod::utf8::byte_offset_for_visual_col(junk, rng.range_int(-3, vc + 5), tw);
        FUZZ_CHECK(bo <= junk.size(), "byte_offset_for_visual_col past end on arbitrary bytes");
        ++ctx.ops;
    }
}
