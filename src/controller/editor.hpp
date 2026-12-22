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

// Session loop verbs (Document Primacy: control absorbs, view reports, edge keeps):
//   step  — Event in  (Key | Paste | Resize | Tick)
//   frame — CellGrid out (pure projection of document + caret)
//   leave — durability edge (stash recovery on hangup, drop it on clean quit)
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

    // Edit language (Symbol / Macro / Token) — tests and keymap dispatch.
    void apply_symbol(Symbol sym, char32_t ch = 0, bool extend_selection = false);
    void apply_macro(Macro macro);
    void apply_token(TokenOp op, TokenKind kind = TokenKind::None, char32_t ch = 0);

    // Session trio
    [[nodiscard]] StepResult step(const Event& ev);
    [[nodiscard]] CellGrid frame(int cols, int rows);
    // clean_quit: drop recovery. hangup: write recovery when dirty. Returns true if recovery written.
    bool leave(bool clean_quit);

    // Setup (CLI / tests) before the session loop
    void goto_position(std::size_t one_based_line, std::size_t one_based_col = 1);
    void set_colorize(bool enabled);
    void set_word_wrap(bool enabled);
    void set_syntax_profile(SyntaxProfile profile);

    [[nodiscard]] const Document& document() const;
    [[nodiscard]] const Config& config() const;
    [[nodiscard]] Position cursor() const;
    [[nodiscard]] std::optional<Position> selection_anchor() const;
    [[nodiscard]] std::string selected_text() const;
    [[nodiscard]] bool modified() const;
    [[nodiscard]] bool save_blocked() const;
    [[nodiscard]] bool recovery_available() const;
    [[nodiscard]] bool show_line_numbers() const;
    [[nodiscard]] bool word_wrap() const;
    [[nodiscard]] bool colorize() const;
    [[nodiscard]] SyntaxProfile syntax_profile() const;
    [[nodiscard]] TokenKind active_token() const;
    [[nodiscard]] std::string_view prompt_text() const;
    [[nodiscard]] std::string_view status_message() const;
    [[nodiscard]] std::string_view clipboard() const;
    [[nodiscard]] const std::filesystem::path& filename() const;

private:
    friend struct EditorOps;

    void set_viewport_size(int cols, int rows);
    bool write_recovery_if_modified();
    void cleanup_recovery();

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
