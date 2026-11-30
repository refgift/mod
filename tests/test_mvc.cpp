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

MOD_TEST(Mvc, nesting_separate_braces_and_parens_and_f4_toggle) {
    mod::Document doc;
    (void)doc.insert_text({0, 0}, "{ { if ((a)) { } } }");
    mod::Editor ed(std::move(doc), "sample.cpp");
    EXPECT_TRUE(ed.colorize());
    EXPECT_EQ(ed.syntax_profile(), mod::SyntaxProfile::CLike);

    mod::CellGrid g = ed.render(40, 4);
    // "{ { if ((a)) { } } }"
    //  0 2    78 1011 13 15 17 19
    EXPECT_EQ(g.at(0, 0).quality, mod::Quality::Nest1);   // outer {
    EXPECT_EQ(g.at(2, 0).quality, mod::Quality::Nest2);   // inner {
    EXPECT_EQ(g.at(4, 0).quality, mod::Quality::Normal);  // 'i' in if stays normal
    EXPECT_EQ(g.at(7, 0).quality, mod::Quality::Nest1);   // outer ( starts at paren depth 1!
    EXPECT_EQ(g.at(8, 0).quality, mod::Quality::Nest2);   // inner ( is paren depth 2
    EXPECT_EQ(g.at(9, 0).quality, mod::Quality::Normal);  // 'a' stays normal
    EXPECT_EQ(g.at(10, 0).quality, mod::Quality::Nest2);  // inner )
    EXPECT_EQ(g.at(11, 0).quality, mod::Quality::Nest1);  // outer )
    EXPECT_EQ(g.at(13, 0).quality, mod::Quality::Nest3);  // 3rd brace {
    EXPECT_EQ(g.at(15, 0).quality, mod::Quality::Nest3);  // 3rd brace }
    EXPECT_EQ(g.at(17, 0).quality, mod::Quality::Nest2);  // 2nd brace }
    EXPECT_EQ(g.at(19, 0).quality, mod::Quality::Nest1);  // 1st brace }

    // F4 turns colorization off completely
    (void)send_key(ed, mod::KeyCode::F4);
    EXPECT_FALSE(ed.colorize());
    mod::CellGrid off = ed.render(40, 4);
    EXPECT_EQ(off.at(0, 0).quality, mod::Quality::Normal);
    EXPECT_EQ(off.at(7, 0).quality, mod::Quality::Normal);

    // F4 turns it back on
    (void)send_key(ed, mod::KeyCode::F4);
    EXPECT_TRUE(ed.colorize());
    mod::CellGrid on = ed.render(40, 4);
    EXPECT_EQ(on.at(0, 0).quality, mod::Quality::Nest1);

    // Plain markdown defaults to colorization off
    mod::Editor md_ed(mod::Document{}, "notes.md");
    EXPECT_FALSE(md_ed.colorize());
}

MOD_TEST(Mvc, nesting_deep_lisp_cyclic_and_lisp_syntax) {
    mod::Document doc;
    // 8 levels deep + Lisp quote '(...) + #\( char literal + ; comment + #| block |#
    (void)doc.insert_text(
        {0, 0},
        "((((((((x)))))))) ; (((\n"
        "(list '(a #\\( ) #| (( |# )"
    );
    mod::Editor ed(std::move(doc), "deep.lisp");
    EXPECT_TRUE(ed.colorize());
    EXPECT_EQ(ed.syntax_profile(), mod::SyntaxProfile::Lisp);

    mod::CellGrid g = ed.render(40, 4);
    // Depths 1..8 cycle through Nest1..Nest6, Nest1, Nest2
    EXPECT_EQ(g.at(0, 0).quality, mod::Quality::Nest1);
    EXPECT_EQ(g.at(1, 0).quality, mod::Quality::Nest2);
    EXPECT_EQ(g.at(2, 0).quality, mod::Quality::Nest3);
    EXPECT_EQ(g.at(3, 0).quality, mod::Quality::Nest4);
    EXPECT_EQ(g.at(4, 0).quality, mod::Quality::Nest5);
    EXPECT_EQ(g.at(5, 0).quality, mod::Quality::Nest6);
    EXPECT_EQ(g.at(6, 0).quality, mod::Quality::Nest1); // depth 7 wraps to Nest1
    EXPECT_EQ(g.at(7, 0).quality, mod::Quality::Nest2); // depth 8 wraps to Nest2
    EXPECT_EQ(g.at(9, 0).quality, mod::Quality::Nest2); // matching ) for depth 8
    EXPECT_EQ(g.at(16, 0).quality, mod::Quality::Nest1); // matching ) for depth 1
    // Commented parens stay Normal
    EXPECT_EQ(g.at(20, 0).quality, mod::Quality::Normal);

    // Line 1: "(list '(a #\( ) #| (( |# )"
    //          0     7       14         25
    EXPECT_EQ(g.at(0, 1).quality, mod::Quality::Nest1);  // (list
    EXPECT_EQ(g.at(7, 1).quality, mod::Quality::Nest2);  // '(a
    EXPECT_EQ(g.at(12, 1).quality, mod::Quality::Normal); // #\( ignored!
    EXPECT_EQ(g.at(14, 1).quality, mod::Quality::Nest2); // closes '(a
    EXPECT_EQ(g.at(19, 1).quality, mod::Quality::Normal); // inside #| ... |#
    EXPECT_EQ(g.at(25, 1).quality, mod::Quality::Nest1); // closes (list
}

MOD_TEST(Mvc, nesting_mismatch_recovery_live_recolor_and_ctrl_bracket) {
    mod::Document doc;
    (void)doc.insert_text({0, 0}, "{ ( }\n{ ok }");
    mod::Editor ed(std::move(doc), "bad.c");

    mod::CellGrid g = ed.render(40, 4);
    EXPECT_EQ(g.at(0, 0).quality, mod::Quality::Nest1);    // {
    EXPECT_EQ(g.at(2, 0).quality, mod::Quality::Nest1);    // (
    EXPECT_EQ(g.at(4, 0).quality, mod::Quality::Mismatch); // } mismatches (
    // Recovery unwinds cleanly so line 1 starts fresh at Nest1
    EXPECT_EQ(g.at(0, 1).quality, mod::Quality::Nest1);
    EXPECT_EQ(g.at(5, 1).quality, mod::Quality::Nest1);

    // Editing line 0 to add an unmatched '{' shifts line 1 to Nest2; undo restores Nest1
    ed.goto_position(1, 1);
    (void)send_key(ed, mod::KeyCode::Char, U'{');
    mod::CellGrid shifted = ed.render(40, 4);
    EXPECT_EQ(shifted.at(0, 1).quality, mod::Quality::Nest2);
    (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
    mod::CellGrid restored = ed.render(40, 4);
    EXPECT_EQ(restored.at(0, 1).quality, mod::Quality::Nest1);

    // Ctrl+] jumps between matching '{' and '}' on line 1
    ed.goto_position(2, 1);
    (void)send_key(ed, mod::KeyCode::Char, U']', {.ctrl = true});
    EXPECT_EQ(ed.cursor(), (mod::Position{1, 5}));
    (void)send_key(ed, mod::KeyCode::Char, U']', {.ctrl = true});
    EXPECT_EQ(ed.cursor(), (mod::Position{1, 0}));
}

MOD_TEST(Mvc, regex_replace_all_atomic_undo_and_redo) {
    mod::Editor ed;
    (void)ed.handle_event(mod::PasteEvent{"foo 1 foo 2\nbar\nfoo 3"});
    ed.goto_position(1, 1);

    // Ctrl+R -> pattern "foo ([0-9]+)" -> replacement "baz"
    (void)send_key(ed, mod::KeyCode::Char, U'r', {.ctrl = true});
    EXPECT_EQ(ed.active_token(), mod::TokenKind::ReplaceFind);
    type_ascii(ed, "foo [0-9]+");
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.active_token(), mod::TokenKind::ReplaceWith);
    type_ascii(ed, "baz");
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.active_token(), mod::TokenKind::None);

    EXPECT_EQ(ed.document().all_text(), std::string("baz baz\nbar\nbaz"));
    EXPECT_TRUE(ed.status_message().find("Replaced 3") != std::string_view::npos);

    // Single Ctrl+Z undoes ALL 3 replacements atomically
    (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), std::string("foo 1 foo 2\nbar\nfoo 3"));

    // Single Ctrl+Y reapplies ALL 3 replacements atomically
    (void)send_key(ed, mod::KeyCode::Char, U'y', {.ctrl = true});
    EXPECT_EQ(ed.document().all_text(), std::string("baz baz\nbar\nbaz"));
}

MOD_TEST(Mvc, toggle_comment_per_profile_and_multiline_selection) {
    // C-like: //
    {
        mod::Document doc;
        (void)doc.insert_text({0, 0}, "  int a = 1;\n  int b = 2;");
        mod::Editor ed(std::move(doc), "main.cpp");
        (void)send_key(ed, mod::KeyCode::Char, U'a', {.ctrl = true});
        (void)send_key(ed, mod::KeyCode::Char, U'k', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("  // int a = 1;\n  // int b = 2;"));

        // Toggle again uncomments both lines
        (void)send_key(ed, mod::KeyCode::Char, U'a', {.ctrl = true});
        (void)send_key(ed, mod::KeyCode::Char, U'k', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("  int a = 1;\n  int b = 2;"));

        // Single undo brings comments back
        (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("  // int a = 1;\n  // int b = 2;"));
    }

    // Lisp: ;
    {
        mod::Document doc;
        (void)doc.insert_text({0, 0}, "(+ 1 2)");
        mod::Editor ed(std::move(doc), "math.lisp");
        (void)send_key(ed, mod::KeyCode::Char, U'k', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("; (+ 1 2)"));
        (void)send_key(ed, mod::KeyCode::Char, U'k', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("(+ 1 2)"));
    }
}

MOD_TEST(Mvc, delete_word_back_and_smart_indent_with_config) {
    mod::Config cfg = mod::Config::defaults();
    cfg.tab_width = 2;
    cfg.spaces_for_tab = true;
    cfg.system_clipboard = false;

    mod::Editor ed(mod::Document{}, "app.cpp", false, {}, cfg);
    type_ascii(ed, "void f() {");
    (void)send_key(ed, mod::KeyCode::Enter);
    // Smart indent adds 2 spaces after '{'
    EXPECT_EQ(ed.document().line_text(1), std::string("  "));
    type_ascii(ed, "alpha beta");

    // Ctrl+W deletes "beta"
    (void)send_key(ed, mod::KeyCode::Char, U'w', {.ctrl = true});
    EXPECT_EQ(ed.document().line_text(1), std::string("  alpha "));

    // Tab inserts spaces to next 2-space tab stop (col 8 -> 2 spaces)
    (void)send_key(ed, mod::KeyCode::Tab);
    EXPECT_EQ(ed.document().line_text(1), std::string("  alpha   "));

    // system_clipboard=false suppresses OSC 52 on copy
    (void)send_key(ed, mod::KeyCode::Char, U'a', {.ctrl = true});
    auto res = send_key(ed, mod::KeyCode::Char, U'c', {.ctrl = true});
    EXPECT_FALSE(res.osc52_copy.has_value());
    EXPECT_FALSE(ed.clipboard().empty());
}

MOD_TEST(Mvc, soft_word_wrap_f5_layout_and_caret) {
    mod::Document doc;
    (void)doc.insert_text({0, 0}, "hello world again\nnext");
    mod::Editor ed(std::move(doc), "notes.md");
    EXPECT_FALSE(ed.word_wrap());

    // Toggle soft word wrap on with F5
    (void)send_key(ed, mod::KeyCode::F5);
    EXPECT_TRUE(ed.word_wrap());

    // Put cursor on 'a' of "again" (byte 12)
    ed.goto_position(1, 13);
    // Width 12: "hello world " (12 cols) wraps to row 0, "again" to row 1, "next" to row 2
    mod::CellGrid g = ed.render(12, 5);
    EXPECT_EQ(g.row_utf8(0), std::string("hello world"));
    EXPECT_EQ(g.row_utf8(1), std::string("again"));
    EXPECT_EQ(g.row_utf8(2), std::string("next"));
    EXPECT_EQ(g.caret(), (std::pair<int, int>{0, 1}));

    // Underlying document is untouched
    EXPECT_EQ(ed.document().line_count(), 2u);
    EXPECT_EQ(ed.document().line_text(0), std::string("hello world again"));

    // Status bar displays version by default and hides it when show_version=0
    mod::CellGrid wide = ed.render(60, 5);
    EXPECT_TRUE(wide.row_utf8(4).find("mod 0.1.0") != std::string::npos);

    mod::Config no_ver = mod::Config::parse("show_version=0\n");
    mod::Editor ed2(mod::Document{}, "notes.md", false, {}, no_ver);
    mod::CellGrid g_no_ver = ed2.render(60, 5);
    EXPECT_TRUE(g_no_ver.row_utf8(4).find("mod 0.1.0") == std::string::npos);
}

MOD_TEST(Mvc, goto_and_replace_keep_cursor_on_utf8_boundary) {
    mod::Document doc;
    (void)doc.insert_text({0, 0}, "a\xE4\xB8\xADz"); // "a中z" (bytes: 0='a', 1..3='中', 4='z')
    mod::Editor ed(std::move(doc));

    // Requesting column 3 (byte offset 2, middle of '中') must snap back to byte 1
    ed.goto_position(1, 3);
    EXPECT_EQ(ed.cursor().col, 1u);

    // Put cursor at byte 4 ('z'), then replace "a" with "a中" shifting bytes so old offset 4 lands inside '中'
    ed.goto_position(1, 5);
    EXPECT_EQ(ed.cursor().col, 4u);
    (void)send_key(ed, mod::KeyCode::Char, U'r', {.ctrl = true});
    type_ascii(ed, "a");
    (void)send_key(ed, mod::KeyCode::Enter);
    type_ascii(ed, "ab"); // line becomes "ab中z" (bytes: 0='a', 1='b', 2..4='中', 5='z') -> old byte 4 is inside '中'
    (void)send_key(ed, mod::KeyCode::Enter);
    EXPECT_EQ(ed.cursor().col, 2u);
}
