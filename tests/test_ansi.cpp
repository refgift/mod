#include "test_framework.hpp"

#include "terminal/ansi_decoder.hpp"
#include "terminal/ansi_encoder.hpp"
#include "view/cell_grid.hpp"

#include <string>
#include <variant>

MOD_TEST(Ansi, decoder_ascii_utf8_and_controls) {
    mod::AnsiDecoder dec;
    // 0x1D / 0x1F: Unix = Ctrl+] / Ctrl+_; Haiku BeOS arrow bytes = Right / Down.
    auto evs = dec.feed("a\xC3\xA9\xE4\xB8\xAD\x01\x1D\x1F\r\t\x7F");
    EXPECT_EQ(evs.size(), 9u);

    EXPECT_EQ(std::get<mod::KeyEvent>(evs[0]), (mod::KeyEvent{mod::KeyCode::Char, U'a', {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[1]), (mod::KeyEvent{mod::KeyCode::Char, U'\u00E9', {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[2]), (mod::KeyEvent{mod::KeyCode::Char, U'\u4E2D', {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[3]), (mod::KeyEvent{mod::KeyCode::Char, U'a', {.ctrl = true}}));
#if defined(__HAIKU__)
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[4]), (mod::KeyEvent{mod::KeyCode::Right, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[5]), (mod::KeyEvent{mod::KeyCode::Down, 0, {}}));
#else
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[4]), (mod::KeyEvent{mod::KeyCode::Char, U']', {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[5]), (mod::KeyEvent{mod::KeyCode::Char, U'/', {.ctrl = true}}));
#endif
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[6]), (mod::KeyEvent{mod::KeyCode::Enter, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[7]), (mod::KeyEvent{mod::KeyCode::Tab, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[8]), (mod::KeyEvent{mod::KeyCode::Backspace, 0, {}}));
}

MOD_TEST(Ansi, decoder_csi_ss3_modifiers_and_modern_protocols) {
    mod::AnsiDecoder dec;
    auto evs = dec.feed(
        "\x1b[A"          // Up
        "\x1b[1;5D"       // Ctrl+Left
        "\x1b[1;2C"       // Shift+Right
        "\x1b[Z"          // BackTab
        "\x1bOQ"          // SS3 F2
        "\x1b[27;5;47~"   // xterm modifyOtherKeys Ctrl+/
        "\x1b[47;5u"      // Kitty CSI-u Ctrl+/
        "\x1b[3~"         // Delete
        "\x9B" "1;2A"     // 8-bit C1 CSI Shift+Up
        "\x8F" "D"        // 8-bit C1 SS3 Left
    );
    EXPECT_EQ(evs.size(), 10u);
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[0]), (mod::KeyEvent{mod::KeyCode::Up, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[1]), (mod::KeyEvent{mod::KeyCode::Left, 0, {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[2]), (mod::KeyEvent{mod::KeyCode::Right, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[3]), (mod::KeyEvent{mod::KeyCode::BackTab, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[4]), (mod::KeyEvent{mod::KeyCode::F2, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[5]), (mod::KeyEvent{mod::KeyCode::Char, U'/', {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[6]), (mod::KeyEvent{mod::KeyCode::Char, U'/', {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[7]), (mod::KeyEvent{mod::KeyCode::Delete, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[8]), (mod::KeyEvent{mod::KeyCode::Up, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[9]), (mod::KeyEvent{mod::KeyCode::Left, 0, {}}));
}

MOD_TEST(Ansi, decoder_ecma48_csi_params_and_intermediates) {
    mod::AnsiDecoder dec;
    // ECMA-48 CUU with Pn (count ignored for key input); intermediate bytes ignored for keys
    auto evs = dec.feed(
        "\x1b[5A"           // CSI Pn A  (CUU)
        "\x1b[1;2A"         // xterm private mod on CSI (Shift+Up)
        "\x1b[  q"          // CSI SP q (DECSCUSR-ish) — intermediates, ignored final for keys
        "\x1b[A"            // plain Up after cancel path
    );
    EXPECT_EQ(evs.size(), 3u);
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[0]), (mod::KeyEvent{mod::KeyCode::Up, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[1]), (mod::KeyEvent{mod::KeyCode::Up, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[2]), (mod::KeyEvent{mod::KeyCode::Up, 0, {}}));
}

MOD_TEST(Ansi, decoder_haiku_style_modified_arrows_and_home_end) {
    // Current Haiku CSI form + legacy Haiku SS3-with-mod-digit form (ESC O 2 B).
    // The legacy form previously left the final letter as a bare insert (Shift+Down → 'B').
    mod::AnsiDecoder dec;
    auto evs = dec.feed(
        "\x1b[A"          // Up
        "\x1bOA"          // Up (application cursor / DECCKM)
        "\x1b[1;2D"       // Shift+Left (selection, modern CSI)
        "\x1b[1;5C"       // Ctrl+Right
        "\x1b[1;2H"       // Shift+Home
        "\x1b[1;2F"       // Shift+End
        "\x1bOH"          // Home SS3
        "\x1bOF"          // End SS3
        "\x1bO2B"         // Legacy Haiku Shift+Down (must NOT insert 'B')
        "\x1bO2A"         // Legacy Haiku Shift+Up
        "\x1bO5D"         // Legacy Haiku Ctrl+Left
        "\x1bO2C"         // Legacy Haiku Shift+Right
        "\x1b[1;2B"       // Modern CSI Shift+Down
    );
    EXPECT_EQ(evs.size(), 13u);
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[0]), (mod::KeyEvent{mod::KeyCode::Up, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[1]), (mod::KeyEvent{mod::KeyCode::Up, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[2]), (mod::KeyEvent{mod::KeyCode::Left, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[3]), (mod::KeyEvent{mod::KeyCode::Right, 0, {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[4]), (mod::KeyEvent{mod::KeyCode::Home, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[5]), (mod::KeyEvent{mod::KeyCode::End, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[6]), (mod::KeyEvent{mod::KeyCode::Home, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[7]), (mod::KeyEvent{mod::KeyCode::End, 0, {}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[8]), (mod::KeyEvent{mod::KeyCode::Down, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[9]), (mod::KeyEvent{mod::KeyCode::Up, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[10]), (mod::KeyEvent{mod::KeyCode::Left, 0, {.ctrl = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[11]), (mod::KeyEvent{mod::KeyCode::Right, 0, {.shift = true}}));
    EXPECT_EQ(std::get<mod::KeyEvent>(evs[12]), (mod::KeyEvent{mod::KeyCode::Down, 0, {.shift = true}}));
}

MOD_TEST(Ansi, decoder_split_chunks_and_bare_escape) {
    mod::AnsiDecoder dec;

    // Split a 3-byte UTF-8 char and CSI sequence across single-byte feeds
    EXPECT_TRUE(dec.feed("\xE4").empty());
    EXPECT_TRUE(dec.feed("\xB8").empty());
    auto ev1 = dec.feed("\xAD");
    EXPECT_EQ(ev1.size(), 1u);
    EXPECT_EQ(std::get<mod::KeyEvent>(ev1[0]).cp, U'\u4E2D');

    // Bare Escape remains pending until flushed
    EXPECT_TRUE(dec.feed("\x1b").empty());
    EXPECT_TRUE(dec.has_pending_escape());
    auto esc = dec.flush_pending_escape();
    EXPECT_EQ(esc.size(), 1u);
    EXPECT_EQ(std::get<mod::KeyEvent>(esc[0]).code, mod::KeyCode::Escape);
    EXPECT_FALSE(dec.has_pending_escape());
}

MOD_TEST(Ansi, decoder_bracketed_paste_lossless_and_split_end) {
    mod::AnsiDecoder dec;

    // Stray end marker outside paste mode is ignored
    EXPECT_TRUE(dec.feed("\x1b[201~").empty());

    const std::string payload =
        "---\r\n"
        "- item\r"
        "+ added\n"
        "| col1 | col2 |\n"
        "┌──┐\n"
        "\tindented";

    // Feed paste with embedded Ctrl+Q / Ctrl+S (should not fire commands) and split end marker
    EXPECT_TRUE(dec.feed("\x1b[200~").empty());
    EXPECT_TRUE(dec.in_paste());
    EXPECT_TRUE(dec.feed(payload).empty());
    EXPECT_TRUE(dec.feed("\x11\x13").empty()); // Ctrl+Q, Ctrl+S inside paste
    EXPECT_TRUE(dec.feed("\x1b[20").empty());
    auto evs = dec.feed("1~");
    EXPECT_FALSE(dec.in_paste());
    EXPECT_EQ(evs.size(), 1u);

    const auto& paste = std::get<mod::PasteEvent>(evs[0]);
    const std::string expected =
        "---\n"
        "- item\n"
        "+ added\n"
        "| col1 | col2 |\n"
        "┌──┐\n"
        "\tindented";
    EXPECT_EQ(paste.text, expected);
}

MOD_TEST(Ansi, encoder_diff_and_osc52) {
    mod::CellGrid g1(10, 3);
    g1.mark(0, 0, U'H');
    g1.show(0, 0, mod::Quality::Normal);
    g1.mark(1, 0, U'i');
    g1.show(1, 0, mod::Quality::Normal);
    g1.mark(2, 0, U'\u4E2D'); // wide 2-col glyph
    g1.show(2, 0, mod::Quality::Match);
    g1.set_caret(4, 0);

    const std::string full = mod::AnsiEncoder::diff(nullptr, g1);
    EXPECT_TRUE(full.find("\x1b[?2026h") != std::string::npos);
    EXPECT_TRUE(full.find("\x1b[?2026l") != std::string::npos);
    EXPECT_TRUE(full.find("Hi") != std::string::npos);
    EXPECT_TRUE(full.find("\xE4\xB8\xAD") != std::string::npos);

    // Identical frame emits zero bytes
    const std::string same = mod::AnsiEncoder::diff(&g1, g1);
    EXPECT_TRUE(same.empty());

    // Changing one cell emits a tiny incremental update
    mod::CellGrid g2 = g1;
    g2.mark(1, 0, U'o');
    g2.show(1, 0, mod::Quality::Normal);
    const std::string delta = mod::AnsiEncoder::diff(&g1, g2);
    EXPECT_FALSE(delta.empty());
    EXPECT_TRUE(delta.size() < full.size());
    EXPECT_TRUE(delta.find('o') != std::string::npos);
    EXPECT_TRUE(delta.find("\xE4\xB8\xAD") == std::string::npos);

    // OSC 52 encoding + 100 KB cap
    EXPECT_EQ(mod::AnsiEncoder::osc52_copy("hello"), std::string("\x1b]52;c;aGVsbG8=\x07"));
    const std::string huge(mod::AnsiEncoder::kMaxOsc52Bytes + 1, 'a');
    EXPECT_TRUE(mod::AnsiEncoder::osc52_copy(huge).empty());
}
