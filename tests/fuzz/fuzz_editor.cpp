#include "fuzz_harness.hpp"

#include "controller/editor.hpp"
#include "model/safety.hpp"
#include "terminal/ansi_encoder.hpp"
#include "util/utf8.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

bool is_utf8_boundary(std::string_view line, std::size_t col) noexcept {
    if (col > line.size()) {
        return false;
    }
    std::size_t pos = 0;
    while (pos < col) {
        const std::size_t step = mod::utf8::char_len(line, pos);
        if (step == 0) {
            return false;
        }
        pos += step;
    }
    return pos == col;
}

void check_editor_invariants(const mod::Editor& ed) {
    const mod::Document& doc = ed.document();
    FUZZ_CHECK(doc.line_count() >= 1, "Editor document has 0 lines");

    const mod::Position cur = ed.cursor();
    FUZZ_CHECK(cur.line < doc.line_count(), "Editor cursor line out of bounds");
    const std::string cur_line = doc.line_text(cur.line);
    FUZZ_CHECK(cur.col <= cur_line.size(), "Editor cursor col out of bounds");
    FUZZ_CHECK(is_utf8_boundary(cur_line, cur.col), "Editor cursor landed mid-UTF-8 codepoint");

    if (const auto anchor = ed.selection_anchor()) {
        FUZZ_CHECK(anchor->line < doc.line_count(), "selection_anchor line out of bounds");
        const std::string anchor_line = doc.line_text(anchor->line);
        FUZZ_CHECK(anchor->col <= anchor_line.size(), "selection_anchor col out of bounds");
        FUZZ_CHECK(is_utf8_boundary(anchor_line, anchor->col),
                   "selection_anchor landed mid-UTF-8 codepoint");

        const mod::Position a = std::min(cur, *anchor);
        const mod::Position b = std::max(cur, *anchor);
        FUZZ_CHECK_EQ(ed.selected_text(), doc.range_text(a, b),
                      "selected_text() != doc.range_text(min, max)");
    } else {
        FUZZ_CHECK(ed.selected_text().empty(), "selected_text non-empty without anchor");
    }
}

void check_rendered_grid(const mod::CellGrid& grid, int cols, int rows) {
    const int exp_cols = std::max(0, cols);
    const int exp_rows = std::max(0, rows);
    FUZZ_CHECK_EQ(grid.cols(), exp_cols, "rendered grid cols mismatch");
    FUZZ_CHECK_EQ(grid.rows(), exp_rows, "rendered grid rows mismatch");

    const auto [cx, cy] = grid.caret();
    if (exp_cols > 0 && exp_rows > 0) {
        FUZZ_CHECK(cx >= 0 && cx < exp_cols, "rendered caret x out of bounds");
        FUZZ_CHECK(cy >= 0 && cy < exp_rows, "rendered caret y out of bounds");
    }

    for (int y = 0; y < exp_rows; ++y) {
        for (int x = 0; x < exp_cols; ++x) {
            const mod::Cell& c = grid.at(x, y);
            if (c.width == 2) {
                FUZZ_CHECK(x + 1 < exp_cols, "rendered wide cell in last col");
                FUZZ_CHECK_EQ(grid.at(x + 1, y).width, static_cast<std::uint8_t>(0),
                              "rendered wide cell missing continuation cell");
            } else if (c.width == 0) {
                FUZZ_CHECK(x > 0, "rendered orphan continuation cell in col 0");
                FUZZ_CHECK_EQ(grid.at(x - 1, y).width, static_cast<std::uint8_t>(2),
                              "rendered orphan continuation cell");
            }
        }
    }
}

mod::Event random_editor_event(mod::fuzz::Rng& rng, bool allow_save_and_recovery) {
    const std::size_t kind = rng.range(0, 99);

    if (kind < 26) {
        // Printable / UTF-8 character input
        return mod::KeyEvent{mod::KeyCode::Char, rng.random_codepoint(), {}};
    }
    if (kind < 46) {
        // Navigation keys with optional Shift / Ctrl modifiers
        const mod::KeyCode nav = rng.pick<mod::KeyCode>({
            mod::KeyCode::Left, mod::KeyCode::Right,
            mod::KeyCode::Up, mod::KeyCode::Down,
            mod::KeyCode::Home, mod::KeyCode::End,
            mod::KeyCode::PageUp, mod::KeyCode::PageDown,
        });
        mod::Modifiers mods{};
        mods.shift = rng.chance(1, 3);
        mods.ctrl = rng.chance(1, 4);
        return mod::KeyEvent{nav, 0, mods};
    }
    if (kind < 64) {
        // Core editing keys
        const mod::KeyCode ed_key = rng.pick<mod::KeyCode>({
            mod::KeyCode::Enter, mod::KeyCode::Tab, mod::KeyCode::BackTab,
            mod::KeyCode::Backspace, mod::KeyCode::Delete, mod::KeyCode::Escape,
        });
        return mod::KeyEvent{ed_key, 0, {}};
    }
    if (kind < 82) {
        // Ctrl shortcuts (excluding Ctrl+Q to keep session running, and Ctrl+S when not sandboxed)
        char32_t ch = rng.pick<char32_t>({
            U'z', U'y', U'a', U'c', U'x', U'v',
            U'/', U'f', U'r', U'g', U'k', U'w', U']', U's'
        });
        if (ch == U's' && !allow_save_and_recovery) {
            ch = U'k';
        }
        return mod::KeyEvent{mod::KeyCode::Char, ch, {.ctrl = true}};
    }
    if (kind < 90) {
        // Function keys (toggles, find next, optional recovery)
        mod::KeyCode fk = rng.pick<mod::KeyCode>({
            mod::KeyCode::F2, mod::KeyCode::F3, mod::KeyCode::F4,
            mod::KeyCode::F5, mod::KeyCode::F6
        });
        if (fk == mod::KeyCode::F6 && !allow_save_and_recovery) {
            fk = mod::KeyCode::F4;
        }
        return mod::KeyEvent{fk, 0, {}};
    }
    if (kind < 95) {
        // Bracketed paste (multi-line UTF-8, bounded size)
        return mod::PasteEvent{rng.utf8_text(36, true)};
    }
    if (kind < 98) {
        // Terminal resize (including tiny edge cases)
        const int cols = rng.pick<int>({1, 2, 5, 10, 20, 40, 80, 120});
        const int rows = rng.pick<int>({1, 2, 3, 6, 12, 24, 40});
        return mod::ResizeEvent{cols, rows};
    }
    return mod::TickEvent{};
}

mod::Config random_safe_config(mod::fuzz::Rng& rng, const std::filesystem::path& undo_dir) {
    mod::Config cfg = mod::Config::defaults();
    cfg.tab_width = rng.pick<int>({1, 2, 4, 8});
    cfg.spaces_for_tab = rng.chance(1, 2);
    cfg.show_line_numbers = rng.pick<mod::TriState>({mod::TriState::Off, mod::TriState::On, mod::TriState::Auto});
    cfg.colorize = rng.pick<mod::TriState>({mod::TriState::Off, mod::TriState::On, mod::TriState::Auto});
    cfg.word_wrap = rng.chance(1, 2);
    cfg.show_version = rng.chance(1, 2);
    cfg.persistent_undo = !undo_dir.empty();
    cfg.autosave_edits = undo_dir.empty() ? 0 : rng.pick<int>({0, 5, 15});
    cfg.autosave_seconds = 0;
    cfg.undo_dir = undo_dir;
    cfg.system_clipboard = rng.chance(1, 2);
    // Keep external clipboard commands empty so fuzzing never forks subprocesses
    cfg.clipboard_copy.clear();
    cfg.clipboard_paste.clear();
    return cfg;
}

} // namespace

MOD_FUZZ(editor, "Stateful MVC Editor fuzzing: events, prompts, rendering, undo/redo-to-origin") {
    auto& rng = ctx.rng;

    // Part A: Full stateful event + prompt + render + ANSI diff fuzzing
    // Every 8th iteration also exercises sandboxed filesystem Save / Autosave / F6 Recovery.
    const bool use_fs = (ctx.iter % 8 == 0);
    std::optional<mod::fuzz::TempDir> tmp;
    std::filesystem::path file_path;
    std::filesystem::path undo_dir;
    if (use_fs) {
        tmp.emplace("mod_fuzz_ed_");
        FUZZ_CHECK(tmp->valid(), "failed to create TempDir for editor fuzz");
        file_path = tmp->path() / "work.cpp";
        undo_dir = tmp->path() / "undo";
    }

    mod::Config cfg = random_safe_config(rng, undo_dir);
    mod::Document init_doc;
    (void)init_doc.insert_text({0, 0}, rng.code_line(mod::SyntaxProfile::CLike, 16) + "\n" +
                                       rng.utf8_text(40, true));

    mod::Editor ed(std::move(init_doc), file_path, false, {}, cfg);
    ed.set_syntax_profile(rng.pick<mod::SyntaxProfile>({
        mod::SyntaxProfile::CLike,
        mod::SyntaxProfile::Lisp,
        mod::SyntaxProfile::Hash,
        mod::SyntaxProfile::Generic,
    }));

    int cols = rng.pick<int>({4, 12, 40, 80});
    int rows = rng.pick<int>({2, 5, 12, 24});
    (void)ed.step(mod::ResizeEvent{cols, rows});
    mod::CellGrid prev_grid = ed.frame(cols, rows);
    check_rendered_grid(prev_grid, cols, rows);

    for (std::size_t step = 0; step < ctx.steps; ++step) {
        // Keep document size bounded so fuzz iterations stay snappy even after repeated Ctrl+A/C/V
        if (ed.document().line_count() > 200) {
            ed.apply_symbol(mod::Symbol::SelectAll);
            ed.apply_symbol(mod::Symbol::Delete);
        }

        const mod::Event ev = random_editor_event(rng, use_fs);
        if (const auto* r = std::get_if<mod::ResizeEvent>(&ev)) {
            cols = r->cols;
            rows = r->rows;
        }
        (void)ed.step(ev);
        check_editor_invariants(ed);

        if (step % 10 == 0) {
            const mod::CellGrid next_grid = ed.frame(cols, rows);
            check_rendered_grid(next_grid, cols, rows);
            const std::string diff = mod::AnsiEncoder::diff(&prev_grid, next_grid, ed.config().palette);
            if (!diff.empty()) {
                FUZZ_CHECK(diff.starts_with("\x1b[?2026h"), "editor diff missing sync start");
                FUZZ_CHECK(diff.ends_with("\x1b[?2026l"), "editor diff missing sync end");
            }
            prev_grid = next_grid;
        }
        ++ctx.ops;
    }

    if (use_fs) {
        (void)ed.leave(true);
    }

    // Part B: Undo-to-origin & Redo-back algebraic oracle on a clean in-memory Editor
    {
        mod::Document base_doc;
        (void)base_doc.insert_text({0, 0}, rng.utf8_text(48, true));
        const std::string initial_text = base_doc.all_text();

        mod::Editor undo_ed(std::move(base_doc), {}, false, {}, random_safe_config(rng, {}));
        (void)undo_ed.step(mod::ResizeEvent{40, 12});

        const std::size_t edit_steps = std::min<std::size_t>(ctx.steps / 2, 80);
        for (std::size_t s = 0; s < edit_steps; ++s) {
            const std::size_t op = rng.range(0, 99);
            if (op < 30) {
                undo_ed.apply_symbol(mod::Symbol::InsertChar, rng.random_codepoint());
            } else if (op < 42) {
                undo_ed.apply_macro(mod::Macro::EnterWithIndent);
            } else if (op < 52) {
                undo_ed.apply_symbol(mod::Symbol::Backspace);
            } else if (op < 60) {
                undo_ed.apply_symbol(mod::Symbol::Delete);
            } else if (op < 72) {
                const mod::Symbol nav = rng.pick<mod::Symbol>({
                    mod::Symbol::Left, mod::Symbol::Right, mod::Symbol::Up, mod::Symbol::Down,
                    mod::Symbol::Home, mod::Symbol::End, mod::Symbol::WordLeft, mod::Symbol::WordRight,
                });
                undo_ed.apply_symbol(nav, 0, rng.chance(1, 2));
            } else if (op < 82) {
                const mod::Macro m = rng.pick<mod::Macro>({
                    mod::Macro::Tab, mod::Macro::Unindent,
                    mod::Macro::ToggleComment, mod::Macro::DeleteWordBack,
                });
                undo_ed.apply_macro(m);
            } else if (op < 92) {
                (void)undo_ed.step(mod::PasteEvent{rng.utf8_text(16, true)});
            } else {
                // Mix in mid-stream undo/redo too (must still unwind cleanly to initial_text)
                undo_ed.apply_symbol(rng.chance(1, 2) ? mod::Symbol::Undo : mod::Symbol::Redo);
            }
            check_editor_invariants(undo_ed);
            ++ctx.ops;
        }

        const std::string final_text = undo_ed.document().all_text();

        // Unwind all undo groups back to the starting state, counting exact groups undone
        std::size_t undos_applied = 0;
        for (std::size_t u = 0; u < edit_steps * 4 + 16; ++u) {
            if (undo_ed.status_message() == "Nothing to undo") {
                break;
            }
            undo_ed.apply_symbol(mod::Symbol::Undo);
            check_editor_invariants(undo_ed);
            if (undo_ed.status_message() != "Nothing to undo") {
                ++undos_applied;
            }
        }
        FUZZ_CHECK_EQ(undo_ed.document().all_text(), initial_text,
                      "undoing all edits did not restore initial document text");

        // Replay the exact number of undone groups to reconstruct final_text
        for (std::size_t r = 0; r < undos_applied; ++r) {
            undo_ed.apply_symbol(mod::Symbol::Redo);
            check_editor_invariants(undo_ed);
        }
        FUZZ_CHECK_EQ(undo_ed.document().all_text(), final_text,
                      "redoing exact undone groups did not reconstruct final document text");

        // Redo any remaining future groups (from mid-stream Undo) and unwind back to initial_text again
        for (std::size_t r = 0; r < edit_steps * 4 + 16; ++r) {
            if (undo_ed.status_message() == "Nothing to redo") {
                break;
            }
            undo_ed.apply_symbol(mod::Symbol::Redo);
            check_editor_invariants(undo_ed);
        }
        for (std::size_t u = 0; u < edit_steps * 4 + 16; ++u) {
            if (undo_ed.status_message() == "Nothing to undo") {
                break;
            }
            undo_ed.apply_symbol(mod::Symbol::Undo);
            check_editor_invariants(undo_ed);
        }
        FUZZ_CHECK_EQ(undo_ed.document().all_text(), initial_text,
                      "second full undo pass did not restore initial document text");
    }
}
