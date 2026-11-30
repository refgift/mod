#include "test_framework.hpp"

#include "controller/editor.hpp"
#include "model/safety.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir() {
        std::string tmpl = (fs::temp_directory_path() / "mod_safety_test_XXXXXX").string();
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

mod::StepResult send_key(mod::Editor& ed, mod::KeyCode code, char32_t cp = 0, mod::Modifiers mods = {}) {
    return ed.handle_event(mod::KeyEvent{code, cp, mods});
}

void type_ascii(mod::Editor& ed, std::string_view s) {
    for (const char c : s) {
        (void)send_key(ed, mod::KeyCode::Char, static_cast<char32_t>(static_cast<unsigned char>(c)));
    }
}

} // namespace

MOD_TEST(Safety, autosave_recovery_f6_restore_and_cleanup) {
    TempDir tmp;
    const fs::path file = tmp.path() / "work.txt";
    {
        std::ofstream f(file, std::ios::binary);
        f << "original";
    }

    mod::Config cfg = mod::Config::defaults();
    cfg.autosave_edits = 3;
    cfg.undo_dir = tmp.path() / "undo";

    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        ed.goto_position(1, 9);
        type_ascii(ed, "!!!");
        // 3 edits triggered automatic recovery file write
        EXPECT_TRUE(mod::safety::has_recovery_file(file));
    }

    // Original file on disk is still untouched
    auto orig = mod::Document::load_file(file);
    EXPECT_TRUE(orig.has_value());
    EXPECT_EQ(orig->all_text(), std::string("original"));

    // Reopening notifies recovery is available; F6 restores it and Ctrl+Z can even undo F6
    mod::Editor reopened = mod::Editor::open_file(file, cfg);
    EXPECT_TRUE(reopened.recovery_available());
    EXPECT_TRUE(reopened.status_message().find("F6") != std::string_view::npos);

    (void)send_key(reopened, mod::KeyCode::F6);
    EXPECT_EQ(reopened.document().all_text(), std::string("original!!!"));
    EXPECT_TRUE(reopened.modified());

    // Undo F6 restores "original", redo brings back "original!!!"
    (void)send_key(reopened, mod::KeyCode::Char, U'z', {.ctrl = true});
    EXPECT_EQ(reopened.document().all_text(), std::string("original"));
    (void)send_key(reopened, mod::KeyCode::Char, U'y', {.ctrl = true});
    EXPECT_EQ(reopened.document().all_text(), std::string("original!!!"));

    // Ctrl+S saves recovered content and removes the recovery file
    (void)send_key(reopened, mod::KeyCode::Char, U's', {.ctrl = true});
    EXPECT_FALSE(reopened.modified());
    EXPECT_FALSE(mod::safety::has_recovery_file(file));

    auto saved = mod::Document::load_file(file);
    EXPECT_TRUE(saved.has_value());
    EXPECT_EQ(saved->all_text(), std::string("original!!!"));
}

MOD_TEST(Safety, recovery_for_unsaved_new_file) {
    TempDir tmp;
    const fs::path file = tmp.path() / "draft.txt";
    mod::Config cfg = mod::Config::defaults();
    cfg.undo_dir = tmp.path() / "undo";

    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        type_ascii(ed, "unsaved draft");
        EXPECT_TRUE(ed.write_recovery_if_modified());
        EXPECT_TRUE(mod::safety::has_recovery_file(file));
    }

    mod::Editor reopened = mod::Editor::open_file(file, cfg);
    EXPECT_TRUE(reopened.recovery_available());
    (void)send_key(reopened, mod::KeyCode::F6);
    EXPECT_EQ(reopened.document().all_text(), std::string("unsaved draft"));
}

MOD_TEST(Safety, persistent_undo_across_sessions_and_permissions) {
    TempDir tmp;
    const fs::path file = tmp.path() / "code.cpp";
    const fs::path undo_dir = tmp.path() / "undo_store";
    {
        std::ofstream f(file, std::ios::binary);
        f << "int x = 1;";
    }

    mod::Config cfg = mod::Config::defaults();
    cfg.persistent_undo = true;
    cfg.undo_dir = undo_dir;

    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        ed.goto_position(1, 11);
        (void)ed.handle_event(mod::PasteEvent{"\nint y = 2;"});
        (void)send_key(ed, mod::KeyCode::Char, U's', {.ctrl = true});
        EXPECT_FALSE(ed.modified());
    }

    // Verify undo directory is 0700 and undo file is 0600
    struct stat dir_st {};
    EXPECT_EQ(::lstat(undo_dir.c_str(), &dir_st), 0);
    EXPECT_EQ(static_cast<unsigned>(dir_st.st_mode & 0777u), 0700u);
    const fs::path undo_file = mod::safety::undo_path_for(file, undo_dir);
    struct stat file_st {};
    EXPECT_EQ(::lstat(undo_file.c_str(), &file_st), 0);
    EXPECT_EQ(static_cast<unsigned>(file_st.st_mode & 0777u), 0600u);

    // Reopen in a brand-new session: Ctrl+Z undoes the previous session's paste!
    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        EXPECT_EQ(ed.document().all_text(), std::string("int x = 1;\nint y = 2;"));
        (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("int x = 1;"));
        (void)send_key(ed, mod::KeyCode::Char, U'y', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("int x = 1;\nint y = 2;"));
    }

    // External edit invalidates stale undo history (fingerprint mismatch)
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f << "externally modified";
    }
    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        (void)send_key(ed, mod::KeyCode::Char, U'z', {.ctrl = true});
        EXPECT_EQ(ed.document().all_text(), std::string("externally modified"));
        EXPECT_TRUE(ed.status_message().find("Nothing to undo") != std::string_view::npos);
    }
}

MOD_TEST(Safety, persistent_undo_disabled_in_config) {
    TempDir tmp;
    const fs::path file = tmp.path() / "plain.txt";
    const fs::path undo_dir = tmp.path() / "undo_off";
    {
        std::ofstream f(file, std::ios::binary);
        f << "hello";
    }

    mod::Config cfg = mod::Config::parse("persistent_undo=0\nautosave_edits=0\nautosave_seconds=0\n");
    cfg.undo_dir = undo_dir;
    EXPECT_FALSE(cfg.persistent_undo);
    EXPECT_EQ(cfg.autosave_edits, 0);
    EXPECT_EQ(cfg.autosave_seconds, 0);

    {
        mod::Editor ed = mod::Editor::open_file(file, cfg);
        type_ascii(ed, "X");
        (void)send_key(ed, mod::KeyCode::Char, U's', {.ctrl = true});
    }
    EXPECT_FALSE(fs::exists(mod::safety::undo_path_for(file, undo_dir)));
}
