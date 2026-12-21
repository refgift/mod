#pragma once

#include "terminal/events.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mod {

// Input decoder for keyboard/paste bytes arriving on a TTY.
//
// Layering (strict → private):
//   1. ECMA-48 / ISO 6429 control sequences
//      CSI = ESC [ | 0x9B   format: CSI P…P I…I F
//        P parameter bytes  0x30–0x3F  (0-9 : ; < = > ?)
//        I intermediate     0x20–0x2F
//        F final            0x40–0x7E
//      SS2 = ESC N | 0x8E   (one following byte)
//      SS3 = ESC O | 0x8F   (one following byte; DEC app-cursor keys)
//      Cursor keys (normal): CSI A/B/C/D  (= CUU/CUD/CUF/CUB finals)
//   2. DEC VT private: application cursor SS3 A/B/C/D/H/F
//   3. xterm PC-style modifiers (not ECMA-48): CSI 1 ; <mod> A  etc.
//   4. Compatibility (non-standard terminals): ESC O <mod> A  (Haiku 2024–2026)
//   5. xterm modifyOtherKeys / Kitty CSI-u (private finals ~ / u)
//
// Output side (AnsiEncoder) emits ECMA-48 SGR/CUP plus documented private modes
// (?1049 alt screen, ?2004 bracketed paste, ?2026 synchronized update).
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
        Csi,   // ECMA-48 CSI: collecting P then I, waiting for F
        Ss3,   // ECMA-48 SS3 / DEC app key (optional private mod digits)
        Ss2,   // ECMA-48 SS2 (single following byte)
        Utf8,
    };

    void process_byte(unsigned char b, std::vector<Event>& out);
    void process_paste_byte(unsigned char b, std::vector<Event>& out);
    void append_paste_byte(unsigned char b);
    void begin_csi() noexcept;
    void begin_ss3() noexcept;
    void cancel_csi() noexcept;
    void dispatch_csi(unsigned char final_byte, std::vector<Event>& out);
    void dispatch_ss3(unsigned char final_byte, std::vector<Event>& out);
    void emit_single_byte(unsigned char b, Modifiers mods, std::vector<Event>& out);

    State state_ = State::Ground;
    std::string csi_params_;   // ECMA-48 parameter bytes only (0x30–0x3F)
    std::string csi_intermed_; // ECMA-48 intermediate bytes (0x20–0x2F)
    // Private extension after SS3 (Haiku: ESC O 2 B = Shift+Down). Empty in pure ECMA-48.
    std::string ss3_param_;

    std::string utf8_buf_;
    std::size_t utf8_expected_ = 0;

    bool in_paste_ = false;
    bool paste_prev_cr_ = false;
    std::string paste_buf_;
    std::size_t paste_end_match_ = 0;
};

} // namespace mod
