#include "view/view.hpp"

#include "util/utf8.hpp"
#include "version.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace mod {

namespace {

struct WrapSegment {
    std::size_t start = 0;
    std::size_t end = 0;
};

int count_digits(std::size_t n) noexcept {
    int digits = 1;
    while (n >= 10) {
        n /= 10;
        ++digits;
    }
    return digits;
}

void draw_text_at(CellGrid& grid, int start_x, int y, int max_x, std::string_view text, Quality q) {
    int x = start_x;
    std::size_t i = 0;
    while (i < text.size() && x < max_x) {
        const auto [cp, len] = utf8::decode(text, i);
        if (len == 0) {
            break;
        }
        i += len;
        int w = utf8::codepoint_width(cp);
        if (w == 0) {
            continue;
        }
        if (x + w > max_x) {
            break;
        }
        grid.mark(x, y, cp);
        grid.show(x, y, q);
        x += w;
    }
}

std::vector<WrapSegment> wrap_line(std::string_view line, int text_cols, int tab_width) {
    std::vector<WrapSegment> segs;
    if (line.empty() || text_cols <= 0) {
        segs.push_back(WrapSegment{0, line.size()});
        return segs;
    }
    if (tab_width <= 0) {
        tab_width = 4;
    }

    std::size_t seg_start = 0;
    while (seg_start < line.size()) {
        std::size_t i = seg_start;
        std::size_t last_break = 0;
        int vcol = 0;

        while (i < line.size()) {
            const auto [cp, len] = utf8::decode(line, i);
            if (len == 0) {
                break;
            }
            const int w = (cp == U'\t') ? (tab_width - (vcol % tab_width)) : utf8::codepoint_width(cp);
            if (vcol + w > text_cols) {
                if (last_break > seg_start) {
                    i = last_break;
                } else if (i == seg_start) {
                    i += len;
                }
                break;
            }
            vcol += w;
            i += len;
            if (cp == U' ' || cp == U'\t') {
                last_break = i;
            }
        }

        segs.push_back(WrapSegment{seg_start, i});
        seg_start = i;
    }
    return segs;
}

std::size_t cursor_segment_index(const std::vector<WrapSegment>& segs, std::size_t byte_col) noexcept {
    for (std::size_t s = 0; s < segs.size(); ++s) {
        if (byte_col < segs[s].end || s + 1 == segs.size()) {
            return s;
        }
    }
    return 0;
}

} // namespace

int gutter_width(std::size_t line_count, bool show_line_numbers) noexcept {
    if (!show_line_numbers) {
        return 0;
    }
    const int digits = std::max(3, count_digits(std::max<std::size_t>(1, line_count)));
    return digits + 1;
}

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
) noexcept {
    const int text_rows = std::max(1, rows - 1);
    const int gutter = gutter_width(doc.line_count(), show_line_numbers);
    const int text_cols = std::max(1, cols - gutter);

    if (cursor.line < scroll_row) {
        scroll_row = cursor.line;
    }

    if (!word_wrap) {
        if (cursor.line >= scroll_row + static_cast<std::size_t>(text_rows)) {
            scroll_row = cursor.line - static_cast<std::size_t>(text_rows) + 1;
        }
        const std::string line = doc.line_text(cursor.line);
        const int cursor_vcol = utf8::visual_column(line, cursor.col, tab_width);
        if (cursor_vcol < scroll_col) {
            scroll_col = cursor_vcol;
        } else if (cursor_vcol >= scroll_col + text_cols) {
            scroll_col = cursor_vcol - text_cols + 1;
        }
        if (scroll_col < 0) {
            scroll_col = 0;
        }
        return;
    }

    scroll_col = 0;
    // Advance scroll_row until the wrapped visual row of `cursor` fits within [0, text_rows).
    while (scroll_row < cursor.line) {
        int visual_y = 0;
        for (std::size_t ln = scroll_row; ln < cursor.line && visual_y < text_rows; ++ln) {
            const auto segs = wrap_line(doc.line_text(ln), text_cols, tab_width);
            visual_y += static_cast<int>(segs.size());
        }
        const auto cur_segs = wrap_line(doc.line_text(cursor.line), text_cols, tab_width);
        visual_y += static_cast<int>(cursor_segment_index(cur_segs, cursor.col));
        if (visual_y < text_rows) {
            break;
        }
        ++scroll_row;
    }
}

CellGrid render(const Document& doc, const ViewState& state, int cols, int rows) {
    CellGrid grid(cols, rows);
    if (cols <= 0 || rows <= 0) {
        return grid;
    }

    const int text_rows = (rows > 1) ? (rows - 1) : 0;
    const int gutter = std::min(cols, gutter_width(doc.line_count(), state.port.show_line_numbers));
    const int text_cols = std::max(0, cols - gutter);
    const int tab_width = state.port.tab_width > 0 ? state.port.tab_width : 4;

    bool has_sel = false;
    Position sel_a{};
    Position sel_b{};
    if (state.selection_anchor && *state.selection_anchor != state.cursor) {
        has_sel = true;
        sel_a = std::min(*state.selection_anchor, state.cursor);
        sel_b = std::max(*state.selection_anchor, state.cursor);
    }

    const auto cell_quality = [&](std::size_t line_idx, std::size_t byte_col) noexcept -> Quality {
        const Position p{line_idx, byte_col};
        if (has_sel && p >= sel_a && p < sel_b) {
            return Quality::Selection;
        }
        if (state.active_match && state.active_match->line == line_idx &&
            byte_col >= state.active_match->start_col && byte_col < state.active_match->end_col) {
            return Quality::Match;
        }
        return Quality::Normal;
    };

    NestingCache local_cache;
    NestingCache* active_cache = state.port.colorize
                                     ? (state.nesting_cache ? state.nesting_cache : &local_cache)
                                     : nullptr;

    int doc_caret_x = gutter;
    int doc_caret_y = 0;

    auto draw_gutter = [&](int y, std::size_t line_idx, bool show_number) {
        if (gutter <= 0) {
            return;
        }
        for (int x = 0; x < gutter; ++x) {
            grid.mark(x, y, U' ');
            grid.show(x, y, Quality::LineNumber);
        }
        if (show_number) {
            const std::string num = std::to_string(line_idx + 1);
            const int num_width = gutter - 1;
            const int pad = std::max(0, num_width - static_cast<int>(num.size()));
            draw_text_at(grid, pad, y, num_width, num, Quality::LineNumber);
        }
    };

    if (!state.port.word_wrap) {
        for (int y = 0; y < text_rows; ++y) {
            const std::size_t line_idx = state.port.scroll_row + static_cast<std::size_t>(y);
            for (int x = 0; x < cols; ++x) {
                grid.hide(x, y, U' ');
            }
            if (line_idx >= doc.line_count()) {
                if (gutter > 0) {
                    grid.mark(0, y, U'~');
                    grid.show(0, y, Quality::LineNumber);
                }
                continue;
            }
            draw_gutter(y, line_idx, true);
            if (text_cols <= 0) {
                continue;
            }

            const LineHighlights line_hl =
                active_cache ? active_cache->highlight_line(doc, line_idx, state.syntax_profile)
                             : LineHighlights{};

            const std::string line = doc.line_text(line_idx);
            int vcol = 0;
            std::size_t byte_pos = 0;
            while (byte_pos < line.size()) {
                const auto [cp, len] = utf8::decode(line, byte_pos);
                if (len == 0) {
                    break;
                }
                Quality q = cell_quality(line_idx, byte_pos);
                if (q == Quality::Normal && active_cache) {
                    q = line_hl.at(byte_pos);
                }
                if (cp == U'\t') {
                    const int spaces = tab_width - (vcol % tab_width);
                    for (int s = 0; s < spaces; ++s) {
                        const int screen_x = gutter + (vcol - state.port.scroll_col);
                        if (vcol >= state.port.scroll_col && screen_x < cols) {
                            grid.mark(screen_x, y, U' ');
                            grid.show(screen_x, y, q);
                        }
                        ++vcol;
                    }
                } else {
                    const int w = utf8::codepoint_width(cp);
                    if (w > 0) {
                        if (vcol >= state.port.scroll_col && vcol + w <= state.port.scroll_col + text_cols) {
                            const int screen_x = gutter + (vcol - state.port.scroll_col);
                            grid.mark(screen_x, y, cp);
                            grid.show(screen_x, y, q);
                        }
                        vcol += w;
                    }
                }
                byte_pos += len;
                if (vcol >= state.port.scroll_col + text_cols) {
                    break;
                }
            }

            if (has_sel && line_idx >= sel_a.line && line_idx < sel_b.line) {
                const int screen_x = gutter + (vcol - state.port.scroll_col);
                if (vcol >= state.port.scroll_col && screen_x >= gutter && screen_x < cols) {
                    grid.mark(screen_x, y, U' ');
                    grid.show(screen_x, y, Quality::Selection);
                }
            }
        }

        if (text_rows > 0) {
            const std::string cur_line_text = doc.line_text(state.cursor.line);
            const int cur_vcol = utf8::visual_column(cur_line_text, state.cursor.col, tab_width);
            doc_caret_y = (state.cursor.line >= state.port.scroll_row)
                              ? static_cast<int>(state.cursor.line - state.port.scroll_row)
                              : 0;
            doc_caret_x = gutter + (cur_vcol - state.port.scroll_col);
        }
    } else {
        int y = 0;
        std::size_t line_idx = state.port.scroll_row;
        while (y < text_rows && line_idx < doc.line_count()) {
            const std::string line = doc.line_text(line_idx);
            const auto segs = wrap_line(line, std::max(1, text_cols), tab_width);
            const LineHighlights line_hl =
                active_cache ? active_cache->highlight_line(doc, line_idx, state.syntax_profile)
                             : LineHighlights{};
            const std::size_t cur_seg =
                (line_idx == state.cursor.line) ? cursor_segment_index(segs, state.cursor.col) : segs.size();

            for (std::size_t s = 0; s < segs.size() && y < text_rows; ++s, ++y) {
                for (int x = 0; x < cols; ++x) {
                    grid.hide(x, y, U' ');
                }
                draw_gutter(y, line_idx, s == 0);
                if (text_cols <= 0) {
                    continue;
                }

                const WrapSegment seg = segs[s];
                int vcol = 0;
                std::size_t byte_pos = seg.start;
                while (byte_pos < seg.end) {
                    const auto [cp, len] = utf8::decode(line, byte_pos);
                    if (len == 0) {
                        break;
                    }
                    Quality q = cell_quality(line_idx, byte_pos);
                    if (q == Quality::Normal && active_cache) {
                        q = line_hl.at(byte_pos);
                    }
                    if (cp == U'\t') {
                        const int spaces = tab_width - (vcol % tab_width);
                        for (int sp = 0; sp < spaces && vcol < text_cols; ++sp) {
                            grid.mark(gutter + vcol, y, U' ');
                            grid.show(gutter + vcol, y, q);
                            ++vcol;
                        }
                    } else {
                        const int w = utf8::codepoint_width(cp);
                        if (w > 0 && vcol + w <= text_cols) {
                            grid.mark(gutter + vcol, y, cp);
                            grid.show(gutter + vcol, y, q);
                            vcol += w;
                        }
                    }
                    byte_pos += len;
                }

                if (s + 1 == segs.size() && has_sel && line_idx >= sel_a.line && line_idx < sel_b.line) {
                    if (gutter + vcol < cols) {
                        grid.mark(gutter + vcol, y, U' ');
                        grid.show(gutter + vcol, y, Quality::Selection);
                    }
                }

                if (line_idx == state.cursor.line && s == cur_seg) {
                    const std::string_view slice(line.data() + seg.start, seg.end - seg.start);
                    const std::size_t rel = (state.cursor.col >= seg.start) ? (state.cursor.col - seg.start) : 0;
                    doc_caret_x = gutter + utf8::visual_column(slice, rel, tab_width);
                    doc_caret_y = y;
                }
            }
            ++line_idx;
        }
        while (y < text_rows) {
            for (int x = 0; x < cols; ++x) {
                grid.hide(x, y, U' ');
            }
            if (gutter > 0) {
                grid.mark(0, y, U'~');
                grid.show(0, y, Quality::LineNumber);
            }
            ++y;
        }
    }

    // Status bar / Prompt bar on the bottom row
    const int status_y = rows - 1;
    for (int x = 0; x < cols; ++x) {
        grid.mark(x, status_y, U' ');
        grid.show(x, status_y, Quality::StatusBar);
    }

    if (!state.prompt_label.empty()) {
        std::string full_prompt;
        full_prompt.reserve(state.prompt_label.size() + state.prompt_text.size());
        full_prompt.append(state.prompt_label);
        full_prompt.append(state.prompt_text);

        draw_text_at(grid, 0, status_y, cols, full_prompt, Quality::StatusBar);
        const int caret_x = std::min(cols - 1, utf8::visual_column(full_prompt, full_prompt.size(), tab_width));
        grid.set_caret(caret_x, status_y);
        return grid;
    }

    std::string left;
    left.push_back(' ');
    if (state.show_version) {
        left.append(kProgramName);
        left.push_back(' ');
        left.append(kVersion);
        left.append(" | ");
    }
    if (state.filename.empty()) {
        left.append("[No Name]");
    } else {
        left.append(state.filename);
    }
    if (state.modified) {
        left.append(" *");
    }

    const std::string cur_line_text = doc.line_text(state.cursor.line);
    const int cur_vcol = utf8::visual_column(cur_line_text, state.cursor.col, tab_width);
    const std::string right = " Ln " + std::to_string(state.cursor.line + 1) +
                              ", Col " + std::to_string(cur_vcol + 1) + " ";

    const int right_w = utf8::visual_column(right, right.size(), tab_width);
    const int right_x = std::max(0, cols - right_w);

    draw_text_at(grid, 0, status_y, right_x, left, Quality::StatusBar);

    if (!state.status_message.empty()) {
        const int left_w = utf8::visual_column(left, left.size(), tab_width);
        const int msg_x = left_w + 2;
        if (msg_x < right_x) {
            draw_text_at(grid, msg_x, status_y, right_x - 1, state.status_message, Quality::StatusMessage);
        }
    }

    draw_text_at(grid, right_x, status_y, cols, right, Quality::StatusBar);

    if (text_rows > 0) {
        grid.set_caret(std::clamp(doc_caret_x, 0, cols - 1), std::clamp(doc_caret_y, 0, text_rows - 1));
    } else {
        grid.set_caret(0, 0);
    }

    return grid;
}

} // namespace mod
