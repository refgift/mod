#pragma once

#include "model/document.hpp"
#include "view/cell_grid.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace mod {

enum class SyntaxProfile : std::uint8_t {
    CLike = 0,
    Lisp,
    Hash,
    Generic,
};

enum class DelimKind : std::uint8_t {
    Paren = 0,   // () — expressions / Lisp lists
    Brace = 1,   // {} — statement blocks
    Bracket = 2, // [] — subscripts / vectors
};

struct OpenDelim {
    DelimKind kind = DelimKind::Paren;
    std::uint32_t kind_depth = 1;
    bool operator==(const OpenDelim&) const = default;
};

struct NestingState {
    std::vector<OpenDelim> stack;
    std::array<std::uint32_t, 3> depths{0, 0, 0};
    int block_comment_depth = 0;
    bool in_multiline_string = false;

    bool operator==(const NestingState&) const = default;
};

struct LineHighlights {
    // Sorted by byte offset; only delimiters occupy entries.
    std::vector<std::pair<std::size_t, Quality>> marks;

    [[nodiscard]] Quality at(std::size_t byte_col) const noexcept;
};

[[nodiscard]] SyntaxProfile detect_profile(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool default_colorize_for_path(const std::filesystem::path& path) noexcept;
[[nodiscard]] Quality quality_for_depth(std::uint32_t depth) noexcept;

// Scans a single line, updating `state` in place and returning delimiter highlights.
[[nodiscard]] LineHighlights scan_line(
    std::string_view line,
    SyntaxProfile profile,
    NestingState& state
);

// Finds the matching opener/closer for a delimiter at `cursor`, skipping strings and comments.
[[nodiscard]] std::optional<Position> find_matching_delim(
    const Document& doc,
    Position cursor,
    SyntaxProfile profile
);

// Incremental per-line nesting state cache owned by the View/Editor.
class NestingCache {
public:
    void invalidate_from(std::size_t line) noexcept;
    void clear() noexcept;

    [[nodiscard]] LineHighlights highlight_line(
        const Document& doc,
        std::size_t line,
        SyntaxProfile profile
    );

private:
    void ensure_start_state(const Document& doc, std::size_t line, SyntaxProfile profile);

    SyntaxProfile cached_profile_ = SyntaxProfile::Generic;
    std::vector<NestingState> end_states_;
    std::size_t valid_count_ = 0;
};

} // namespace mod
