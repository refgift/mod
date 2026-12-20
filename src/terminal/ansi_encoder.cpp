#include "terminal/ansi_encoder.hpp"

#include "util/base64.hpp"
#include "util/utf8.hpp"

#include <charconv>

namespace mod {

namespace {

void append_uint(std::string& out, int v) {
    char buf[16];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec == std::errc{}) {
        out.append(buf, static_cast<std::size_t>(ptr - buf));
    }
}

void append_cup(std::string& out, int x, int y) {
    out.append("\x1b[");
    append_uint(out, y + 1);
    out.push_back(';');
    append_uint(out, x + 1);
    out.push_back('H');
}

} // namespace

std::string_view AnsiEncoder::enter_sequence() noexcept {
    // Alt screen + bracketed paste + clear + home.
    // xterm modifyOtherKeys (CSI > 4 ; 2 m) is omitted on Haiku: that terminal
    // ignores '>' and applies the rest as SGR 4;2 (double underline), and it
    // already emits xterm-style CSI 1;mod arrows without modifyOtherKeys.
#if defined(__HAIKU__)
    return "\x1b[?1049h\x1b[?2004h\x1b[2J\x1b[H";
#else
    return "\x1b[?1049h\x1b[?2004h\x1b[>4;2m\x1b[2J\x1b[H";
#endif
}

std::string_view AnsiEncoder::exit_sequence() noexcept {
    // Reset SGR + show cursor + disable bracketed paste + leave alt screen
#if defined(__HAIKU__)
    return "\x1b[0m\x1b[?25h\x1b[?2004l\x1b[?1049l";
#else
    return "\x1b[0m\x1b[?25h\x1b[>4m\x1b[?2004l\x1b[?1049l";
#endif
}

std::string AnsiEncoder::diff(const CellGrid* prev, const CellGrid& next, const Palette& palette) {
    const int cols = next.cols();
    const int rows = next.rows();
    if (cols <= 0 || rows <= 0) {
        return {};
    }

    const bool full = (prev == nullptr || prev->cols() != cols || prev->rows() != rows);

    std::string body;
    body.reserve(full ? static_cast<std::size_t>(cols * rows * 2) : 512);

    if (full) {
        body.append("\x1b[0m\x1b[2J");
    }

    int cur_x = -1;
    int cur_y = -1;
    Quality active_q = Quality::Count;

    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            const Cell& cell = next.at(x, y);
            if (cell.width == 0) {
                // Continuation half of a wide glyph already emitted at x - 1.
                continue;
            }
            if (!full) {
                const bool head_same = (prev->at(x, y) == cell);
                const bool tail_same = (cell.width < 2 || x + 1 >= cols ||
                                        prev->at(x + 1, y) == next.at(x + 1, y));
                if (head_same && tail_same) {
                    continue;
                }
            }

            if (cur_x != x || cur_y != y) {
                append_cup(body, x, y);
                cur_x = x;
                cur_y = y;
            }

            if (active_q != cell.quality) {
                body.append(palette.sgr(cell.quality));
                active_q = cell.quality;
            }

            utf8::encode(cell.cp, body);
            cur_x += cell.width;
        }
    }

    const auto [caret_x, caret_y] = next.caret();
    const bool caret_changed = full || prev->caret() != next.caret();

    if (body.empty() && !caret_changed) {
        return {};
    }

    std::string frame;
    frame.reserve(body.size() + 64);
    frame.append("\x1b[?2026h\x1b[?25l");
    frame.append(body);
    if (active_q != Quality::Count && active_q != Quality::Normal) {
        frame.append("\x1b[0m");
    }
    append_cup(frame, caret_x, caret_y);
    frame.append("\x1b[?25h\x1b[?2026l");
    return frame;
}

std::string AnsiEncoder::osc52_copy(std::string_view text) {
    if (text.size() > kMaxOsc52Bytes) {
        return {};
    }
    std::string encoded = base64::encode(text);
    std::string out;
    out.reserve(encoded.size() + 8);
    out.append("\x1b]52;c;");
    out.append(encoded);
    out.push_back('\x07');
    return out;
}

} // namespace mod
