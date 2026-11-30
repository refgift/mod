#pragma once

#include <string>
#include <variant>

namespace mod {

enum class KeyCode {
    Char,
    Enter,
    Tab,
    BackTab,
    Backspace,
    Delete,
    Escape,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
};

struct Modifiers {
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    bool operator==(const Modifiers&) const = default;
};

struct KeyEvent {
    KeyCode code = KeyCode::Char;
    char32_t cp = 0;
    Modifiers mods{};
    bool operator==(const KeyEvent&) const = default;
};

struct PasteEvent {
    std::string text;
    bool operator==(const PasteEvent&) const = default;
};

struct ResizeEvent {
    int cols = 0;
    int rows = 0;
    bool operator==(const ResizeEvent&) const = default;
};

struct TickEvent {
    bool operator==(const TickEvent&) const = default;
};

using Event = std::variant<KeyEvent, PasteEvent, ResizeEvent, TickEvent>;

} // namespace mod
