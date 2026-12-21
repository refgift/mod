#include "terminal/ansi_decoder.hpp"

#include "util/utf8.hpp"

#include <cctype>
#include <charconv>

namespace mod {

namespace {

constexpr std::string_view kPasteEnd = "\x1b[201~";

Modifiers decode_xterm_mods(int mod_param) noexcept {
    Modifiers m{};
    if (mod_param <= 1) {
        return m;
    }
    const int bits = mod_param - 1;
    m.shift = (bits & 1) != 0;
    m.alt = (bits & 2) != 0;
    m.ctrl = (bits & 4) != 0;
    return m;
}

std::vector<int> parse_csi_params(std::string_view s) {
    std::vector<int> params;
    std::size_t i = 0;
    while (i <= s.size()) {
        std::size_t sep = s.find(';', i);
        if (sep == std::string_view::npos) {
            sep = s.size();
        }
        std::string_view token = s.substr(i, sep - i);
        // Strip sub-parameters separated by ':' (e.g. Kitty event types 47;5:1u)
        if (const std::size_t colon = token.find(':'); colon != std::string_view::npos) {
            token = token.substr(0, colon);
        }
        int val = 0;
        if (!token.empty()) {
            std::from_chars(token.data(), token.data() + token.size(), val);
        }
        params.push_back(val);
        if (sep == s.size()) {
            break;
        }
        i = sep + 1;
    }
    return params;
}

KeyEvent make_codepoint_key(char32_t cp, Modifiers mods) noexcept {
    if (cp == 13) {
        return KeyEvent{KeyCode::Enter, 0, mods};
    }
    if (cp == 9) {
        if (mods.shift && !mods.ctrl && !mods.alt) {
            return KeyEvent{KeyCode::BackTab, 0, {}};
        }
        return KeyEvent{KeyCode::Tab, 0, mods};
    }
    if (cp == 27) {
        return KeyEvent{KeyCode::Escape, 0, mods};
    }
    if (cp == 127 || cp == 8) {
        return KeyEvent{KeyCode::Backspace, 0, mods};
    }
    // Normalize Ctrl+Uppercase to Ctrl+lowercase unless Shift is explicitly held.
    if (mods.ctrl && cp >= U'A' && cp <= U'Z' && !mods.shift) {
        cp = cp - U'A' + U'a';
    }
    return KeyEvent{KeyCode::Char, cp, mods};
}

} // namespace

std::vector<Event> AnsiDecoder::feed(std::span<const std::byte> bytes) {
    std::vector<Event> out;
    for (const std::byte raw : bytes) {
        process_byte(static_cast<unsigned char>(raw), out);
    }
    return out;
}

std::vector<Event> AnsiDecoder::feed(std::string_view bytes) {
    std::vector<Event> out;
    for (const char ch : bytes) {
        process_byte(static_cast<unsigned char>(ch), out);
    }
    return out;
}

std::vector<Event> AnsiDecoder::flush_pending_escape() {
    std::vector<Event> out;
    if (state_ == State::Esc && !in_paste_) {
        state_ = State::Ground;
        out.emplace_back(KeyEvent{KeyCode::Escape, 0, {}});
    }
    return out;
}

void AnsiDecoder::append_paste_byte(unsigned char b) {
    if (b == 0) {
        paste_prev_cr_ = false;
        return;
    }
    if (b == '\r') {
        paste_buf_.push_back('\n');
        paste_prev_cr_ = true;
        return;
    }
    if (b == '\n') {
        if (!paste_prev_cr_) {
            paste_buf_.push_back('\n');
        }
        paste_prev_cr_ = false;
        return;
    }
    paste_prev_cr_ = false;
    // Preserve tabs and all printable ASCII + UTF-8 bytes verbatim; drop raw C0 controls.
    if (b == '\t' || b >= 0x20) {
        paste_buf_.push_back(static_cast<char>(b));
    }
}

void AnsiDecoder::process_paste_byte(unsigned char b, std::vector<Event>& out) {
    if (b == static_cast<unsigned char>(kPasteEnd[paste_end_match_])) {
        ++paste_end_match_;
        if (paste_end_match_ == kPasteEnd.size()) {
            in_paste_ = false;
            paste_end_match_ = 0;
            paste_prev_cr_ = false;
            out.emplace_back(PasteEvent{std::move(paste_buf_)});
            paste_buf_.clear();
        }
        return;
    }

    if (paste_end_match_ > 0) {
        // Previously matched prefix was not the end marker; flush those bytes safely.
        for (std::size_t i = 0; i < paste_end_match_; ++i) {
            append_paste_byte(static_cast<unsigned char>(kPasteEnd[i]));
        }
        paste_end_match_ = 0;
        // Re-check if current byte starts the end marker (i.e., ESC).
        if (b == static_cast<unsigned char>(kPasteEnd[0])) {
            paste_end_match_ = 1;
            return;
        }
    }

    append_paste_byte(b);
}

void AnsiDecoder::emit_single_byte(unsigned char b, Modifiers mods, std::vector<Event>& out) {
    if (b == 0x00) {
        return;
    }
    if (b == '\r' || b == '\n') {
        out.emplace_back(KeyEvent{KeyCode::Enter, 0, mods});
        return;
    }
    if (b == '\t') {
        out.emplace_back(KeyEvent{KeyCode::Tab, 0, mods});
        return;
    }
    if (b == 0x7F || b == 0x08) {
        out.emplace_back(KeyEvent{KeyCode::Backspace, 0, mods});
        return;
    }
#if defined(__HAIKU__)
    // Haiku/BeOS InterfaceDefs: B_LEFT/RIGHT/UP/DOWN_ARROW are 0x1C..0x1F.
    // Terminal usually rewrites these to CSI/SS3, but when raw_char does not
    // match (or older Terminal builds), the bare control bytes reach the PTY.
    // On Unix those same bytes mean Ctrl+] / Ctrl+_; on Haiku prefer arrows.
    switch (b) {
        case 0x1C: out.emplace_back(KeyEvent{KeyCode::Left, 0, mods}); return;
        case 0x1D: out.emplace_back(KeyEvent{KeyCode::Right, 0, mods}); return;
        case 0x1E: out.emplace_back(KeyEvent{KeyCode::Up, 0, mods}); return;
        case 0x1F: out.emplace_back(KeyEvent{KeyCode::Down, 0, mods}); return;
        default: break;
    }
#else
    if (b == 0x1D) {
        mods.ctrl = true;
        out.emplace_back(KeyEvent{KeyCode::Char, U']', mods});
        return;
    }
    if (b == 0x1F) {
        mods.ctrl = true;
        out.emplace_back(KeyEvent{KeyCode::Char, U'/', mods});
        return;
    }
#endif
    if (b >= 0x01 && b <= 0x1A) {
        mods.ctrl = true;
        out.emplace_back(KeyEvent{KeyCode::Char, static_cast<char32_t>('a' + (b - 1)), mods});
        return;
    }
    if (b >= 0x20 && b <= 0x7E) {
        out.emplace_back(KeyEvent{KeyCode::Char, static_cast<char32_t>(b), mods});
    }
}

void AnsiDecoder::dispatch_ss3(unsigned char final_byte, std::vector<Event>& out) {
    // Legacy Haiku / some xterm modes encode modifiers as ESC O <mod> <final>
    // (e.g. ESC O 2 B = Shift+Down). Current Haiku uses CSI 1;<mod> for the same.
    int mod_param = 0;
    if (!ss3_param_.empty()) {
        const std::vector<int> params = parse_csi_params(ss3_param_);
        if (params.size() >= 2) {
            mod_param = params[1];
        } else if (!params.empty()) {
            mod_param = params[0];
        }
    }
    const Modifiers mods = decode_xterm_mods(mod_param);

    KeyCode code = KeyCode::Char;
    switch (final_byte) {
        case 'A': code = KeyCode::Up; break;
        case 'B': code = KeyCode::Down; break;
        case 'C': code = KeyCode::Right; break;
        case 'D': code = KeyCode::Left; break;
        case 'H': code = KeyCode::Home; break;
        case 'F': code = KeyCode::End; break;
        case 'P': code = KeyCode::F1; break;
        case 'Q': code = KeyCode::F2; break;
        case 'R': code = KeyCode::F3; break;
        case 'S': code = KeyCode::F4; break;
        default: return;
    }
    out.emplace_back(KeyEvent{code, 0, mods});
}

void AnsiDecoder::dispatch_csi(unsigned char final_byte, std::vector<Event>& out) {
    const std::vector<int> params = parse_csi_params(csi_buf_);
    const int p0 = params.empty() ? 0 : params[0];
    const int p1 = params.size() >= 2 ? params[1] : 0;

    if (final_byte == '~') {
        if (p0 == 200) {
            in_paste_ = true;
            paste_buf_.clear();
            paste_end_match_ = 0;
            paste_prev_cr_ = false;
            return;
        }
        if (p0 == 201) {
            // Stray paste-end outside paste mode: ignore cleanly.
            return;
        }
        // xterm modifyOtherKeys: ESC [ 27 ; <mod> ; <cp> ~
        if (p0 == 27 && params.size() >= 3) {
            const Modifiers mods = decode_xterm_mods(params[1]);
            const auto cp = static_cast<char32_t>(params[2]);
            out.emplace_back(make_codepoint_key(cp, mods));
            return;
        }

        const Modifiers mods = decode_xterm_mods(p1);
        KeyCode code = KeyCode::Char;
        switch (p0) {
            case 1:
            case 7: code = KeyCode::Home; break;
            case 3: code = KeyCode::Delete; break;
            case 4:
            case 8: code = KeyCode::End; break;
            case 5: code = KeyCode::PageUp; break;
            case 6: code = KeyCode::PageDown; break;
            case 11: code = KeyCode::F1; break;
            case 12: code = KeyCode::F2; break;
            case 13: code = KeyCode::F3; break;
            case 14: code = KeyCode::F4; break;
            case 15: code = KeyCode::F5; break;
            case 17: code = KeyCode::F6; break;
            case 18: code = KeyCode::F7; break;
            case 19: code = KeyCode::F8; break;
            case 20: code = KeyCode::F9; break;
            case 21: code = KeyCode::F10; break;
            case 23: code = KeyCode::F11; break;
            case 24: code = KeyCode::F12; break;
            default: return;
        }
        out.emplace_back(KeyEvent{code, 0, mods});
        return;
    }

    // Kitty CSI-u: ESC [ <cp> ; <mod> u
    if (final_byte == 'u') {
        if (p0 > 0) {
            const Modifiers mods = decode_xterm_mods(p1);
            out.emplace_back(make_codepoint_key(static_cast<char32_t>(p0), mods));
        }
        return;
    }

    const Modifiers mods = decode_xterm_mods(p1);
    KeyCode code = KeyCode::Char;
    switch (final_byte) {
        case 'A': code = KeyCode::Up; break;
        case 'B': code = KeyCode::Down; break;
        case 'C': code = KeyCode::Right; break;
        case 'D': code = KeyCode::Left; break;
        case 'H': code = KeyCode::Home; break;
        case 'F': code = KeyCode::End; break;
        case 'Z': out.emplace_back(KeyEvent{KeyCode::BackTab, 0, {}}); return;
        case 'P': code = KeyCode::F1; break;
        case 'Q': code = KeyCode::F2; break;
        case 'R': code = KeyCode::F3; break;
        case 'S': code = KeyCode::F4; break;
        default: return;
    }
    out.emplace_back(KeyEvent{code, 0, mods});
}

void AnsiDecoder::process_byte(unsigned char b, std::vector<Event>& out) {
    if (in_paste_) {
        process_paste_byte(b, out);
        return;
    }

    switch (state_) {
        case State::Ground: {
            if (b == 0x1B) {
                state_ = State::Esc;
                return;
            }
            // 8-bit C1 controls (equivalent to ESC [ / ESC O).
            if (b == 0x9B) {
                csi_buf_.clear();
                state_ = State::Csi;
                return;
            }
            if (b == 0x8F) {
                ss3_param_.clear();
                state_ = State::Ss3;
                return;
            }
            if (b < 0x80) {
                emit_single_byte(b, {}, out);
                return;
            }
            // Start of UTF-8 multibyte sequence
            if ((b & 0xE0u) == 0xC0u) {
                utf8_expected_ = 2;
            } else if ((b & 0xF0u) == 0xE0u) {
                utf8_expected_ = 3;
            } else if ((b & 0xF8u) == 0xF0u) {
                utf8_expected_ = 4;
            } else {
                // Stray continuation or invalid byte: ignore.
                return;
            }
            utf8_buf_.clear();
            utf8_buf_.push_back(static_cast<char>(b));
            state_ = State::Utf8;
            return;
        }

        case State::Utf8: {
            if ((b & 0xC0u) != 0x80u) {
                // Broken UTF-8 sequence: abandon and re-process `b` in Ground.
                utf8_buf_.clear();
                utf8_expected_ = 0;
                state_ = State::Ground;
                process_byte(b, out);
                return;
            }
            utf8_buf_.push_back(static_cast<char>(b));
            if (utf8_buf_.size() == utf8_expected_) {
                const auto [cp, len] = utf8::decode(utf8_buf_, 0);
                if (len == utf8_buf_.size() && cp != U'\uFFFD') {
                    out.emplace_back(KeyEvent{KeyCode::Char, cp, {}});
                }
                utf8_buf_.clear();
                utf8_expected_ = 0;
                state_ = State::Ground;
            }
            return;
        }

        case State::Esc: {
            if (b == '[') {
                csi_buf_.clear();
                state_ = State::Csi;
                return;
            }
            if (b == 'O') {
                ss3_param_.clear();
                state_ = State::Ss3;
                return;
            }
            if (b == 0x1B) {
                out.emplace_back(KeyEvent{KeyCode::Escape, 0, {}});
                // Stay in Esc in case second ESC starts a sequence.
                return;
            }
            state_ = State::Ground;
            Modifiers alt{};
            alt.alt = true;
            emit_single_byte(b, alt, out);
            return;
        }

        case State::Csi: {
            if (b >= 0x40 && b <= 0x7E) {
                dispatch_csi(b, out);
                csi_buf_.clear();
                state_ = State::Ground;
            } else if ((b >= 0x20 && b <= 0x3F) && csi_buf_.size() < 64) {
                csi_buf_.push_back(static_cast<char>(b));
            } else {
                // Malformed or overly long sequence: reset cleanly.
                csi_buf_.clear();
                state_ = State::Ground;
            }
            return;
        }

        case State::Ss3: {
            // Parameter bytes: Haiku 2024–2026 sent ESC O 2 B (Shift+Down), not CSI.
            if ((b >= 0x30 && b <= 0x3F) && ss3_param_.size() < 16) {
                ss3_param_.push_back(static_cast<char>(b));
                return;
            }
            dispatch_ss3(b, out);
            ss3_param_.clear();
            state_ = State::Ground;
            return;
        }
    }
}

} // namespace mod
