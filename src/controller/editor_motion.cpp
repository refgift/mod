#include "controller/editor_ops.hpp"

#include "util/utf8.hpp"

#include <algorithm>
#include <cctype>

namespace mod {

bool EditorOps::is_word_byte(unsigned char c) noexcept {
    return std::isalnum(c) != 0 || c == '_' || c >= 0x80;
}

std::size_t EditorOps::prev_word_col(std::string_view line, std::size_t start_col) noexcept {
    std::size_t pos = start_col;
    while (pos > 0) {
        const std::size_t p = utf8::prev_char(line, pos);
        if (is_word_byte(static_cast<unsigned char>(line[p]))) {
            break;
        }
        pos = p;
    }
    while (pos > 0) {
        const std::size_t p = utf8::prev_char(line, pos);
        if (!is_word_byte(static_cast<unsigned char>(line[p]))) {
            break;
        }
        pos = p;
    }
    return pos;
}

void EditorOps::move_cursor(Editor& ed, Position target, bool extend) noexcept {
    if (extend) {
        if (!ed.selection_anchor_) {
            ed.selection_anchor_ = ed.cursor_;
        }
    } else {
        ed.selection_anchor_.reset();
    }
    ed.cursor_ = ed.doc_.clamp(target);
}

void EditorOps::move_horizontal(Editor& ed, bool right, bool extend) {
    ed.view_.preferred_vcol = -1;
    if (!extend && ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
        const Position edge = right ? std::max(*ed.selection_anchor_, ed.cursor_)
                                    : std::min(*ed.selection_anchor_, ed.cursor_);
        move_cursor(ed, edge, false);
        return;
    }
    if (!right) {
        if (ed.cursor_.col > 0) {
            const std::string line = ed.doc_.line_text(ed.cursor_.line);
            move_cursor(ed, {ed.cursor_.line, utf8::prev_char(line, ed.cursor_.col)}, extend);
        } else if (ed.cursor_.line > 0) {
            const std::size_t prev = ed.cursor_.line - 1;
            move_cursor(ed, {prev, ed.doc_.line_length(prev)}, extend);
        }
        return;
    }
    if (ed.cursor_.col < ed.doc_.line_length(ed.cursor_.line)) {
        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        const std::size_t step = std::max<std::size_t>(1, utf8::char_len(line, ed.cursor_.col));
        move_cursor(ed, {ed.cursor_.line, ed.cursor_.col + step}, extend);
    } else if (ed.cursor_.line + 1 < ed.doc_.line_count()) {
        move_cursor(ed, {ed.cursor_.line + 1, 0}, extend);
    }
}

void EditorOps::move_vertical(Editor& ed, std::ptrdiff_t delta, bool extend) {
    if (ed.view_.preferred_vcol < 0) {
        ed.view_.preferred_vcol =
            utf8::visual_column(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col, ed.view_.tab_width);
    }
    const auto max_line = static_cast<std::ptrdiff_t>(ed.doc_.line_count() - 1);
    const std::ptrdiff_t raw = static_cast<std::ptrdiff_t>(ed.cursor_.line) + delta;
    if (raw < 0) {
        move_cursor(ed, {0, 0}, extend);
        return;
    }
    if (raw > max_line) {
        const auto last = static_cast<std::size_t>(max_line);
        move_cursor(ed, {last, ed.doc_.line_length(last)}, extend);
        return;
    }
    const auto target_line = static_cast<std::size_t>(raw);
    const std::size_t col = utf8::byte_offset_for_visual_col(
        ed.doc_.line_text(target_line), ed.view_.preferred_vcol, ed.view_.tab_width
    );
    move_cursor(ed, {target_line, col}, extend);
}

void EditorOps::move_word(Editor& ed, bool forward, bool extend) {
    ed.view_.preferred_vcol = -1;
    if (!forward) {
        if (ed.cursor_.col == 0) {
            if (ed.cursor_.line > 0) {
                const std::size_t prev = ed.cursor_.line - 1;
                move_cursor(ed, {prev, ed.doc_.line_length(prev)}, extend);
            }
            return;
        }
        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        move_cursor(ed, {ed.cursor_.line, prev_word_col(line, ed.cursor_.col)}, extend);
        return;
    }

    const std::string line = ed.doc_.line_text(ed.cursor_.line);
    if (ed.cursor_.col >= line.size()) {
        if (ed.cursor_.line + 1 < ed.doc_.line_count()) {
            move_cursor(ed, {ed.cursor_.line + 1, 0}, extend);
        }
        return;
    }
    std::size_t pos = ed.cursor_.col;
    while (pos < line.size() && is_word_byte(static_cast<unsigned char>(line[pos]))) {
        pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
    }
    while (pos < line.size() && !is_word_byte(static_cast<unsigned char>(line[pos]))) {
        pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
    }
    move_cursor(ed, {ed.cursor_.line, pos}, extend);
}

} // namespace mod
