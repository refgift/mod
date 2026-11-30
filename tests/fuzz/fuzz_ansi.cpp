#include "fuzz_harness.hpp"

#include "config/config.hpp"
#include "terminal/ansi_decoder.hpp"
#include "terminal/ansi_encoder.hpp"
#include "util/base64.hpp"
#include "view/cell_grid.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

std::string make_ansi_byte_stream(mod::fuzz::Rng& rng, std::size_t pieces) {
    std::string stream;
    stream.reserve(pieces * 8);

    for (std::size_t i = 0; i < pieces; ++i) {
        const std::size_t kind = rng.range(0, 99);
        if (kind < 22) {
            // Raw arbitrary bytes (triggers malformed CSI/UTF-8/C0 edge cases)
            stream.append(rng.raw_bytes(6));
        } else if (kind < 44) {
            // Valid UTF-8 text (ASCII + multi-byte)
            stream.append(rng.utf8_text(4, false));
        } else if (kind < 62) {
            // Structured CSI sequences (standard, xterm modifyOtherKeys, Kitty CSI-u, malformed)
            stream.append("\x1b[");
            const std::size_t sub = rng.range(0, 4);
            if (sub == 0) {
                stream.push_back(rng.pick<char>({'A', 'B', 'C', 'D', 'H', 'F', 'Z', 'P', 'Q', 'R', 'S'}));
            } else if (sub == 1) {
                stream.append(std::to_string(rng.range(1, 29)));
                stream.push_back(';');
                stream.append(std::to_string(rng.range(1, 16)));
                stream.push_back(rng.pick<char>({'A', 'B', 'C', 'D', 'H', 'F', '~', 'u'}));
            } else if (sub == 2) {
                // modifyOtherKeys: ESC[27;mod;cp~
                stream.append("27;");
                stream.append(std::to_string(rng.range(1, 16)));
                stream.push_back(';');
                stream.append(std::to_string(rng.range(1, 200)));
                stream.push_back('~');
            } else if (sub == 3) {
                // Kitty CSI-u with optional :event_type sub-param
                stream.append(std::to_string(rng.range(1, 0x110000)));
                stream.push_back(';');
                stream.append(std::to_string(rng.range(1, 16)));
                if (rng.chance(1, 2)) {
                    stream.push_back(':');
                    stream.append(std::to_string(rng.range(1, 3)));
                }
                stream.push_back('u');
            } else {
                // Overlong / malformed parameter sequence
                const std::size_t n = rng.range(1, 80);
                for (std::size_t k = 0; k < n; ++k) {
                    stream.push_back(rng.pick<char>({'0', '1', '9', ';', ':', '?', ' '}));
                }
                if (rng.chance(3, 4)) {
                    stream.push_back(static_cast<char>(rng.range(0x40, 0x7E)));
                }
            }
        } else if (kind < 72) {
            // SS3 sequences (ESC O ...)
            stream.append("\x1bO");
            stream.push_back(rng.pick<char>({'A', 'B', 'C', 'D', 'H', 'F', 'P', 'Q', 'R', 'S', 'X'}));
        } else if (kind < 82) {
            // Bare ESC or Alt+char
            stream.push_back('\x1b');
            if (rng.chance(1, 2)) {
                stream.push_back(static_cast<char>(rng.range(0x01, 0x7F)));
            }
        } else {
            // Bracketed paste with partial end markers, CRLF, NUL, and UTF-8
            stream.append("\x1b[200~");
            const std::size_t chunks = rng.range(0, 6);
            for (std::size_t c = 0; c < chunks; ++c) {
                const std::size_t pk = rng.range(0, 5);
                if (pk == 0) {
                    stream.append(rng.utf8_text(8, true));
                } else if (pk == 1) {
                    // Partial paste-end prefix (must NOT terminate paste!)
                    stream.append(rng.pick<std::string_view>({"\x1b", "\x1b[", "\x1b[2", "\x1b[20", "\x1b[201", "\x1b[200~"}));
                } else if (pk == 2) {
                    stream.append("\r\n\r\n\r");
                } else if (pk == 3) {
                    stream.push_back('\0');
                    stream.push_back('\x11'); // Ctrl+Q inside paste
                    stream.push_back('\x13'); // Ctrl+S inside paste
                } else {
                    stream.append(rng.raw_bytes(6));
                }
            }
            if (rng.chance(4, 5)) {
                stream.append("\x1b[201~");
            }
        }
    }
    return stream;
}

void check_grid_invariants(const mod::CellGrid& grid) {
    const int cols = grid.cols();
    const int rows = grid.rows();
    const auto [cx, cy] = grid.caret();
    if (cols > 0 && rows > 0) {
        FUZZ_CHECK(cx >= 0 && cx < cols, "caret x out of bounds");
        FUZZ_CHECK(cy >= 0 && cy < rows, "caret y out of bounds");
    } else {
        FUZZ_CHECK(cx == 0 && cy == 0, "caret on empty grid must be (0, 0)");
    }

    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            const mod::Cell& c = grid.at(x, y);
            FUZZ_CHECK(c.width <= 2, "invalid cell width");
            if (c.width == 2) {
                FUZZ_CHECK(x + 1 < cols, "wide cell placed in last column");
                FUZZ_CHECK_EQ(grid.at(x + 1, y).width, static_cast<std::uint8_t>(0),
                              "wide cell missing continuation partner");
            } else if (c.width == 0) {
                FUZZ_CHECK(x > 0, "orphan continuation cell in column 0");
                FUZZ_CHECK_EQ(grid.at(x - 1, y).width, static_cast<std::uint8_t>(2),
                              "orphan continuation cell without wide lead cell");
            }
        }
    }
}

} // namespace

MOD_FUZZ(ansi_decoder, "AnsiDecoder streaming chunking invariance and paste/escape safety") {
    auto& rng = ctx.rng;
    const std::string stream = make_ansi_byte_stream(rng, rng.range(1, 30));

    // 1. Whole-buffer feed
    mod::AnsiDecoder d_whole;
    const std::vector<mod::Event> ev_whole = d_whole.feed(stream);

    // 2. Single-byte feed
    mod::AnsiDecoder d_byte;
    std::vector<mod::Event> ev_byte;
    for (const char ch : stream) {
        auto part = d_byte.feed(std::string_view(&ch, 1));
        ev_byte.insert(ev_byte.end(),
                       std::make_move_iterator(part.begin()),
                       std::make_move_iterator(part.end()));
    }

    // 3. Random-chunk feed via std::span<const std::byte>
    mod::AnsiDecoder d_chunk;
    std::vector<mod::Event> ev_chunk;
    std::size_t off = 0;
    while (off < stream.size()) {
        const std::size_t n = std::min(rng.range(1, 9), stream.size() - off);
        std::vector<std::byte> buf(n);
        for (std::size_t k = 0; k < n; ++k) {
            buf[k] = static_cast<std::byte>(static_cast<unsigned char>(stream[off + k]));
        }
        auto part = d_chunk.feed(buf);
        ev_chunk.insert(ev_chunk.end(),
                        std::make_move_iterator(part.begin()),
                        std::make_move_iterator(part.end()));
        off += n;
    }

    // Exact streaming chunking equivalence
    FUZZ_CHECK(ev_whole == ev_byte, "whole vs 1-byte AnsiDecoder events differ");
    FUZZ_CHECK(ev_whole == ev_chunk, "whole vs random-chunk AnsiDecoder events differ");
    FUZZ_CHECK_EQ(d_whole.in_paste(), d_byte.in_paste(), "in_paste mismatch (1-byte)");
    FUZZ_CHECK_EQ(d_whole.in_paste(), d_chunk.in_paste(), "in_paste mismatch (chunk)");
    FUZZ_CHECK_EQ(d_whole.has_pending_escape(), d_byte.has_pending_escape(), "pending escape mismatch (1-byte)");
    FUZZ_CHECK_EQ(d_whole.has_pending_escape(), d_chunk.has_pending_escape(), "pending escape mismatch (chunk)");

    // Paste payload invariants
    for (const auto& ev : ev_whole) {
        if (const auto* paste = std::get_if<mod::PasteEvent>(&ev)) {
            FUZZ_CHECK(paste->text.find('\0') == std::string::npos, "PasteEvent contains NUL");
            FUZZ_CHECK(paste->text.find('\r') == std::string::npos, "PasteEvent contains raw CR");
        }
    }

    // Escape flush invariant
    const bool had_esc = d_whole.has_pending_escape();
    const auto f1 = d_whole.flush_pending_escape();
    const auto f2 = d_byte.flush_pending_escape();
    const auto f3 = d_chunk.flush_pending_escape();
    FUZZ_CHECK(f1 == f2 && f1 == f3, "flush_pending_escape mismatch across chunkings");
    FUZZ_CHECK(!d_whole.has_pending_escape(), "pending escape still set after flush");
    if (had_esc) {
        FUZZ_CHECK_EQ(f1.size(), 1u, "expected 1 Escape event from flush");
        FUZZ_CHECK(std::get<mod::KeyEvent>(f1[0]).code == mod::KeyCode::Escape, "flushed event not Escape");
    } else {
        FUZZ_CHECK(f1.empty(), "flush emitted event without pending escape");
    }

    ctx.ops += stream.size();
}

MOD_FUZZ(cell_grid_encoder, "CellGrid wide-glyph pairing, AnsiEncoder diff framing, and OSC 52") {
    auto& rng = ctx.rng;
    const int cols = rng.pick<int>({0, 1, 2, 3, 5, 12, 40, 80});
    const int rows = rng.pick<int>({0, 1, 2, 3, 6, 24});
    mod::CellGrid prev(cols, rows);
    mod::CellGrid grid(cols, rows);

    const auto rand_quality = [&]() -> mod::Quality {
        return static_cast<mod::Quality>(
            rng.range(0, static_cast<std::size_t>(mod::Quality::Count) - 1)
        );
    };

    for (std::size_t step = 0; step < ctx.steps; ++step) {
        const std::size_t op = rng.range(0, 99);
        const int x = rng.range_int(-2, cols + 2);
        const int y = rng.range_int(-2, rows + 2);

        if (op < 50) {
            const char32_t cp = rng.chance(1, 8)
                ? rng.pick<char32_t>({0, U'\n', U'\t', U'\x1b', U'\u0301', U'\u4E2D', U'\U0001F680'})
                : rng.random_codepoint();
            grid.mark(x, y, cp);
        } else if (op < 72) {
            grid.show(x, y, rand_quality());
        } else if (op < 84) {
            grid.hide(x, y, rng.chance(1, 2) ? U' ' : U'.');
        } else if (op < 92) {
            grid.set_caret(x, y);
        } else if (op < 96) {
            grid.clear(rand_quality());
        } else {
            (void)grid.row_utf8(y);
        }

        check_grid_invariants(grid);

        if (step % 25 == 0) {
            // Self-diff must be empty
            FUZZ_CHECK(mod::AnsiEncoder::diff(&grid, grid).empty(), "identical frame diff not empty");

            // Full redraw and incremental diff framing
            const std::string full = mod::AnsiEncoder::diff(nullptr, grid);
            const std::string inc = mod::AnsiEncoder::diff(&prev, grid);
            const auto check_sync_frame = [](std::string_view out) {
                if (out.empty()) {
                    return;
                }
                FUZZ_CHECK(out.starts_with("\x1b[?2026h"), "diff missing synchronized start");
                FUZZ_CHECK(out.ends_with("\x1b[?2026l"), "diff missing synchronized end");
            };
            check_sync_frame(full);
            check_sync_frame(inc);

            prev = grid;
        }
        ++ctx.ops;
    }

    // OSC 52 + base64 checks
    const std::string clip = rng.raw_bytes(256);
    const std::string osc = mod::AnsiEncoder::osc52_copy(clip);
    const std::string expected_osc = "\x1b]52;c;" + mod::base64::encode(clip) + "\x07";
    FUZZ_CHECK_EQ(osc, expected_osc, "osc52_copy encoding mismatch");

    // Cap enforcement
    if (ctx.iter % 20 == 0) {
        const std::string over(mod::AnsiEncoder::kMaxOsc52Bytes + 1, 'x');
        FUZZ_CHECK(mod::AnsiEncoder::osc52_copy(over).empty(), "osc52_copy exceeded byte cap");
    }
}
