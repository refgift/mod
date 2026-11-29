#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mod {

enum class Quality : std::uint8_t {
    Normal = 0,
    Selection,
    LineNumber,
    StatusBar,
    StatusMessage,
    Match,
    Nest1,
    Nest2,
    Nest3,
    Nest4,
    Nest5,
    Nest6,
    Mismatch,
    Count,
};

struct Cell {
    char32_t cp = U' ';
    Quality quality = Quality::Normal;
    std::uint8_t width = 1; // 0 = continuation cell of a 2-column glyph
    bool operator==(const Cell&) const = default;
};

class CellGrid {
public:
    CellGrid(int cols, int rows);

    // Smalltalk-80 / led three-operation view contract:
    void mark(int x, int y, char32_t cp) noexcept;
    void show(int x, int y, Quality q) noexcept;
    void hide(int x, int y, char32_t blank = U' ') noexcept;

    void clear(Quality q = Quality::Normal) noexcept;

    void set_caret(int x, int y) noexcept;
    [[nodiscard]] std::pair<int, int> caret() const noexcept { return {caret_x_, caret_y_}; }

    [[nodiscard]] int cols() const noexcept { return cols_; }
    [[nodiscard]] int rows() const noexcept { return rows_; }
    [[nodiscard]] bool in_bounds(int x, int y) const noexcept {
        return x >= 0 && x < cols_ && y >= 0 && y < rows_;
    }

    [[nodiscard]] const Cell& at(int x, int y) const noexcept;
    [[nodiscard]] std::string row_utf8(int y) const;

private:
    void clear_partner_if_wide(int x, int y) noexcept;

    int cols_ = 0;
    int rows_ = 0;
    int caret_x_ = 0;
    int caret_y_ = 0;
    std::vector<Cell> cells_;
};

} // namespace mod
