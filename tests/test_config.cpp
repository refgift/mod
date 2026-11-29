#include "test_framework.hpp"

#include "config/config.hpp"
#include "terminal/ansi_encoder.hpp"
#include "util/clipboard.hpp"
#include "view/cell_grid.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir() {
        std::string tmpl = (fs::temp_directory_path() / "mod_cfg_test_XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (char* created = ::mkdtemp(buf.data())) {
            path_ = created;
        }
    }
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ec;
            fs::remove_all(path_, ec);
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

} // namespace

MOD_TEST(Config, parse_options_and_custom_palette) {
    const std::string text =
        "# comment\n"
        "tab_width = 2\n"
        "spaces_for_tab = 1\n"
        "show_line_numbers = on\n"
        "colorize = off\n"
        "word_wrap = true\n"
        "system_clipboard = 0\n"
        "clipboard_copy = cat > /dev/null\n"
        "clipboard_paste = printf 'hi'\n"
        "nest1_fg = 208\n"
        "nest2_fg = BRIGHT_GREEN\n"
        "mismatch_fg = DEFAULT\n"
        "mismatch_bg = MAGENTA\n";

    const mod::Config cfg = mod::Config::parse(text);
    EXPECT_EQ(cfg.tab_width, 2);
    EXPECT_TRUE(cfg.spaces_for_tab);
    EXPECT_EQ(cfg.show_line_numbers, mod::TriState::On);
    EXPECT_EQ(cfg.colorize, mod::TriState::Off);
    EXPECT_TRUE(cfg.word_wrap);
    EXPECT_FALSE(cfg.system_clipboard);
    EXPECT_EQ(cfg.clipboard_copy, std::string("cat > /dev/null"));
    EXPECT_EQ(cfg.clipboard_paste, std::string("printf 'hi'"));
    EXPECT_EQ(cfg.palette.for_quality(mod::Quality::Nest1).fg, 208);
    EXPECT_EQ(cfg.palette.for_quality(mod::Quality::Nest2).fg, 10);
    EXPECT_EQ(cfg.palette.for_quality(mod::Quality::Mismatch).fg, -1);
    EXPECT_EQ(cfg.palette.for_quality(mod::Quality::Mismatch).bg, 5);

    // Custom 256-color SGR emitted by AnsiEncoder
    mod::CellGrid g(4, 2);
    g.mark(0, 0, U'(');
    g.show(0, 0, mod::Quality::Nest1);
    const std::string ansi = mod::AnsiEncoder::diff(nullptr, g, cfg.palette);
    EXPECT_TRUE(ansi.find(";38;5;208m") != std::string::npos);
}

MOD_TEST(Config, write_default_if_missing_never_overwrites) {
    TempDir tmp;
    const fs::path p = tmp.path() / "mod" / "mod.conf";

    mod::Config::write_default_if_missing(p);
    EXPECT_TRUE(fs::exists(p));
    const mod::Config loaded_default = mod::Config::load_or_default(p);
    EXPECT_EQ(loaded_default.tab_width, 4);

    // Overwrite with custom content and verify write_default_if_missing preserves it
    {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f << "tab_width=8\n";
    }
    mod::Config::write_default_if_missing(p);
    const mod::Config loaded_custom = mod::Config::load_or_default(p);
    EXPECT_EQ(loaded_custom.tab_width, 8);
}

MOD_TEST(Config, external_clipboard_commands_roundtrip) {
    TempDir tmp;
    const fs::path clip_file = tmp.path() / "clip.txt";
    const std::string copy_cmd = "cat > '" + clip_file.string() + "'";
    const std::string paste_cmd = "cat '" + clip_file.string() + "'";

    EXPECT_TRUE(mod::clipboard::run_copy_command(copy_cmd, "line1\r\nline2"));
    auto pasted = mod::clipboard::run_paste_command(paste_cmd);
    EXPECT_TRUE(pasted.has_value());
    EXPECT_EQ(*pasted, std::string("line1\nline2"));
}
