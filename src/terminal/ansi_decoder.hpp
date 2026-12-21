#pragma once

#include "terminal/events.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mod {

class AnsiDecoder {
public:
    AnsiDecoder() = default;

    [[nodiscard]] std::vector<Event> feed(std::span<const std::byte> bytes);
    [[nodiscard]] std::vector<Event> feed(std::string_view bytes);

    // Call when a short timeout expires with no more bytes, to disambiguate bare Escape.
    [[nodiscard]] std::vector<Event> flush_pending_escape();

    [[nodiscard]] bool has_pending_escape() const noexcept {
        return state_ == State::Esc && !in_paste_;
    }
    [[nodiscard]] bool in_paste() const noexcept { return in_paste_; }

private:
    enum class State {
        Ground,
        Esc,
        Csi,
        Ss3,
        Utf8,
    };

    void process_byte(unsigned char b, std::vector<Event>& out);
    void process_paste_byte(unsigned char b, std::vector<Event>& out);
    void append_paste_byte(unsigned char b);
    void dispatch_csi(unsigned char final_byte, std::vector<Event>& out);
    void dispatch_ss3(unsigned char final_byte, std::vector<Event>& out);
    void emit_single_byte(unsigned char b, Modifiers mods, std::vector<Event>& out);

    State state_ = State::Ground;
    std::string csi_buf_;
    // Optional params after SS3 (Haiku/legacy: ESC O 2 B = Shift+Down)
    std::string ss3_param_;

    // Partial UTF-8 sequence accumulation
    std::string utf8_buf_;
    std::size_t utf8_expected_ = 0;

    // Bracketed paste state (ESC[200~ ... ESC[201~)
    bool in_paste_ = false;
    bool paste_prev_cr_ = false;
    std::string paste_buf_;
    std::size_t paste_end_match_ = 0;
};

} // namespace mod
