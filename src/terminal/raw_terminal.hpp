#pragma once

#include "terminal/ansi_decoder.hpp"
#include "terminal/events.hpp"

#include <deque>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <termios.h>
#include <utility>

namespace mod {

// RAII guard for raw ANSI terminal mode.
// Ownership and lifetime are strictly lexical: constructor enters raw ANSI mode,
// destructor deterministically restores termios and leaves the alternate screen.
class RawTerminal {
public:
    [[nodiscard]] static std::expected<RawTerminal, std::string> open();
    ~RawTerminal();

    RawTerminal(const RawTerminal&) = delete;
    RawTerminal& operator=(const RawTerminal&) = delete;

    RawTerminal(RawTerminal&& other) noexcept;
    RawTerminal& operator=(RawTerminal&& other) noexcept;

    [[nodiscard]] std::pair<int, int> size() const noexcept;
    [[nodiscard]] bool write_all(std::string_view bytes) noexcept;
    [[nodiscard]] std::optional<Event> next_event(int idle_timeout_ms = -1);
    [[nodiscard]] bool terminated_by_signal() const noexcept;

private:
    explicit RawTerminal(int in_fd, int out_fd, termios saved) noexcept;
    void teardown() noexcept;

    int in_fd_ = -1;
    int out_fd_ = -1;
    termios saved_{};
    bool active_ = false;
    AnsiDecoder decoder_;
    std::deque<Event> pending_;
};

} // namespace mod
