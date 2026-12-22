#pragma once

#include "model/document.hpp"
#include "view/cell_grid.hpp"
#include "view/nesting.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

namespace mod {

struct MatchSpan {
    std::size_t line = 0;
    std::size_t start_col = 0;
    std::size_t end_col = 0;
    bool operator==(const MatchSpan&) const = default;
};

// Mutable viewport owned by the editor (scroll, size, sticky column, chrome flags).
struct ViewportState {
    std::size_t scroll_row = 0;
    int scroll_col = 0;
    int cols = 80;
    int rows = 24;
    int preferred_vcol = -1;
    int tab_width = 4;
    bool show_line_numbers = false;
    bool word_wrap = false;
    bool colorize = false;
};

// Pure render input: caret/selection + a viewport snapshot + status chrome.
struct ViewState {
    Position cursor{};
    std::optional<Position> selection_anchor;
    std::optional<MatchSpan> active_match;
    ViewportState port{};
    bool show_version = true;
    SyntaxProfile syntax_profile = SyntaxProfile::Generic;
    NestingCache* nesting_cache = nullptr; // optional non-owning
    bool modified = false;
    std::string_view filename;
    std::string_view status_message;
    std::string_view prompt_label;
    std::string_view prompt_text;
};

[[nodiscard]] int gutter_width(std::size_t line_count, bool show_line_numbers) noexcept;

void adjust_viewport(
    const Document& doc,
    Position cursor,
    int cols,
    int rows,
    bool show_line_numbers,
    bool word_wrap,
    int tab_width,
    std::size_t& scroll_row,
    int& scroll_col
) noexcept;

[[nodiscard]] CellGrid render(const Document& doc, const ViewState& state, int cols, int rows);

} // namespace mod
