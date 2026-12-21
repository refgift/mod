#include "model/safety.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace mod::safety {

namespace {

constexpr std::array<char, 4> kUndoMagic = {'M', 'O', 'D', 'U'};
constexpr std::uint32_t kUndoFormatVersion = 1;
constexpr std::size_t kMaxPersistedOps = 50000;
constexpr std::size_t kMaxOpTextBytes = 10 * 1024 * 1024;

class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}
    ~UniqueFd() { close_now(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    int close_now() noexcept {
        if (fd_ < 0) return 0;
        const int fd = fd_;
        fd_ = -1;
        return ::close(fd);
    }

private:
    int fd_;
};

class TempUnlinkGuard {
public:
    explicit TempUnlinkGuard(std::string path) : path_(std::move(path)) {}
    ~TempUnlinkGuard() {
        if (armed_ && !path_.empty()) {
            ::unlink(path_.c_str());
        }
    }
    TempUnlinkGuard(const TempUnlinkGuard&) = delete;
    TempUnlinkGuard& operator=(const TempUnlinkGuard&) = delete;
    void disarm() noexcept { armed_ = false; }
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

private:
    std::string path_;
    bool armed_ = true;
};

void hash_feed(std::uint64_t& h1, std::uint64_t& h2, std::string_view data) noexcept {
    for (const char ch : data) {
        const auto b = static_cast<unsigned char>(ch);
        // FNV-1a 64-bit
        h1 ^= b;
        h1 *= 1099511628211ULL;
        // Independent secondary mixing polynomial
        h2 = ((h2 << 5) + h2) ^ (static_cast<std::uint64_t>(b) * 0x9E3779B97F4A7C15ULL);
    }
}

std::string hex_u64(std::uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf, 16);
}

bool ensure_secure_dir(const std::filesystem::path& dir) noexcept {
    if (dir.empty()) {
        return false;
    }
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        return false;
    }
    struct stat st {};
    if (::lstat(dir.c_str(), &st) != 0) {
        return false;
    }
    if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
        return false;
    }
    if (st.st_uid != ::getuid()) {
        return false;
    }
    if ((st.st_mode & 0077u) != 0) {
        if (::chmod(dir.c_str(), 0700) != 0) {
            return false;
        }
    }
    return true;
}

void append_u8(std::string& out, std::uint8_t v) {
    out.push_back(static_cast<char>(v));
}

void append_u32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
    }
}

void append_u64(std::string& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
    }
}

bool read_u8(std::string_view buf, std::size_t& off, std::uint8_t& v) noexcept {
    if (off + 1 > buf.size()) return false;
    v = static_cast<std::uint8_t>(buf[off++]);
    return true;
}

bool read_u32(std::string_view buf, std::size_t& off, std::uint32_t& v) noexcept {
    if (off + 4 > buf.size()) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(static_cast<unsigned char>(buf[off + static_cast<std::size_t>(i)]))
             << (i * 8);
    }
    off += 4;
    return true;
}

bool read_u64(std::string_view buf, std::size_t& off, std::uint64_t& v) noexcept {
    if (off + 8 > buf.size()) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(buf[off + static_cast<std::size_t>(i)]))
             << (i * 8);
    }
    off += 8;
    return true;
}

void serialize_op(std::string& out, const EditOp& op) {
    append_u8(out, op.kind == EditKind::Insert ? 1u : 0u);
    append_u64(out, op.pos.line);
    append_u64(out, op.pos.col);
    append_u64(out, op.cursor_before.line);
    append_u64(out, op.cursor_before.col);
    append_u64(out, op.cursor_after.line);
    append_u64(out, op.cursor_after.col);
    append_u64(out, op.group_id);
    append_u32(out, static_cast<std::uint32_t>(op.text.size()));
    out.append(op.text);
}

bool deserialize_op(std::string_view buf, std::size_t& off, EditOp& op) {
    std::uint8_t ins = 0;
    std::uint64_t pl = 0, pc = 0, bl = 0, bc = 0, al = 0, ac = 0, gid = 0;
    std::uint32_t len = 0;
    if (!read_u8(buf, off, ins) ||
        !read_u64(buf, off, pl) || !read_u64(buf, off, pc) ||
        !read_u64(buf, off, bl) || !read_u64(buf, off, bc) ||
        !read_u64(buf, off, al) || !read_u64(buf, off, ac) ||
        !read_u64(buf, off, gid) || !read_u32(buf, off, len)) {
        return false;
    }
    if (len > kMaxOpTextBytes || off + len > buf.size()) {
        return false;
    }
    op.kind = (ins != 0) ? EditKind::Insert : EditKind::Delete;
    op.pos = {static_cast<std::size_t>(pl), static_cast<std::size_t>(pc)};
    op.cursor_before = {static_cast<std::size_t>(bl), static_cast<std::size_t>(bc)};
    op.cursor_after = {static_cast<std::size_t>(al), static_cast<std::size_t>(ac)};
    op.group_id = gid;
    op.text.assign(buf.data() + off, len);
    off += len;
    return true;
}

bool write_all_fd(int fd, std::string_view data) noexcept {
    const char* ptr = data.data();
    std::size_t rem = data.size();
    while (rem > 0) {
        const ssize_t n = ::write(fd, ptr, rem);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        ptr += n;
        rem -= static_cast<std::size_t>(n);
    }
    return true;
}

} // namespace

Fingerprint fingerprint_text(std::string_view text) noexcept {
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 5381ULL;
    hash_feed(h1, h2, text);
    return Fingerprint{h1, h2, text.size()};
}

Fingerprint fingerprint_document(const Document& doc) {
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 5381ULL;
    std::uint64_t total = 0;
    const std::size_t n = doc.line_count();
    for (std::size_t i = 0; i < n; ++i) {
        const std::string line = doc.line_text(i);
        hash_feed(h1, h2, line);
        total += line.size();
        if (i + 1 < n) {
            hash_feed(h1, h2, "\n");
            ++total;
        }
    }
    return Fingerprint{h1, h2, total};
}

std::filesystem::path recovery_path_for(const std::filesystem::path& file) {
    if (file.empty()) {
        return {};
    }
    const std::filesystem::path parent =
        file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
    const std::string name = "." + file.filename().string() + ".mod.recovery";
    return parent / name;
}

bool has_recovery_file(const std::filesystem::path& file) noexcept {
    if (file.empty()) {
        return false;
    }
    const std::filesystem::path rec = recovery_path_for(file);
    struct stat st {};
    return ::lstat(rec.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::expected<void, IoError> write_recovery_file(
    const Document& doc,
    const std::filesystem::path& file
) {
    const std::filesystem::path rec = recovery_path_for(file);
    if (rec.empty()) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, "No filename for recovery"});
    }
    return doc.save_file(rec);
}

void remove_recovery_file(const std::filesystem::path& file) noexcept {
    if (file.empty()) {
        return;
    }
    const std::filesystem::path rec = recovery_path_for(file);
    if (!rec.empty()) {
        ::unlink(rec.c_str());
    }
}

std::filesystem::path default_undo_dir() {
    const char* tmp = std::getenv("TMPDIR");
    const std::filesystem::path base = (tmp && *tmp) ? std::filesystem::path(tmp) : std::filesystem::path("/tmp");
    return base / ("mod-" + std::to_string(static_cast<unsigned long>(::getuid())));
}

std::filesystem::path undo_path_for(
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir
) {
    if (file.empty()) {
        return {};
    }
    std::error_code ec;
    std::filesystem::path key_path = std::filesystem::weakly_canonical(file, ec);
    if (ec || key_path.empty()) {
        key_path = file;
    }
    const Fingerprint fp = fingerprint_text(key_path.string());
    const std::filesystem::path dir = undo_dir.empty() ? default_undo_dir() : undo_dir;
    return dir / (hex_u64(fp.hash_a) + hex_u64(fp.hash_b) + ".undo");
}

bool save_undo_history(
    const UndoLog& log,
    const Document& doc,
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir
) {
    if (file.empty()) {
        return false;
    }
    const std::filesystem::path dir = undo_dir.empty() ? default_undo_dir() : undo_dir;
    if (!ensure_secure_dir(dir)) {
        return false;
    }
    const std::filesystem::path target = undo_path_for(file, dir);

    const auto& u_ops = log.undo_entries();
    const auto& r_ops = log.redo_entries();
    const std::size_t u_start = (u_ops.size() > kMaxPersistedOps) ? (u_ops.size() - kMaxPersistedOps) : 0;
    const std::size_t r_start = (r_ops.size() > kMaxPersistedOps) ? (r_ops.size() - kMaxPersistedOps) : 0;

    const Fingerprint fp = fingerprint_document(doc);
    std::string payload;
    payload.reserve(64 + log.total_bytes());
    payload.append(kUndoMagic.data(), kUndoMagic.size());
    append_u32(payload, kUndoFormatVersion);
    append_u64(payload, fp.hash_a);
    append_u64(payload, fp.hash_b);
    append_u64(payload, fp.byte_len);
    append_u32(payload, static_cast<std::uint32_t>(u_ops.size() - u_start));
    append_u32(payload, static_cast<std::uint32_t>(r_ops.size() - r_start));

    for (std::size_t i = u_start; i < u_ops.size(); ++i) {
        serialize_op(payload, u_ops[i]);
    }
    for (std::size_t i = r_start; i < r_ops.size(); ++i) {
        serialize_op(payload, r_ops[i]);
    }

    std::string tmpl = (dir / ".undo.tmp.XXXXXX").string();
    std::vector<char> tmpl_buf(tmpl.begin(), tmpl.end());
    tmpl_buf.push_back('\0');
    UniqueFd fd(::mkstemp(tmpl_buf.data()));
    if (!fd.valid()) {
        return false;
    }
    TempUnlinkGuard guard(std::string(tmpl_buf.data()));
    if (::fchmod(fd.get(), 0600) != 0) {
        return false;
    }
    if (!write_all_fd(fd.get(), payload) || fd.close_now() != 0) {
        return false;
    }
    if (::rename(guard.path().c_str(), target.c_str()) != 0) {
        return false;
    }
    guard.disarm();
    return true;
}

bool load_undo_history(
    UndoLog& log,
    const Document& doc,
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir
) {
    if (file.empty()) {
        return false;
    }
    const std::filesystem::path dir = undo_dir.empty() ? default_undo_dir() : undo_dir;
    const std::filesystem::path target = undo_path_for(file, dir);

    struct stat st {};
    if (::lstat(target.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::getuid()) {
        return false;
    }
    std::ifstream in(target, std::ios::binary);
    if (!in) {
        return false;
    }
    std::string buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (buf.size() < 40 || std::memcmp(buf.data(), kUndoMagic.data(), kUndoMagic.size()) != 0) {
        return false;
    }

    std::size_t off = 4;
    std::uint32_t ver = 0;
    Fingerprint saved_fp{};
    std::uint32_t u_count = 0;
    std::uint32_t r_count = 0;
    if (!read_u32(buf, off, ver) || ver != kUndoFormatVersion ||
        !read_u64(buf, off, saved_fp.hash_a) ||
        !read_u64(buf, off, saved_fp.hash_b) ||
        !read_u64(buf, off, saved_fp.byte_len) ||
        !read_u32(buf, off, u_count) ||
        !read_u32(buf, off, r_count)) {
        return false;
    }

    // Refuse stale history if file content changed externally!
    if (saved_fp != fingerprint_document(doc)) {
        return false;
    }
    if (u_count > kMaxPersistedOps || r_count > kMaxPersistedOps) {
        return false;
    }

    std::deque<EditOp> u_ops;
    std::deque<EditOp> r_ops;
    for (std::uint32_t i = 0; i < u_count; ++i) {
        EditOp op;
        if (!deserialize_op(buf, off, op)) return false;
        u_ops.push_back(std::move(op));
    }
    for (std::uint32_t i = 0; i < r_count; ++i) {
        EditOp op;
        if (!deserialize_op(buf, off, op)) return false;
        r_ops.push_back(std::move(op));
    }
    if (off != buf.size()) {
        return false;
    }

    log.restore(std::move(u_ops), std::move(r_ops));
    return true;
}

} // namespace mod::safety
