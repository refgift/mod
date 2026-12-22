#pragma once

#include <optional>
#include <string>

namespace mod {

// Edit language tiers (Smalltalk/led):
//   Symbol — atomic primitive (insert, move, undo, save, toggles)
//   Macro  — composed edit (indent, cut, paste, comment, delete-word)
//   Token  — modal prompt session (search / goto / replace)

enum class Symbol {
    InsertChar,
    Newline,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    Top,
    Bottom,
    PageUp,
    PageDown,
    WordLeft,
    WordRight,
    Backspace,
    Delete,
    Undo,
    Redo,
    SelectAll,
    Copy,
    Save,
    ToggleLineNumbers,
    ToggleColorize,
    ToggleWordWrap,
    RestoreRecovery,
    JumpMatchingDelim,
    ClearSelection,
};

enum class Macro {
    EnterWithIndent,
    Tab,
    Unindent,
    ToggleComment,
    DeleteWordBack,
    Cut,
    Paste,
};

enum class TokenKind {
    None,
    Search,
    Goto,
    ReplaceFind,
    ReplaceWith,
};

enum class TokenOp {
    Begin,
    Char,
    Erase,
    Done,
    Cancel,
};

// Result of one Editor::step: quit request and optional OSC 52 payload for main.
struct StepResult {
    bool quit = false;
    std::optional<std::string> osc52_copy;
};

} // namespace mod
