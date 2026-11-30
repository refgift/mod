#pragma once

#include "controller/actions.hpp"

#include <string>
#include <string_view>

namespace mod {

class PromptState {
public:
    void begin(TokenKind kind);
    void push_char(char32_t cp);
    void erase_char();
    void paste_first_line(std::string_view text);
    void cancel() noexcept;

    [[nodiscard]] bool active() const noexcept { return kind_ != TokenKind::None; }
    [[nodiscard]] TokenKind kind() const noexcept { return kind_; }
    [[nodiscard]] std::string_view label() const noexcept;
    [[nodiscard]] std::string_view text() const noexcept { return text_; }
    [[nodiscard]] std::string take_text();

    void set_last_search(std::string query) { last_search_ = std::move(query); }
    [[nodiscard]] std::string_view last_search() const noexcept { return last_search_; }

    void set_replace_pattern(std::string pattern) { replace_pattern_ = std::move(pattern); }
    [[nodiscard]] std::string_view replace_pattern() const noexcept { return replace_pattern_; }

private:
    TokenKind kind_ = TokenKind::None;
    std::string text_;
    std::string last_search_;
    std::string replace_pattern_;
};

} // namespace mod
