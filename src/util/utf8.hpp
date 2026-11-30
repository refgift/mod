#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace mod::utf8 {

[[nodiscard]] std::size_t char_len(std::string_view s, std::size_t offset) noexcept;
[[nodiscard]] std::size_t prev_char(std::string_view s, std::size_t offset) noexcept;
[[nodiscard]] std::size_t snap_to_boundary(std::string_view s, std::size_t offset) noexcept;
[[nodiscard]] std::pair<char32_t, std::size_t> decode(std::string_view s, std::size_t offset) noexcept;
void encode(char32_t cp, std::string& out);
[[nodiscard]] std::string encode_one(char32_t cp);

// Display width in terminal cells: 0 for combining/zero-width, 1 for narrow, 2 for wide.
// Control characters (< 0x20, 0x7F) return 0 (tab expansion is handled by visual_column).
[[nodiscard]] int codepoint_width(char32_t cp) noexcept;

[[nodiscard]] int visual_column(std::string_view line, std::size_t byte_col, int tab_width = 4) noexcept;
[[nodiscard]] std::size_t byte_offset_for_visual_col(std::string_view line, int target_col, int tab_width = 4) noexcept;

} // namespace mod::utf8
