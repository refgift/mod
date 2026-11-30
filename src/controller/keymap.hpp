#pragma once

#include "controller/actions.hpp"
#include "terminal/events.hpp"

#include <variant>

namespace mod {

struct NoOpAction {};
struct QuitAction {};
struct FindNextAction {};

struct SymbolAction {
    Symbol sym;
    char32_t ch = 0;
    bool extend_selection = false;
};

struct MacroAction {
    Macro macro;
};

struct TokenAction {
    TokenOp op;
    TokenKind kind = TokenKind::None;
    char32_t ch = 0;
};

using KeyAction = std::variant<
    NoOpAction,
    QuitAction,
    FindNextAction,
    SymbolAction,
    MacroAction,
    TokenAction
>;

[[nodiscard]] KeyAction map_key_event(const KeyEvent& key, TokenKind active_prompt) noexcept;

} // namespace mod
