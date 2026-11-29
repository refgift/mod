#include "test_framework.hpp"

#include "controller/editor.hpp"
#include "terminal/events.hpp"

#include <string>
#include <string_view>

namespace {

mod::StepResult send_key(mod::Editor& ed, mod::KeyCode code, char32_t cp = 0, mod::Modifiers mods = {}) {
    return ed.handle_event(mod::KeyEvent{code, cp, mods});
}

void type_ascii(mod::Editor& ed, std::string_view s) {
    for (const char c : s) {
        (void)send_key(ed, mod::KeyCode::Char, static_cast<char32_t>(static_cast<unsigned char>(c)));
    }
}

} // namespace

MOD_TEST(Mvc, typing_autoindent_utf8_and_undo_redo) {
    mod::Editor ed;
    type_ascii(ed, "  hello ");
    (void)send_key(ed, mod::KeyCode::Char, U'\u4E2D'); // 中
    (void)send_key(ed, mod::KeyCode::Enter);
    type_ascii(ed, "world");

    EXPECT_EQ(ed.document().line_count(), 2u);
    EXPECT_EQ(ed.document().line_text(0), std::string("  hello \xE4\xB8\xAD"));
    EXPECT_EQ(ed.document().line_text(1), std::string("  world"));

    // Backspace deletes full UTF-8 character cleanly
    (void)send_key(ed, mod::KeyCode::Up);
    (void)send_key(ed, mod::KeyCode::End);
    (void)send_key(ed, mod::KeyCode::Backspace);
    EXPECT_EQ(ed.document().line_text(0), std::string("  hello "));

    // Undo restores 中, redo deletes it again
    (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
    EXPECT_EQ(ed.document().line_text(0), std::string("  hello \xE4\xB8\xAD"));
    (void)send_key(ed, mod::KeyCode::Char, U'y', {.ctrl = true});
    EXPECT_EQ(ed.document().line_text(0), std::string("  hello "));
}

MOD_TEST(Mvc, selection_copy_cut_lossless_paste_and_osc52) {
    mod::Editor ed;
    const std::string md =
        "---\n"
        "- bullet\n"
        "+ plus\n"
        "| a | b |\n"
        "┌──┐";

    // Bracketed paste inserts verbatim in one undo step
    (void)ed.handle_event(mod::PasteEvent{md});
    EXPECT_EQ(ed.document().all_text(), md);
    EXPECT_TRUE(ed.modified());

    // Select all + Copy emits OSC 52 with verbatim content
    (void)send_key(ed, mod::KeyCode::Char, U'a', {.ctrl = true});
    auto copy_res = send_key(ed, mod::KeyCode::Char, U'c', {.ctrl = true});
    EXPECT_TRUE(copy_res.osc52_copy.has_value());
    EXPECT_EQ(*copy_res.osc52_copy, md);

    // Cut removes all and emits OSC 52
    auto cut_res = send_key(ed, mod::KeyCode::Char, U'x', {.ctrl = true});
    EXPECT_TRUE(cut_res.osc52_copy.has_value());
    EXPECT_EQ(*cut_res.osc52_copy, md);
    EXPECT_EQ(ed.document().all_text(), std::string(""));

    // Paste (Ctrl+V) restores verbatim
    (void)send_key(ed, mod::KeyCode::Char, U'v', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), md);

    // Single Ctrl+Z removes entire paste
    (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), std::string(""));
}

MOD_TEST(Mvc, regex_search_wrap_and_invalid_pattern) {
    mod::Editor ed;
    (void)ed.handle_event(mod::PasteEvent{"alpha 123\nbeta 456\nalpha 789"});
    ed.goto_position(1, 1);

    // Search via Ctrl+/
    (void)send_key(ed, mod::KeyCode::Char, U'/', {.ctrl = true});
    EXPECT_EQ(ed.active_token(), mod::TokenKind::Search);
    type_ascii(ed, "alpha [0-9]+");
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.active_token(), mod::TokenKind::None);
    EXPECT_EQ(ed.cursor().line, 2u);
    EXPECT_EQ(ed.cursor().col, 0u);

    // Next match wraps around to line 0
    (void)send_key(ed, mod::KeyCode::F3);
    EXPECT_EQ(ed.cursor().line, 0u);
    EXPECT_EQ(ed.cursor().col, 0u);

    // Invalid regex does not crash and reports error status
    (void)send_key(ed, mod::KeyCode::Char, U'/', {.ctrl = true});
    type_ascii(ed, "[unclosed");
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_TRUE(ed.status_message().find("Invalid regex") != std::string_view::npos);
}

MOD_TEST(Mvc, goto_line_numbers_view_grid_and_quit_guard) {
    mod::Editor ed;
    (void)ed.handle_event(mod::PasteEvent{"line one\nline two\nline three"});

    // Ctrl+G -> 2:6
    (void)send_key(ed, mod::KeyCode::Char, U'g', {.ctrl = true});
    type_ascii(ed, "2:6");
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.cursor().line, 1u);
    EXPECT_EQ(ed.cursor().col, 5u);

    // Render without line numbers
    mod::CellGrid g1 = ed.render(40, 5);
    EXPECT_EQ(g1.row_utf8(0), std::string("line one"));
    EXPECT_EQ(g1.row_utf8(1), std::string("line two"));
    EXPECT_EQ(g1.caret(), (std::pair<int, int>{5, 1}));

    // Toggle line numbers with F2
    (void)send_key(ed, mod::KeyCode::F2);
    EXPECT_TRUE(ed.show_line_numbers());
    mod::CellGrid g2 = ed.render(40, 5);
    EXPECT_EQ(g2.row_utf8(0), std::string("  1 line one"));
    EXPECT_EQ(g2.row_utf8(1), std::string("  2 line two"));
    EXPECT_EQ(g2.caret(), (std::pair<int, int>{9, 1}));

    // Modified Ctrl+Q guard: first press arms, second quits
    auto q1 = send_key(ed, mod::KeyCode::Char, U'q', {.ctrl = true});
    EXPECT_FALSE(q1.quit);
    EXPECT_TRUE(ed.status_message().find("Unsaved") != std::string_view::npos);

    auto q2 = send_key(ed, mod::KeyCode::Char, U'q', {.ctrl = true});
    EXPECT_TRUE(q2.quit);
}

MOD_TEST(Mvc, paste_into_search_prompt_uses_first_line) {
    mod::Editor ed;
    (void)ed.handle_event(mod::PasteEvent{"hello world\nsecond line"});
    ed.goto_position(1, 1);

    (void)send_key(ed, mod::KeyCode::Char, U'/', {.ctrl = true});
    (void)ed.handle_event(mod::PasteEvent{"second\nignored"});
    EXPECT_EQ(ed.prompt_text(), std::string_view("second"));
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.cursor().line, 1u);
    EXPECT_EQ(ed.cursor().col, 0u);
}

MOD_TEST(Mvc, replace_selection_undoes_and_redoes_atomically) {
    mod::Editor ed;
    type_ascii(ed, "hello world");
    // Select "world" via Shift+Left x5
    for (int i = 0; i < 5; ++i) {
        (void)send_key(ed, mod::KeyCode::Left, 0, {.shift = true});
    }
    EXPECT_EQ(ed.selected_text(), std::string("world"));

    // Replace selection via paste
    (void)ed.handle_event(mod::PasteEvent{"mod"});
    EXPECT_EQ(ed.document().all_text(), std::string("hello mod"));

    // One undo restores "hello world" completely
    (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), std::string("hello world"));

    // One redo restores "hello mod" completely
    (void)send_key(ed, mod::KeyCode::Char, U'y', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), std::string("hello mod"));
}
