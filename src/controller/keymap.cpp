#include "controller/keymap.hpp"

namespace mod {

namespace {

KeyAction map_prompt_key(const KeyEvent& key, TokenKind active_prompt) noexcept {
    switch (key.code) {
        case KeyCode::Enter:     return TokenAction{TokenOp::Done, active_prompt, 0};
        case KeyCode::Escape:    return TokenAction{TokenOp::Cancel, active_prompt, 0};
        case KeyCode::Backspace: return TokenAction{TokenOp::Erase, active_prompt, 0};
        case KeyCode::Char:
            if (key.mods.ctrl && (key.cp == U'c' || key.cp == U'g' || key.cp == U'q')) {
                return TokenAction{TokenOp::Cancel, active_prompt, 0};
            }
            if (!key.mods.ctrl && !key.mods.alt) {
                return TokenAction{TokenOp::Char, active_prompt, key.cp};
            }
            return NoOpAction{};
        default:
            return NoOpAction{};
    }
}

KeyAction map_ctrl_char(char32_t cp) noexcept {
    switch (cp) {
        case U'q': return QuitAction{};
        case U's': return SymbolAction{Symbol::Save};
        case U'z': return SymbolAction{Symbol::Undo};
        case U'y': return SymbolAction{Symbol::Redo};
        case U'a': return SymbolAction{Symbol::SelectAll};
        case U'c': return SymbolAction{Symbol::Copy};
        case U'x': return MacroAction{Macro::Cut};
        case U'v': return MacroAction{Macro::Paste};
        case U'/':
        case U'f': return TokenAction{TokenOp::Begin, TokenKind::Search};
        case U'r': return TokenAction{TokenOp::Begin, TokenKind::ReplaceFind};
        case U'g': return TokenAction{TokenOp::Begin, TokenKind::Goto};
        case U'k': return MacroAction{Macro::ToggleComment};
        case U'w': return MacroAction{Macro::DeleteWordBack};
        case U']': return SymbolAction{Symbol::JumpMatchingDelim};
        default:   return NoOpAction{};
    }
}

} // namespace

KeyAction map_key_event(const KeyEvent& key, TokenKind active_prompt) noexcept {
    if (active_prompt != TokenKind::None) {
        return map_prompt_key(key, active_prompt);
    }
    if (key.code == KeyCode::Char && key.mods.ctrl && !key.mods.alt) {
        return map_ctrl_char(key.cp);
    }

    switch (key.code) {
        case KeyCode::Char:
            if (!key.mods.ctrl && !key.mods.alt) {
                return SymbolAction{Symbol::InsertChar, key.cp, false};
            }
            return NoOpAction{};
        case KeyCode::Enter:     return MacroAction{Macro::EnterWithIndent};
        case KeyCode::Tab:       return MacroAction{Macro::Tab};
        case KeyCode::BackTab:   return MacroAction{Macro::Unindent};
        case KeyCode::Backspace: return SymbolAction{Symbol::Backspace};
        case KeyCode::Delete:    return SymbolAction{Symbol::Delete};
        case KeyCode::Escape:    return SymbolAction{Symbol::ClearSelection};
        case KeyCode::Left:
            return SymbolAction{key.mods.ctrl ? Symbol::WordLeft : Symbol::Left, 0, key.mods.shift};
        case KeyCode::Right:
            return SymbolAction{key.mods.ctrl ? Symbol::WordRight : Symbol::Right, 0, key.mods.shift};
        case KeyCode::Up:        return SymbolAction{Symbol::Up, 0, key.mods.shift};
        case KeyCode::Down:      return SymbolAction{Symbol::Down, 0, key.mods.shift};
        case KeyCode::Home:
            return SymbolAction{key.mods.ctrl ? Symbol::Top : Symbol::Home, 0, key.mods.shift};
        case KeyCode::End:
            return SymbolAction{key.mods.ctrl ? Symbol::Bottom : Symbol::End, 0, key.mods.shift};
        case KeyCode::PageUp:    return SymbolAction{Symbol::PageUp, 0, key.mods.shift};
        case KeyCode::PageDown:  return SymbolAction{Symbol::PageDown, 0, key.mods.shift};
        case KeyCode::F2:        return SymbolAction{Symbol::ToggleLineNumbers};
        case KeyCode::F3:        return FindNextAction{};
        case KeyCode::F4:        return SymbolAction{Symbol::ToggleColorize};
        case KeyCode::F5:        return SymbolAction{Symbol::ToggleWordWrap};
        case KeyCode::F6:        return SymbolAction{Symbol::RestoreRecovery};
        default:                 return NoOpAction{};
    }
}

} // namespace mod
