#include "terminal/raw_terminal.hpp"

#include "terminal/ansi_encoder.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace mod {

namespace {

volatile sig_atomic_t g_winch_received = 0;
volatile sig_atomic_t g_term_fd = -1;
termios g_saved_termios{};
volatile sig_atomic_t g_saved_valid = 0;

void handle_sigwinch(int) noexcept {
    g_winch_received = 1;
}

void handle_fatal_signal(int sig) noexcept {
    if (g_saved_valid && g_term_fd >= 0) {
        const std::string_view exit_seq = AnsiEncoder::exit_sequence();
        const ssize_t ignored = ::write(STDOUT_FILENO, exit_seq.data(), exit_seq.size());
        (void)ignored;
        ::tcsetattr(static_cast<int>(g_term_fd), TCSAFLUSH, &g_saved_termios);
        g_saved_valid = 0;
    }
    ::signal(sig, SIG_DFL);
    ::raise(sig);
}

bool write_raw_fd(int fd, std::string_view bytes) noexcept {
    const char* ptr = bytes.data();
    std::size_t rem = bytes.size();
    while (rem > 0) {
        const ssize_t n = ::write(fd, ptr, rem);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        ptr += n;
        rem -= static_cast<std::size_t>(n);
    }
    return true;
}

} // namespace

RawTerminal::RawTerminal(int in_fd, int out_fd, termios saved) noexcept
    : in_fd_(in_fd), out_fd_(out_fd), saved_(saved), active_(true) {}

RawTerminal::RawTerminal(RawTerminal&& other) noexcept
    : in_fd_(other.in_fd_),
      out_fd_(other.out_fd_),
      saved_(other.saved_),
      active_(other.active_),
      decoder_(std::move(other.decoder_)),
      pending_(std::move(other.pending_)) {
    other.in_fd_ = -1;
    other.out_fd_ = -1;
    other.active_ = false;
}

RawTerminal& RawTerminal::operator=(RawTerminal&& other) noexcept {
    if (this != &other) {
        teardown();
        in_fd_ = other.in_fd_;
        out_fd_ = other.out_fd_;
        saved_ = other.saved_;
        active_ = other.active_;
        decoder_ = std::move(other.decoder_);
        pending_ = std::move(other.pending_);
        other.in_fd_ = -1;
        other.out_fd_ = -1;
        other.active_ = false;
    }
    return *this;
}

RawTerminal::~RawTerminal() {
    teardown();
}

void RawTerminal::teardown() noexcept {
    if (!active_) {
        return;
    }
    active_ = false;
    g_saved_valid = 0;
    g_term_fd = -1;
    (void)write_raw_fd(out_fd_, AnsiEncoder::exit_sequence());
    ::tcsetattr(in_fd_, TCSAFLUSH, &saved_);
}

std::expected<RawTerminal, std::string> RawTerminal::open() {
    if (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)) {
        return std::unexpected(std::string("Standard input/output is not a terminal"));
    }

    termios saved{};
    if (::tcgetattr(STDIN_FILENO, &saved) != 0) {
        return std::unexpected(std::string("tcgetattr failed: ") + std::strerror(errno));
    }

    termios raw = saved;
    ::cfmakeraw(&raw);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;

    if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        return std::unexpected(std::string("tcsetattr failed: ") + std::strerror(errno));
    }

    g_saved_termios = saved;
    g_term_fd = STDIN_FILENO;
    g_saved_valid = 1;
    g_winch_received = 0;

    struct sigaction sa_winch {};
    sa_winch.sa_handler = handle_sigwinch;
    sigemptyset(&sa_winch.sa_mask);
    sa_winch.sa_flags = 0;
    ::sigaction(SIGWINCH, &sa_winch, nullptr);

    struct sigaction sa_fatal {};
    sa_fatal.sa_handler = handle_fatal_signal;
    sigemptyset(&sa_fatal.sa_mask);
    sa_fatal.sa_flags = 0;
    ::sigaction(SIGTERM, &sa_fatal, nullptr);
    ::sigaction(SIGHUP, &sa_fatal, nullptr);

    RawTerminal term(STDIN_FILENO, STDOUT_FILENO, saved);
    if (!term.write_all(AnsiEncoder::enter_sequence())) {
        return std::unexpected(std::string("Failed to initialize terminal ANSI mode"));
    }
    return term;
}

std::pair<int, int> RawTerminal::size() const noexcept {
    struct winsize ws {};
    if (::ioctl(out_fd_, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        return {static_cast<int>(ws.ws_col), static_cast<int>(ws.ws_row)};
    }
    return {80, 24};
}

bool RawTerminal::write_all(std::string_view bytes) noexcept {
    if (!active_) {
        return false;
    }
    return write_raw_fd(out_fd_, bytes);
}

std::optional<Event> RawTerminal::next_event() {
    for (;;) {
        if (!pending_.empty()) {
            Event ev = std::move(pending_.front());
            pending_.pop_front();
            return ev;
        }

        if (g_winch_received) {
            g_winch_received = 0;
            const auto [cols, rows] = size();
            return ResizeEvent{cols, rows};
        }

        struct pollfd pfd {};
        pfd.fd = in_fd_;
        pfd.events = POLLIN;

        // 25 ms timeout only when disambiguating a bare Escape key; otherwise block cleanly.
        const int timeout_ms = decoder_.has_pending_escape() ? 25 : -1;
        const int rc = ::poll(&pfd, 1, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::nullopt;
        }
        if (rc == 0) {
            for (auto& ev : decoder_.flush_pending_escape()) {
                pending_.push_back(std::move(ev));
            }
            continue;
        }
        if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) {
            return std::nullopt;
        }

        std::array<std::byte, 4096> buf{};
        const ssize_t n = ::read(in_fd_, buf.data(), buf.size());
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            return std::nullopt;
        }
        if (n == 0) {
            // EOF: flush any pending Escape first, then exit.
            auto tail = decoder_.flush_pending_escape();
            if (!tail.empty()) {
                for (auto& ev : tail) {
                    pending_.push_back(std::move(ev));
                }
                continue;
            }
            return std::nullopt;
        }

        for (auto& ev : decoder_.feed(std::span<const std::byte>(buf.data(), static_cast<std::size_t>(n)))) {
            pending_.push_back(std::move(ev));
        }
    }
}

} // namespace mod
