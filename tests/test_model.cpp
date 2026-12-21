#include "test_framework.hpp"

#include "model/document.hpp"
#include "model/gap_buffer.hpp"
#include "model/undo.hpp"
#include "util/base64.hpp"
#include "util/utf8.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir() {
        std::string tmpl = (fs::temp_directory_path() / "mod_test_XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        char* created = ::mkdtemp(buf.data());
        if (created) {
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

MOD_TEST(Model, gap_buffer_basic_and_growth) {
    mod::GapBuffer gb("hello");
    EXPECT_EQ(gb.size(), 5u);
    EXPECT_EQ(gb.to_string(), std::string("hello"));

    gb.insert(0, "say ");
    EXPECT_EQ(gb.to_string(), std::string("say hello"));

    gb.insert(gb.size(), " world");
    EXPECT_EQ(gb.to_string(), std::string("say hello world"));

    gb.erase(4, 6);
    EXPECT_EQ(gb.to_string(), std::string("say world"));

    // Grow well past initial capacity
    for (int i = 0; i < 1000; ++i) {
        gb.insert(3, '!');
    }
    EXPECT_EQ(gb.size(), 1009u);
    EXPECT_EQ(gb.at(0), 's');
    EXPECT_EQ(gb.at(3), '!');
    EXPECT_EQ(gb.at(1008), 'd');
}

MOD_TEST(Model, gap_buffer_split_off) {
    mod::GapBuffer gb("abcdef");
    mod::GapBuffer tail = gb.split_off(2);
    EXPECT_EQ(gb.to_string(), std::string("ab"));
    EXPECT_EQ(tail.to_string(), std::string("cdef"));
}

MOD_TEST(Model, document_multiline_insert_and_erase) {
    mod::Document doc;
    EXPECT_EQ(doc.line_count(), 1u);

    auto end = doc.insert_text({0, 0}, "first\nsecond\nthird");
    EXPECT_EQ(doc.line_count(), 3u);
    EXPECT_EQ(end.line, 2u);
    EXPECT_EQ(end.col, 5u);
    EXPECT_EQ(doc.line_text(0), std::string("first"));
    EXPECT_EQ(doc.line_text(1), std::string("second"));
    EXPECT_EQ(doc.line_text(2), std::string("third"));

    std::string removed = doc.erase_range({0, 3}, {2, 2});
    EXPECT_EQ(removed, std::string("st\nsecond\nth"));
    EXPECT_EQ(doc.line_count(), 1u);
    EXPECT_EQ(doc.line_text(0), std::string("firird"));
}

MOD_TEST(Model, document_atomic_save_permissions_and_symlinks) {
    TempDir tmp;
    EXPECT_FALSE(tmp.path().empty());

    const fs::path target = tmp.path() / "real.txt";
    const fs::path link = tmp.path() / "link.txt";

    {
        std::ofstream f(target, std::ios::binary);
        f << "initial\ncontent";
    }
    EXPECT_EQ(::chmod(target.c_str(), 0751), 0);
    fs::create_symlink(target, link);

    auto loaded = mod::Document::load_file(link);
    EXPECT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->all_text(), std::string("initial\ncontent"));

    (void)loaded->insert_text({1, 7}, " updated");
    auto saved = loaded->save_file(link);
    EXPECT_TRUE(saved.has_value());

    // Symlink must still be a symlink, and permissions must be preserved on target.
    EXPECT_TRUE(fs::is_symlink(link));
    struct stat st {};
    EXPECT_EQ(::stat(target.c_str(), &st), 0);
    EXPECT_EQ(static_cast<unsigned>(st.st_mode & 0777u), 0751u);

    auto reloaded = mod::Document::load_file(target);
    EXPECT_TRUE(reloaded.has_value());
    EXPECT_EQ(reloaded->all_text(), std::string("initial\ncontent updated"));
}

MOD_TEST(Model, document_safety_guards) {
    TempDir tmp;

    // Directory refusal
    auto dir_res = mod::Document::load_file(tmp.path());
    EXPECT_FALSE(dir_res.has_value());
    EXPECT_EQ(dir_res.error().kind, mod::IoErrorKind::NotRegularFile);

    // Binary file (NUL byte) refusal
    const fs::path bin = tmp.path() / "bin.dat";
    {
        std::ofstream f(bin, std::ios::binary);
        const char bytes[] = {'a', 'b', '\0', 'c'};
        f.write(bytes, sizeof(bytes));
    }
    auto bin_res = mod::Document::load_file(bin);
    EXPECT_FALSE(bin_res.has_value());
    EXPECT_EQ(bin_res.error().kind, mod::IoErrorKind::BinaryFile);

    // Max file size refusal
    const fs::path big = tmp.path() / "big.txt";
    {
        std::ofstream f(big, std::ios::binary);
        f << std::string(200, 'x');
    }
    mod::LoadLimits tiny_file_limit{.max_file_bytes = 100, .max_memory_bytes = 1024 * 1024};
    auto big_res = mod::Document::load_file(big, tiny_file_limit);
    EXPECT_FALSE(big_res.has_value());
    EXPECT_EQ(big_res.error().kind, mod::IoErrorKind::TooLarge);

    // Max memory limit refusal
    mod::LoadLimits tiny_mem_limit{.max_file_bytes = 1024 * 1024, .max_memory_bytes = 32};
    auto mem_res = mod::Document::load_file(big, tiny_mem_limit);
    EXPECT_FALSE(mem_res.has_value());
    EXPECT_EQ(mem_res.error().kind, mod::IoErrorKind::OverMemoryLimit);

    // Missing file returns NotFound
    auto missing = mod::Document::load_file(tmp.path() / "does_not_exist.txt");
    EXPECT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().kind, mod::IoErrorKind::NotFound);
}

MOD_TEST(Model, undo_log_grouping_and_cap) {
    const std::size_t cap = (sizeof(mod::EditOp) + 16) * 4;
    mod::UndoLog log(cap);
    log.record(mod::EditOp{mod::EditKind::Insert, {0, 0}, "alpha", {0, 0}, {0, 5}, 1});
    log.record(mod::EditOp{mod::EditKind::Insert, {0, 5}, "beta", {0, 5}, {0, 9}, 2});
    EXPECT_EQ(log.undo_count(), 2u);

    auto op = log.pop_undo();
    EXPECT_TRUE(op.has_value());
    EXPECT_EQ(op->text, std::string("beta"));
    EXPECT_EQ(op->kind, mod::EditKind::Insert);
    EXPECT_EQ(op->text_end(), (mod::Position{0, 9}));
    {
        mod::EditOp del{mod::EditKind::Delete, {1, 2}, "ab\nc", {}, {}, 0};
        EXPECT_EQ(del.text_end(), (mod::Position{2, 1}));
    }
    log.push_redo(*op);
    EXPECT_EQ(log.redo_count(), 1u);

    // Recording a new edit invalidates redo
    log.record(mod::EditOp{mod::EditKind::Insert, {0, 5}, "gamma", {0, 5}, {0, 10}, 3});
    EXPECT_EQ(log.redo_count(), 0u);

    // Exceed cap: oldest entries evicted while keeping latest
    for (int i = 0; i < 20; ++i) {
        log.record(mod::EditOp{mod::EditKind::Insert, {0, 0}, "0123456789abcdef", {0, 0}, {0, 16}, static_cast<std::uint64_t>(i + 10)});
    }
    EXPECT_TRUE(log.total_bytes() <= cap);
    EXPECT_TRUE(log.undo_count() >= 1u);
    EXPECT_TRUE(log.undo_count() <= 4u);
}

MOD_TEST(Model, utf8_and_base64_helpers) {
    const std::string sample = "aé中🚀";
    auto [c0, l0] = mod::utf8::decode(sample, 0);
    EXPECT_EQ(c0, U'a');
    EXPECT_EQ(l0, 1u);

    auto [c1, l1] = mod::utf8::decode(sample, 1);
    EXPECT_EQ(c1, U'\u00E9');
    EXPECT_EQ(l1, 2u);

    auto [c2, l2] = mod::utf8::decode(sample, 3);
    EXPECT_EQ(c2, U'\u4E2D');
    EXPECT_EQ(l2, 3u);
    EXPECT_EQ(mod::utf8::codepoint_width(c2), 2);

    auto [c3, l3] = mod::utf8::decode(sample, 6);
    EXPECT_EQ(c3, U'\U0001F680');
    EXPECT_EQ(l3, 4u);
    EXPECT_EQ(mod::utf8::codepoint_width(c3), 2);

    EXPECT_EQ(mod::utf8::visual_column(sample, sample.size()), 6);
    EXPECT_EQ(mod::utf8::prev_char(sample, 10), 6u);
    EXPECT_EQ(mod::utf8::prev_char(sample, 6), 3u);
    EXPECT_EQ(mod::utf8::prev_char(sample, 3), 1u);
    EXPECT_EQ(mod::utf8::prev_char("", 0), 0u);
    EXPECT_EQ(mod::utf8::prev_char("", 1), 0u);
    EXPECT_EQ(mod::utf8::prev_char("", 64), 0u);

    // snap_to_boundary always lands on a valid UTF-8 character start (or string end)
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 0), 0u);
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 1), 1u);
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 2), 1u); // inside é
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 4), 3u); // inside 中
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 5), 3u); // inside 中
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 7), 6u); // inside 🚀
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 9), 6u); // inside 🚀
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 10), 10u);
    EXPECT_EQ(mod::utf8::snap_to_boundary(sample, 99), 10u);
    EXPECT_EQ(mod::utf8::snap_to_boundary("", 5), 0u);

    EXPECT_EQ(mod::base64::encode(""), std::string(""));
    EXPECT_EQ(mod::base64::encode("f"), std::string("Zg=="));
    EXPECT_EQ(mod::base64::encode("fo"), std::string("Zm8="));
    EXPECT_EQ(mod::base64::encode("foo"), std::string("Zm9v"));
    EXPECT_EQ(mod::base64::encode("foobar"), std::string("Zm9vYmFy"));
}
