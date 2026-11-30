#include "util/utf8.hpp"

#include <algorithm>
#include <cstdint>

namespace mod::utf8 {

namespace {

constexpr bool is_cont(unsigned char b) noexcept {
    return (b & 0xC0u) == 0x80u;
}

constexpr bool is_combining_or_zero_width(char32_t cp) noexcept {
    // Common zero-width / combining ranges (Unicode Mn/Me/Cf subset)
    return (cp >= 0x0300 && cp <= 0x036F) || // Combining Diacritical Marks
           (cp >= 0x1AB0 && cp <= 0x1AFF) || // Combining Diacritical Marks Extended
           (cp >= 0x1DC0 && cp <= 0x1DFF) || // Combining Diacritical Marks Supplement
           (cp >= 0x200B && cp <= 0x200F) || // ZWSP, ZWNJ, ZWJ, LRM, RLM
           (cp >= 0x202A && cp <= 0x202E) || // Bidi format controls
           (cp >= 0x20D0 && cp <= 0x20FF) || // Combining Diacritical Marks for Symbols
           (cp >= 0xFE00 && cp <= 0xFE0F) || // Variation Selectors
           (cp >= 0xFE20 && cp <= 0xFE2F) || // Combining Half Marks
           cp == 0xFEFF;                     // BOM / ZWNBSP
}

constexpr bool is_wide(char32_t cp) noexcept {
    if (cp < 0x1100) {
        return false;
    }
    return (cp <= 0x115F) ||                        // Hangul Jamo init. consonants
           cp == 0x2329 || cp == 0x232A ||
           (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) || // CJK ... Yi
           (cp >= 0xAC00 && cp <= 0xD7A3) ||        // Hangul Syllables
           (cp >= 0xF900 && cp <= 0xFAFF) ||        // CJK Compatibility Ideographs
           (cp >= 0xFE10 && cp <= 0xFE19) ||        // Vertical forms
           (cp >= 0xFE30 && cp <= 0xFE6F) ||        // CJK Compatibility Forms
           (cp >= 0xFF00 && cp <= 0xFF60) ||        // Fullwidth Forms
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x1F300 && cp <= 0x1F9FF) ||      // Misc Symbols, Pictographs, Emoticons
           (cp >= 0x1FA70 && cp <= 0x1FAFF) ||      // Symbols & Pictographs Extended-A
           (cp >= 0x20000 && cp <= 0x2FFFD) ||      // CJK Extension B..F
           (cp >= 0x30000 && cp <= 0x3FFFD);        // CJK Extension G+
}

} // namespace

std::pair<char32_t, std::size_t> decode(std::string_view s, std::size_t offset) noexcept {
    if (offset >= s.size()) {
        return {0, 0};
    }

    const auto b0 = static_cast<unsigned char>(s[offset]);
    if (b0 < 0x80u) {
        return {static_cast<char32_t>(b0), 1};
    }

    if ((b0 & 0xE0u) == 0xC0u) {
        if (offset + 1 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[offset + 1]);
            if (is_cont(b1)) {
                const char32_t cp = (static_cast<char32_t>(b0 & 0x1Fu) << 6) |
                                    static_cast<char32_t>(b1 & 0x3Fu);
                if (cp >= 0x80) {
                    return {cp, 2};
                }
            }
        }
        return {U'\uFFFD', 1};
    }

    if ((b0 & 0xF0u) == 0xE0u) {
        if (offset + 2 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[offset + 1]);
            const auto b2 = static_cast<unsigned char>(s[offset + 2]);
            if (is_cont(b1) && is_cont(b2)) {
                const char32_t cp = (static_cast<char32_t>(b0 & 0x0Fu) << 12) |
                                    (static_cast<char32_t>(b1 & 0x3Fu) << 6) |
                                    static_cast<char32_t>(b2 & 0x3Fu);
                if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                    return {cp, 3};
                }
            }
        }
        return {U'\uFFFD', 1};
    }

    if ((b0 & 0xF8u) == 0xF0u) {
        if (offset + 3 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[offset + 1]);
            const auto b2 = static_cast<unsigned char>(s[offset + 2]);
            const auto b3 = static_cast<unsigned char>(s[offset + 3]);
            if (is_cont(b1) && is_cont(b2) && is_cont(b3)) {
                const char32_t cp = (static_cast<char32_t>(b0 & 0x07u) << 18) |
                                    (static_cast<char32_t>(b1 & 0x3Fu) << 12) |
                                    (static_cast<char32_t>(b2 & 0x3Fu) << 6) |
                                    static_cast<char32_t>(b3 & 0x3Fu);
                if (cp >= 0x10000 && cp <= 0x10FFFF) {
                    return {cp, 4};
                }
            }
        }
        return {U'\uFFFD', 1};
    }

    return {U'\uFFFD', 1};
}

std::size_t char_len(std::string_view s, std::size_t offset) noexcept {
    return decode(s, offset).second;
}

std::size_t prev_char(std::string_view s, std::size_t offset) noexcept {
    if (offset == 0 || s.empty()) {
        return 0;
    }
    std::size_t pos = std::min(offset, s.size());
    --pos;
    std::size_t steps = 0;
    while (pos > 0 && steps < 3 && is_cont(static_cast<unsigned char>(s[pos]))) {
        --pos;
        ++steps;
    }
    // Verify that decoding from `pos` actually lands on `offset`; if not (invalid bytes),
    // step back by a single byte from `offset`.
    if (pos + char_len(s, pos) != std::min(offset, s.size())) {
        return std::min(offset, s.size()) - 1;
    }
    return pos;
}

std::size_t snap_to_boundary(std::string_view s, std::size_t offset) noexcept {
    if (offset == 0 || s.empty()) {
        return 0;
    }
    offset = std::min(offset, s.size());
    if (offset == s.size() || !is_cont(static_cast<unsigned char>(s[offset]))) {
        return offset;
    }
    std::size_t lead = offset;
    std::size_t steps = 0;
    while (lead > 0 && steps < 3 && is_cont(static_cast<unsigned char>(s[lead]))) {
        --lead;
        ++steps;
    }
    if (lead + char_len(s, lead) > offset) {
        return lead;
    }
    return offset;
}

void encode(char32_t cp, std::string& out) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        cp = U'\uFFFD';
    }
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string encode_one(char32_t cp) {
    std::string out;
    out.reserve(4);
    encode(cp, out);
    return out;
}

int codepoint_width(char32_t cp) noexcept {
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) {
        return 0;
    }
    if (cp < 0x7F) {
        return 1;
    }
    if (is_combining_or_zero_width(cp)) {
        return 0;
    }
    if (is_wide(cp)) {
        return 2;
    }
    return 1;
}

int visual_column(std::string_view line, std::size_t byte_col, int tab_width) noexcept {
    if (tab_width <= 0) {
        tab_width = 4;
    }
    const std::size_t limit = std::min(byte_col, line.size());
    int col = 0;
    std::size_t i = 0;
    while (i < limit) {
        const auto [cp, len] = decode(line, i);
        if (len == 0) {
            break;
        }
        if (cp == U'\t') {
            col += tab_width - (col % tab_width);
        } else {
            col += codepoint_width(cp);
        }
        i += len;
    }
    return col;
}

std::size_t byte_offset_for_visual_col(std::string_view line, int target_col, int tab_width) noexcept {
    if (target_col <= 0) {
        return 0;
    }
    if (tab_width <= 0) {
        tab_width = 4;
    }
    int col = 0;
    std::size_t i = 0;
    while (i < line.size()) {
        const auto [cp, len] = decode(line, i);
        if (len == 0) {
            break;
        }
        const int w = (cp == U'\t') ? (tab_width - (col % tab_width)) : codepoint_width(cp);
        if (col + w > target_col) {
            break;
        }
        col += w;
        i += len;
    }
    return i;
}

} // namespace mod::utf8
