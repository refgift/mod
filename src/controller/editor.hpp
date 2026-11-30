#pragma once

#include "config/config.hpp"
#include "controller/actions.hpp"
#include "controller/prompt.hpp"
#include "model/document.hpp"
#include "model/undo.hpp"
#include "terminal/events.hpp"
#include "view/cell_grid.hpp"
#include "view/nesting.hpp"
#include "view/view.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace mod {

struct EditorOps;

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
    void set_viewport_size(int cols, int rows) noexcept;
    void set_colorize(bool enabled) noexcept;
    void set_word_wrap(bool enabled) noexcept;
    void set_syntax_profile(SyntaxProfile profile) noexcept;
    bool write_recovery_if_modified();
    void cleanup_recovery() noexcept;

    [[nodiscard]] const Document& document() const noexcept;
    [[nodiscard]] const Config& config() const noexcept;
    [[nodiscard]] Position cursor() const noexcept;
    [[nodiscard]] std::optional<Position> selection_anchor() const noexcept;
    [[nodiscard]] std::string selected_text() const;
    [[nodiscard]] bool modified() const noexcept;
    [[nodiscard]] bool save_blocked() const noexcept;
    [[nodiscard]] bool recovery_available() const noexcept;
    [[nodiscard]] bool show_line_numbers() const noexcept;
    [[nodiscard]] bool word_wrap() const noexcept;
    [[nodiscard]] bool colorize() const noexcept;
    [[nodiscard]] SyntaxProfile syntax_profile() const noexcept;
    [[nodiscard]] TokenKind active_token() const noexcept;
    [[nodiscard]] std::string_view prompt_text() const noexcept;
    [[nodiscard]] std::string_view status_message() const noexcept;
    [[nodiscard]] std::string_view clipboard() const noexcept;
    [[nodiscard]] const std::filesystem::path& filename() const noexcept;

private:
    friend struct EditorOps;

    Document doc_;
    UndoLog undo_;
    Config config_ = Config::defaults();
    std::filesystem::path filename_;
    Position cursor_{};
    std::optional<Position> selection_anchor_;
    std::optional<MatchSpan> active_match_;

    ViewportState view_;
    PromptState prompt_;
    SyntaxProfile syntax_profile_ = SyntaxProfile::Generic;
    NestingCache nesting_cache_;

    bool modified_ = false;
    bool save_blocked_ = false;
    bool recovery_available_ = false;
    bool quit_armed_ = false;
    int edits_since_autosave_ = 0;
    std::chrono::steady_clock::time_point last_autosave_ = std::chrono::steady_clock::now();
    std::string clipboard_;
    std::optional<std::string> pending_osc52_;
    std::string status_message_;
    std::uint64_t group_seq_ = 0;
};

} // namespace mod
