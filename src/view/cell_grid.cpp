#include "view/cell_grid.hpp"

#include "util/utf8.hpp"

#include <algorithm>

namespace mod {

CellGrid::CellGrid(int cols, int rows)
    : cols_(std::max(0, cols)),
      rows_(std::max(0, rows)),
      cells_(static_cast<std::size_t>(cols_) * static_cast<std::size_t>(rows_)) {}

void CellGrid::clear_partner_if_wide(int x, int y) noexcept {
    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols_) +
                            static_cast<std::size_t>(x);
    if (cells_[idx].width == 2 && x + 1 < cols_) {
        cells_[idx + 1] = Cell{};
    } else if (cells_[idx].width == 0 && x > 0) {
        cells_[idx - 1] = Cell{};
    }
}

void CellGrid::mark(int x, int y, char32_t cp) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    clear_partner_if_wide(x, y);

    int w = utf8::codepoint_width(cp);
    if (w <= 0) {
        cp = U' ';
        w = 1;
    }
    if (w == 2 && x + 1 >= cols_) {
        // Wide glyph does not fit in the last column; substitute a space.
        cp = U' ';
        w = 1;
    }

    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols_) +
                            static_cast<std::size_t>(x);
    cells_[idx].cp = cp;
    cells_[idx].width = static_cast<std::uint8_t>(w);

    if (w == 2) {
        clear_partner_if_wide(x + 1, y);
        cells_[idx + 1].cp = 0;
        cells_[idx + 1].width = 0;
        cells_[idx + 1].quality = cells_[idx].quality;
    }
}

void CellGrid::show(int x, int y, Quality q) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols_) +
                            static_cast<std::size_t>(x);
    cells_[idx].quality = q;
    if (cells_[idx].width == 2 && x + 1 < cols_) {
        cells_[idx + 1].quality = q;
    }
}

void CellGrid::hide(int x, int y, char32_t blank) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    clear_partner_if_wide(x, y);
    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols_) +
                            static_cast<std::size_t>(x);
    cells_[idx] = Cell{blank, Quality::Normal, 1};
}

void CellGrid::clear(Quality q) noexcept {
    std::fill(cells_.begin(), cells_.end(), Cell{U' ', q, 1});
}

void CellGrid::set_caret(int x, int y) noexcept {
    if (cols_ <= 0 || rows_ <= 0) {
        caret_x_ = 0;
        caret_y_ = 0;
        return;
    }
    caret_x_ = std::clamp(x, 0, cols_ - 1);
    caret_y_ = std::clamp(y, 0, rows_ - 1);
}

const Cell& CellGrid::at(int x, int y) const noexcept {
    const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols_) +
                            static_cast<std::size_t>(x);
    return cells_[idx];
}

std::string CellGrid::row_utf8(int y) const {
    if (y < 0 || y >= rows_) {
        return {};
    }
    std::string out;
    out.reserve(static_cast<std::size_t>(cols_));
    for (int x = 0; x < cols_; ++x) {
        const Cell& c = at(x, y);
        if (c.width == 0) {
            continue;
        }
        utf8::encode(c.cp, out);
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

} // namespace mod
