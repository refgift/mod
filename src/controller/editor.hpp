#pragma once

#include "config/config.hpp"
#include "model/document.hpp"
#include "model/undo.hpp"
#include "terminal/events.hpp"
#include "view/cell_grid.hpp"
#include "view/nesting.hpp"
#include "view/view.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace mod {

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

struct StepResult {
    bool quit = false;
    std::optional<std::string> osc52_copy;
};

class Editor {
public:
    Editor() = default;
    explicit Editor(
        Document doc,
        std::filesystem::path filename = {},
        bool save_blocked = false,
        std::string initial_status = {},
        Config config = Config::defaults()
    );

    [[nodiscard]] static Editor open_file(
        const std::filesystem::path& path,
        Config config = Config::defaults(),
        LoadLimits limits = {}
    );

    // Three-tier Smalltalk-80 / led action interface:
    void apply_symbol(Symbol sym, char32_t ch = 0, bool extend_selection = false);
    void apply_macro(Macro macro);
    void apply_token(TokenOp op, TokenKind kind = TokenKind::None, char32_t ch = 0);

    [[nodiscard]] StepResult handle_event(const Event& ev);
    [[nodiscard]] CellGrid render(int cols, int rows);

    void goto_position(std::size_t one_based_line, std::size_t one_based_col = 1);
    void set_viewport_size(int cols, int rows) noexcept {
        viewport_cols_ = cols;
        viewport_rows_ = rows;
    }
    void set_colorize(bool enabled) noexcept { colorize_ = enabled; }
    void set_word_wrap(bool enabled) noexcept {
        word_wrap_ = enabled;
        if (word_wrap_) {
            scroll_col_ = 0;
        }
    }
    void set_syntax_profile(SyntaxProfile profile) noexcept {
        syntax_profile_ = profile;
        nesting_cache_.clear();
    }

    // Read-only accessors for inspection and headless tests
    [[nodiscard]] const Document& document() const noexcept { return doc_; }
    [[nodiscard]] const Config& config() const noexcept { return config_; }
    [[nodiscard]] Position cursor() const noexcept { return cursor_; }
    [[nodiscard]] std::optional<Position> selection_anchor() const noexcept { return selection_anchor_; }
    [[nodiscard]] std::string selected_text() const;
    [[nodiscard]] bool modified() const noexcept { return modified_; }
    [[nodiscard]] bool save_blocked() const noexcept { return save_blocked_; }
    [[nodiscard]] bool show_line_numbers() const noexcept { return show_line_numbers_; }
    [[nodiscard]] bool word_wrap() const noexcept { return word_wrap_; }
    [[nodiscard]] bool colorize() const noexcept { return colorize_; }
    [[nodiscard]] SyntaxProfile syntax_profile() const noexcept { return syntax_profile_; }
    [[nodiscard]] TokenKind active_token() const noexcept { return token_kind_; }
    [[nodiscard]] std::string_view prompt_text() const noexcept { return prompt_text_; }
    [[nodiscard]] std::string_view status_message() const noexcept { return status_message_; }
    [[nodiscard]] std::string_view clipboard() const noexcept { return clipboard_; }
    [[nodiscard]] const std::filesystem::path& filename() const noexcept { return filename_; }

private:
    void insert_at_cursor(std::string_view text);
    void erase_selection_if_active(std::uint64_t group_id);
    void record_insert(Position pos, std::string text, Position before, Position after, std::uint64_t group_id);
    void record_delete(Position pos, std::string text, Position before, Position after, std::uint64_t group_id);
    [[nodiscard]] std::uint64_t next_group_id() noexcept { return ++group_seq_; }

    void move_cursor(Position target, bool extend_selection) noexcept;
    void handle_paste(std::string_view text);
    bool run_search(std::string_view pattern, bool from_next_char);
    void run_replace_all(std::string_view pattern, std::string_view replacement);
    void run_goto(std::string_view spec);

    Document doc_;
    UndoLog undo_;
    Config config_ = Config::defaults();
    std::filesystem::path filename_;
    Position cursor_{};
    std::optional<Position> selection_anchor_;
    std::optional<MatchSpan> active_match_;

    int preferred_vcol_ = -1;
    std::size_t scroll_row_ = 0;
    int scroll_col_ = 0;
    int viewport_cols_ = 80;
    int viewport_rows_ = 24;
    int tab_width_ = 4;

    bool show_line_numbers_ = false;
    bool word_wrap_ = false;
    bool colorize_ = false;
    SyntaxProfile syntax_profile_ = SyntaxProfile::Generic;
    NestingCache nesting_cache_;
    bool modified_ = false;
    bool save_blocked_ = false;
    bool quit_armed_ = false;

    std::string clipboard_;
    std::optional<std::string> pending_osc52_;

    TokenKind token_kind_ = TokenKind::None;
    std::string prompt_text_;
    std::string last_search_;
    std::string replace_pattern_;
    std::string status_message_;
    std::uint64_t group_seq_ = 0;
};

} // namespace mod
