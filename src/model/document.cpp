#include "model/document.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mod {

namespace {

// RAII POSIX file descriptor owner (Local Certainty: never leaks an fd).
class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}
    ~UniqueFd() { close_now(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            close_now();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

    int close_now() noexcept {
        if (fd_ < 0) {
            return 0;
        }
        const int fd = fd_;
        fd_ = -1;
        return ::close(fd);
    }

private:
    int fd_;
};

class TempFileGuard {
public:
    explicit TempFileGuard(std::string path) : path_(std::move(path)) {}
    ~TempFileGuard() {
        if (armed_ && !path_.empty()) {
            ::unlink(path_.c_str());
        }
    }

    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;

    void disarm() noexcept { armed_ = false; }
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

private:
    std::string path_;
    bool armed_ = true;
};

[[nodiscard]] bool write_all_fd(int fd, std::string_view data) noexcept {
    const char* ptr = data.data();
    std::size_t remaining = data.size();
    while (remaining > 0) {
        const ssize_t written = ::write(fd, ptr, remaining);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        ptr += written;
        remaining -= static_cast<std::size_t>(written);
    }
    return true;
}

[[nodiscard]] std::string errno_message(std::string_view prefix, int err) {
    std::string msg(prefix);
    msg.append(": ");
    msg.append(std::strerror(err));
    return msg;
}

} // namespace

Document::Document() {
    lines_.emplace_back();
}

std::expected<Document, IoError>
Document::load_file(const std::filesystem::path& path, LoadLimits limits) {
    if (path.empty()) {
        return std::unexpected(IoError{IoErrorKind::Unreadable, "Empty filename"});
    }

    // Open non-blocking so opening a FIFO does not hang before fstat rejects it.
    UniqueFd fd(::open(path.c_str(), O_RDONLY | O_NONBLOCK));
    if (!fd.valid()) {
        const int err = errno;
        if (err == ENOENT) {
            return std::unexpected(IoError{IoErrorKind::NotFound, "File not found"});
        }
        if (err == EISDIR) {
            return std::unexpected(IoError{IoErrorKind::NotRegularFile, "Path is a directory"});
        }
        return std::unexpected(IoError{IoErrorKind::Unreadable, errno_message("Cannot open file", err)});
    }

    struct stat st {};
    if (::fstat(fd.get(), &st) != 0) {
        return std::unexpected(IoError{IoErrorKind::Unreadable, errno_message("Cannot stat file", errno)});
    }
    if (!S_ISREG(st.st_mode)) {
        return std::unexpected(IoError{IoErrorKind::NotRegularFile, "Not a regular file"});
    }
    if (st.st_size < 0 || static_cast<std::size_t>(st.st_size) > limits.max_file_bytes) {
        return std::unexpected(IoError{IoErrorKind::TooLarge, "File exceeds maximum allowed size"});
    }

    std::string raw;
    raw.reserve(static_cast<std::size_t>(st.st_size));
    std::array<char, 16384> chunk{};
    for (;;) {
        const ssize_t n = ::read(fd.get(), chunk.data(), chunk.size());
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(IoError{IoErrorKind::Unreadable, errno_message("Read failed", errno)});
        }
        if (n == 0) {
            break;
        }
        const auto count = static_cast<std::size_t>(n);
        if (raw.size() + count > limits.max_file_bytes) {
            return std::unexpected(IoError{IoErrorKind::TooLarge, "File exceeds maximum allowed size"});
        }
        if (std::memchr(chunk.data(), '\0', count) != nullptr) {
            return std::unexpected(IoError{IoErrorKind::BinaryFile, "Binary file (contains NUL byte)"});
        }
        raw.append(chunk.data(), count);
    }

    Document doc;
    doc.lines_.clear();

    std::size_t mem_bytes = 0;
    std::size_t start = 0;
    const auto add_line = [&](std::string_view segment) -> bool {
        // Strip trailing CR from CRLF line endings for clean editing.
        if (!segment.empty() && segment.back() == '\r') {
            segment.remove_suffix(1);
        }
        GapBuffer gb(segment);
        mem_bytes += sizeof(GapBuffer) + gb.capacity_bytes();
        if (mem_bytes > limits.max_memory_bytes) {
            return false;
        }
        doc.lines_.push_back(std::move(gb));
        return true;
    };

    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\n') {
            if (!add_line(std::string_view(raw.data() + start, i - start))) {
                return std::unexpected(IoError{IoErrorKind::OverMemoryLimit, "Document exceeds memory limit"});
            }
            start = i + 1;
        }
    }
    if (!add_line(std::string_view(raw.data() + start, raw.size() - start))) {
        return std::unexpected(IoError{IoErrorKind::OverMemoryLimit, "Document exceeds memory limit"});
    }

    if (doc.lines_.empty()) {
        doc.lines_.emplace_back();
    }
    return doc;
}

std::expected<void, IoError>
Document::save_file(const std::filesystem::path& path) const {
    if (path.empty()) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, "No filename specified"});
    }

    // Follow symlinks so atomic rename replaces the symlink target rather than unlinking the symlink.
    std::filesystem::path target = path;
    struct stat lst {};
    if (::lstat(path.c_str(), &lst) == 0 && S_ISLNK(lst.st_mode)) {
        char resolved[PATH_MAX];
        if (::realpath(path.c_str(), resolved) != nullptr) {
            target = resolved;
        }
    }

    struct stat existing_st {};
    const bool existed = (::stat(target.c_str(), &existing_st) == 0);
    if (existed && !S_ISREG(existing_st.st_mode)) {
        return std::unexpected(IoError{IoErrorKind::NotRegularFile, "Target is not a regular file"});
    }
    const mode_t mode = existed ? (existing_st.st_mode & 07777u) : 0644u;

    const std::filesystem::path parent = target.has_parent_path() ? target.parent_path() : std::filesystem::path(".");
    std::string tmpl = (parent / ".mod.tmp.XXXXXX").string();
    std::vector<char> tmpl_buf(tmpl.begin(), tmpl.end());
    tmpl_buf.push_back('\0');

    UniqueFd fd(::mkstemp(tmpl_buf.data()));
    if (!fd.valid()) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("Cannot create temp file", errno)});
    }
    TempFileGuard tmp_guard(std::string(tmpl_buf.data()));

    if (::fchmod(fd.get(), mode) != 0) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("Cannot set file permissions", errno)});
    }

    std::string line_buf;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        line_buf.clear();
        lines_[i].append_to(line_buf);
        if (i + 1 < lines_.size()) {
            line_buf.push_back('\n');
        }
        if (!write_all_fd(fd.get(), line_buf)) {
            return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("Write failed", errno)});
        }
    }

    if (::fsync(fd.get()) != 0) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("fsync failed", errno)});
    }
    if (fd.close_now() != 0) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("close failed", errno)});
    }

    if (::rename(tmp_guard.path().c_str(), target.c_str()) != 0) {
        return std::unexpected(IoError{IoErrorKind::WriteFailed, errno_message("Atomic rename failed", errno)});
    }
    tmp_guard.disarm();
    return {};
}

std::size_t Document::line_count() const noexcept {
    return lines_.size();
}

std::size_t Document::line_length(std::size_t line) const noexcept {
    if (line >= lines_.size()) {
        return 0;
    }
    return lines_[line].size();
}

std::string Document::line_text(std::size_t line) const {
    if (line >= lines_.size()) {
        return {};
    }
    return lines_[line].to_string();
}

Position Document::clamp(Position pos) const noexcept {
    if (lines_.empty()) {
        return {0, 0};
    }
    if (pos.line >= lines_.size()) {
        pos.line = lines_.size() - 1;
        pos.col = lines_[pos.line].size();
        return pos;
    }
    pos.col = std::min(pos.col, lines_[pos.line].size());
    return pos;
}

std::string Document::range_text(Position a, Position b) const {
    a = clamp(a);
    b = clamp(b);
    if (b < a) {
        std::swap(a, b);
    }
    if (a == b) {
        return {};
    }

    std::string out;
    if (a.line == b.line) {
        lines_[a.line].append_range_to(a.col, b.col - a.col, out);
        return out;
    }

    lines_[a.line].append_range_to(a.col, lines_[a.line].size() - a.col, out);
    out.push_back('\n');
    for (std::size_t ln = a.line + 1; ln < b.line; ++ln) {
        lines_[ln].append_to(out);
        out.push_back('\n');
    }
    lines_[b.line].append_range_to(0, b.col, out);
    return out;
}

std::string Document::all_text() const {
    if (lines_.empty()) {
        return {};
    }
    const Position end{lines_.size() - 1, lines_.back().size()};
    return range_text({0, 0}, end);
}

Position Document::insert_text(Position pos, std::string_view text) {
    pos = clamp(pos);
    if (text.empty()) {
        return pos;
    }

    const std::size_t first_nl = text.find('\n');
    if (first_nl == std::string_view::npos) {
        lines_[pos.line].insert(pos.col, text);
        return {pos.line, pos.col + text.size()};
    }

    // Multi-line insert: split current line at pos.col, insert middle lines, join tail.
    GapBuffer tail = lines_[pos.line].split_off(pos.col);
    lines_[pos.line].insert(pos.col, text.substr(0, first_nl));

    std::vector<GapBuffer> inserted;
    std::size_t start = first_nl + 1;
    while (true) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) {
            break;
        }
        inserted.emplace_back(text.substr(start, nl - start));
        start = nl + 1;
    }

    const std::string_view last_seg = text.substr(start);
    const std::size_t end_col = last_seg.size();
    GapBuffer last_line(last_seg);
    std::string tail_str = tail.to_string();
    last_line.insert(last_line.size(), tail_str);
    inserted.push_back(std::move(last_line));

    const std::size_t end_line = pos.line + inserted.size();
    lines_.insert(
        lines_.begin() + static_cast<std::ptrdiff_t>(pos.line + 1),
        std::make_move_iterator(inserted.begin()),
        std::make_move_iterator(inserted.end())
    );
    return {end_line, end_col};
}

std::string Document::erase_range(Position a, Position b) {
    a = clamp(a);
    b = clamp(b);
    if (b < a) {
        std::swap(a, b);
    }
    if (a == b) {
        return {};
    }

    std::string removed = range_text(a, b);

    if (a.line == b.line) {
        lines_[a.line].erase(a.col, b.col - a.col);
        return removed;
    }

    std::string suffix;
    lines_[b.line].append_range_to(b.col, lines_[b.line].size() - b.col, suffix);

    lines_[a.line].erase(a.col, lines_[a.line].size() - a.col);
    lines_[a.line].insert(a.col, suffix);

    lines_.erase(
        lines_.begin() + static_cast<std::ptrdiff_t>(a.line + 1),
        lines_.begin() + static_cast<std::ptrdiff_t>(b.line + 1)
    );
    return removed;
}

} // namespace mod
