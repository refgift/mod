#include "util/clipboard.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace mod::clipboard {

namespace {

constexpr std::size_t kMaxPasteBytes = 10 * 1024 * 1024;

class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) noexcept : fd_(fd) {}
    ~UniqueFd() { close_now(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    [[nodiscard]] int get() const noexcept { return fd_; }
    void close_now() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_;
};

void redirect_to_devnull(int target_fd, int flags) noexcept {
    const int dn = ::open("/dev/null", flags);
    if (dn >= 0) {
        ::dup2(dn, target_fd);
        if (dn != target_fd) {
            ::close(dn);
        }
    }
}

int wait_child(pid_t pid) noexcept {
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return status;
}

} // namespace

bool run_copy_command(std::string_view cmd, std::string_view text) noexcept {
    if (cmd.empty()) {
        return false;
    }

    int pipefd[2]{-1, -1};
    if (::pipe(pipefd) != 0) {
        return false;
    }
    UniqueFd read_end(pipefd[0]);
    UniqueFd write_end(pipefd[1]);

    std::string cmd_z(cmd);
    const pid_t pid = ::fork();
    if (pid < 0) {
        return false;
    }
    if (pid == 0) {
        write_end.close_now();
        ::dup2(read_end.get(), STDIN_FILENO);
        read_end.close_now();
        redirect_to_devnull(STDOUT_FILENO, O_WRONLY);
        redirect_to_devnull(STDERR_FILENO, O_WRONLY);
        ::execl("/bin/sh", "sh", "-c", cmd_z.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }

    read_end.close_now();
    // Temporarily ignore SIGPIPE while writing to the child pipe.
    void (*prev_pipe)(int) = ::signal(SIGPIPE, SIG_IGN);
    const char* ptr = text.data();
    std::size_t rem = text.size();
    bool ok = true;
    while (rem > 0) {
        const ssize_t n = ::write(write_end.get(), ptr, rem);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ok = false;
            break;
        }
        ptr += n;
        rem -= static_cast<std::size_t>(n);
    }
    write_end.close_now();
    ::signal(SIGPIPE, prev_pipe);

    const int status = wait_child(pid);
    return ok && status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::optional<std::string> run_paste_command(std::string_view cmd) {
    if (cmd.empty()) {
        return std::nullopt;
    }

    int pipefd[2]{-1, -1};
    if (::pipe(pipefd) != 0) {
        return std::nullopt;
    }
    UniqueFd read_end(pipefd[0]);
    UniqueFd write_end(pipefd[1]);

    std::string cmd_z(cmd);
    const pid_t pid = ::fork();
    if (pid < 0) {
        return std::nullopt;
    }
    if (pid == 0) {
        read_end.close_now();
        ::dup2(write_end.get(), STDOUT_FILENO);
        write_end.close_now();
        redirect_to_devnull(STDIN_FILENO, O_RDONLY);
        redirect_to_devnull(STDERR_FILENO, O_WRONLY);
        ::execl("/bin/sh", "sh", "-c", cmd_z.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }

    write_end.close_now();
    std::string out;
    std::array<char, 8192> buf{};
    bool prev_cr = false;
    for (;;) {
        const ssize_t n = ::read(read_end.get(), buf.data(), buf.size());
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        for (ssize_t i = 0; i < n && out.size() < kMaxPasteBytes; ++i) {
            const char c = buf[static_cast<std::size_t>(i)];
            if (c == '\0') {
                prev_cr = false;
                continue;
            }
            if (c == '\r') {
                out.push_back('\n');
                prev_cr = true;
            } else if (c == '\n') {
                if (!prev_cr) {
                    out.push_back('\n');
                }
                prev_cr = false;
            } else {
                prev_cr = false;
                out.push_back(c);
            }
        }
    }
    read_end.close_now();

    const int status = wait_child(pid);
    if (status < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0 || out.empty()) {
        return std::nullopt;
    }
    return out;
}

} // namespace mod::clipboard
