#include "controller/prompt.hpp"

#include "util/utf8.hpp"

namespace mod {

void PromptState::begin(TokenKind kind) {
    kind_ = kind;
    text_.clear();
}

void PromptState::push_char(char32_t cp) {
    if (active() && cp != 0) {
        utf8::encode(cp, text_);
    }
}

void PromptState::erase_char() {
    if (active() && !text_.empty()) {
        const std::size_t prev = utf8::prev_char(text_, text_.size());
        text_.erase(prev);
    }
}

void PromptState::paste_first_line(std::string_view text) {
    if (!active() || text.empty()) {
        return;
    }
    const std::size_t nl = text.find('\n');
    const std::string_view first = (nl == std::string_view::npos) ? text : text.substr(0, nl);
    text_.append(first);
}

void PromptState::cancel() noexcept {
    kind_ = TokenKind::None;
    text_.clear();
}

std::string_view PromptState::label() const noexcept {
    switch (kind_) {
        case TokenKind::Search:      return "Search: ";
        case TokenKind::Goto:        return "Goto (line[:col]): ";
        case TokenKind::ReplaceFind: return "Replace (regex): ";
        case TokenKind::ReplaceWith: return "Replace with: ";
        case TokenKind::None:        return {};
    }
    return {};
}

std::string PromptState::take_text() {
    std::string out = std::move(text_);
    text_.clear();
    kind_ = TokenKind::None;
    return out;
}

} // namespace mod
