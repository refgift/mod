#pragma once

#include "controller/editor.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mod {

// Internal implementation helpers shared across editor_*.cpp translation units.
struct EditorOps {
    // Low-level edit & undo helpers (editor_edit.cpp)
    static std::uint64_t next_gid(Editor& ed) noexcept;
    static void record_insert(Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid);
    static void record_delete(Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid);
    static void erase_selection_if_active(Editor& ed, std::uint64_t gid);
    static void insert_at_cursor(Editor& ed, std::string_view text);
    static void do_backspace(Editor& ed);
    static void do_delete(Editor& ed);
    static void do_delete_word_back(Editor& ed);
    static void do_undo(Editor& ed);
    static void do_redo(Editor& ed);
    static void copy_to_clipboards(Editor& ed, std::string text);
    static void handle_paste(Editor& ed, std::string_view text);

    // Motion helpers (editor_motion.cpp)
    static bool is_word_byte(unsigned char c) noexcept;
    static std::size_t prev_word_col(std::string_view line, std::size_t start_col) noexcept;
    static void move_cursor(Editor& ed, Position target, bool extend) noexcept;
    static void move_horizontal(Editor& ed, bool right, bool extend);
    static void move_vertical(Editor& ed, std::ptrdiff_t delta, bool extend);
    static void move_word(Editor& ed, bool forward, bool extend);

    // Structured text & search helpers (editor_text.cpp)
    static void do_enter_indent(Editor& ed);
    static void do_tab(Editor& ed);
    static void do_unindent(Editor& ed);
    static void do_toggle_comment(Editor& ed);
    static void run_search(Editor& ed, std::string_view pattern, bool from_next_char);
    static void run_replace_all(Editor& ed, std::string_view pattern, std::string_view replacement);

    // File I/O, autosave & recovery helpers (editor_io.cpp)
    static void sync_group_seq(Editor& ed) noexcept;
    static void maybe_autosave(Editor& ed, bool timer_tick);
    static void do_save(Editor& ed);
    static void do_restore_recovery(Editor& ed);
};

} // namespace mod
