#include "controller/editor.hpp"

#include "controller/editor_ops.hpp"
#include "controller/keymap.hpp"
#include "controller/search.hpp"
#include "model/safety.hpp"
#include "util/clipboard.hpp"
#include "util/utf8.hpp"

#include <algorithm>

namespace mod {

namespace {

bool resolve_tristate(TriState t, bool auto_default) noexcept {
    switch (t) {
        case TriState::On:   return true;
        case TriState::Off:  return false;
        case TriState::Auto: return auto_default;
    }
    return auto_default;
}

} // namespace

Editor::Editor(
    Document doc,
    std::filesystem::path filename,
    bool save_blocked,
    std::string initial_status,
    Config config
)
    : doc_(std::move(doc)),
      config_(std::move(config)),
      filename_(std::move(filename)),
      syntax_profile_(detect_profile(filename_)),
      save_blocked_(save_blocked),
      status_message_(std::move(initial_status)) {
    const bool code_default = default_colorize_for_path(filename_);
    view_.tab_width = config_.tab_width > 0 ? config_.tab_width : 4;
    view_.show_line_numbers = resolve_tristate(config_.show_line_numbers, code_default);
    view_.word_wrap = config_.word_wrap;
    view_.colorize = resolve_tristate(config_.colorize, code_default);
}

Editor Editor::open_file(const std::filesystem::path& path, Config config, LoadLimits limits) {
    auto loaded = Document::load_file(path, limits);
    if (loaded) {
        Editor ed(std::move(*loaded), path, false, {}, std::move(config));
        if (ed.config_.persistent_undo &&
            safety::load_undo_history(ed.undo_, ed.doc_, path, ed.config_.undo_dir)) {
            EditorOps::sync_group_seq(ed);
        }
        if (safety::has_recovery_file(path)) {
            ed.recovery_available_ = true;
            ed.status_message_ = "Recovery found — press F6 to restore";
        }
        return ed;
    }
    if (loaded.error().kind == IoErrorKind::NotFound) {
        Editor ed(Document{}, path, false, "New file", std::move(config));
        if (safety::has_recovery_file(path)) {
            ed.recovery_available_ = true;
            ed.status_message_ = "Recovery found — press F6 to restore";
        }
        return ed;
    }
    return Editor(
        Document{},
        path,
        true,
        "Read blocked (" + loaded.error().message + "); saving disabled",
        std::move(config)
    );
}

bool Editor::write_recovery_if_modified() {
    if (!modified_ || save_blocked_ || filename_.empty()) {
        return false;
    }
    if (!safety::write_recovery_file(doc_, filename_)) {
        return false;
    }
    edits_since_autosave_ = 0;
    last_autosave_ = std::chrono::steady_clock::now();
    return true;
}

void Editor::cleanup_recovery() noexcept {
    if (!save_blocked_ && !filename_.empty()) {
        safety::remove_recovery_file(filename_);
    }
    recovery_available_ = false;
}

void Editor::set_viewport_size(int cols, int rows) noexcept {
    view_.cols = cols;
    view_.rows = rows;
}

void Editor::set_colorize(bool enabled) noexcept { view_.colorize = enabled; }

void Editor::set_word_wrap(bool enabled) noexcept {
    view_.word_wrap = enabled;
    if (view_.word_wrap) {
        view_.scroll_col = 0;
    }
}

void Editor::set_syntax_profile(SyntaxProfile profile) noexcept {
    syntax_profile_ = profile;
    nesting_cache_.clear();
}

const Document& Editor::document() const noexcept { return doc_; }
const Config& Editor::config() const noexcept { return config_; }
Position Editor::cursor() const noexcept { return cursor_; }
std::optional<Position> Editor::selection_anchor() const noexcept { return selection_anchor_; }
bool Editor::modified() const noexcept { return modified_; }
bool Editor::save_blocked() const noexcept { return save_blocked_; }
bool Editor::recovery_available() const noexcept { return recovery_available_; }
bool Editor::show_line_numbers() const noexcept { return view_.show_line_numbers; }
bool Editor::word_wrap() const noexcept { return view_.word_wrap; }
bool Editor::colorize() const noexcept { return view_.colorize; }
SyntaxProfile Editor::syntax_profile() const noexcept { return syntax_profile_; }
TokenKind Editor::active_token() const noexcept { return prompt_.kind(); }
std::string_view Editor::prompt_text() const noexcept { return prompt_.text(); }
std::string_view Editor::status_message() const noexcept { return status_message_; }
std::string_view Editor::clipboard() const noexcept { return clipboard_; }
const std::filesystem::path& Editor::filename() const noexcept { return filename_; }

std::string Editor::selected_text() const {
    if (!selection_anchor_ || *selection_anchor_ == cursor_) {
        return {};
    }
    return doc_.range_text(*selection_anchor_, cursor_);
}

void Editor::goto_position(std::size_t one_based_line, std::size_t one_based_col) {
    const std::size_t target_line =
        (one_based_line == 0) ? 0 : std::min(one_based_line - 1, doc_.line_count() - 1);
    const std::string line_text = doc_.line_text(target_line);
    const std::size_t raw_col =
        (one_based_col <= 1) ? 0 : std::min(one_based_col - 1, line_text.size());
    cursor_ = {target_line, utf8::snap_to_boundary(line_text, raw_col)};
    selection_anchor_.reset();
    view_.preferred_vcol = -1;
}

void Editor::apply_symbol(Symbol sym, char32_t ch, bool extend_selection) {
    quit_armed_ = false;
    status_message_.clear();

    switch (sym) {
        case Symbol::InsertChar:
            if (ch != 0) EditorOps::insert_at_cursor(*this, utf8::encode_one(ch));
            return;
        case Symbol::Newline:           EditorOps::insert_at_cursor(*this, "\n"); return;
        case Symbol::Left:              EditorOps::move_horizontal(*this, false, extend_selection); return;
        case Symbol::Right:             EditorOps::move_horizontal(*this, true, extend_selection); return;
        case Symbol::Up:                EditorOps::move_vertical(*this, -1, extend_selection); return;
        case Symbol::Down:              EditorOps::move_vertical(*this, 1, extend_selection); return;
        case Symbol::PageUp:            EditorOps::move_vertical(*this, -std::max(1, view_.rows - 1), extend_selection); return;
        case Symbol::PageDown:          EditorOps::move_vertical(*this, std::max(1, view_.rows - 1), extend_selection); return;
        case Symbol::WordLeft:          EditorOps::move_word(*this, false, extend_selection); return;
        case Symbol::WordRight:         EditorOps::move_word(*this, true, extend_selection); return;
        case Symbol::Home:
            view_.preferred_vcol = -1;
            EditorOps::move_cursor(*this, {cursor_.line, 0}, extend_selection);
            return;
        case Symbol::End:
            view_.preferred_vcol = -1;
            EditorOps::move_cursor(*this, {cursor_.line, doc_.line_length(cursor_.line)}, extend_selection);
            return;
        case Symbol::Top:
            view_.preferred_vcol = -1;
            EditorOps::move_cursor(*this, {0, 0}, extend_selection);
            return;
        case Symbol::Bottom: {
            view_.preferred_vcol = -1;
            const std::size_t last = doc_.line_count() - 1;
            EditorOps::move_cursor(*this, {last, doc_.line_length(last)}, extend_selection);
            return;
        }
        case Symbol::Backspace:         EditorOps::do_backspace(*this); return;
        case Symbol::Delete:            EditorOps::do_delete(*this); return;
        case Symbol::Undo:              EditorOps::do_undo(*this); return;
        case Symbol::Redo:              EditorOps::do_redo(*this); return;
        case Symbol::SelectAll: {
            view_.preferred_vcol = -1;
            selection_anchor_ = Position{0, 0};
            const std::size_t last = doc_.line_count() - 1;
            cursor_ = Position{last, doc_.line_length(last)};
            return;
        }
        case Symbol::Copy: {
            std::string sel = selected_text();
            if (sel.empty()) {
                status_message_ = "Nothing selected";
                return;
            }
            EditorOps::copy_to_clipboards(*this, std::move(sel));
            status_message_ = "Copied";
            return;
        }
        case Symbol::Save:              EditorOps::do_save(*this); return;
        case Symbol::ToggleLineNumbers: view_.show_line_numbers = !view_.show_line_numbers; return;
        case Symbol::ToggleColorize:
            view_.colorize = !view_.colorize;
            status_message_ = view_.colorize ? "Colorization: on" : "Colorization: off";
            return;
        case Symbol::ToggleWordWrap:
            set_word_wrap(!view_.word_wrap);
            status_message_ = view_.word_wrap ? "Word wrap: on" : "Word wrap: off";
            return;
        case Symbol::RestoreRecovery:   EditorOps::do_restore_recovery(*this); return;
        case Symbol::JumpMatchingDelim:
            view_.preferred_vcol = -1;
            if (auto match = find_matching_delim(doc_, cursor_, syntax_profile_)) {
                EditorOps::move_cursor(*this, *match, extend_selection);
            } else {
                status_message_ = "No matching delimiter";
            }
            return;
        case Symbol::ClearSelection:
            selection_anchor_.reset();
            active_match_.reset();
            return;
    }
}

void Editor::apply_macro(Macro macro) {
    quit_armed_ = false;
    status_message_.clear();

    switch (macro) {
        case Macro::EnterWithIndent: EditorOps::do_enter_indent(*this); return;
        case Macro::Tab:             EditorOps::do_tab(*this); return;
        case Macro::Unindent:        EditorOps::do_unindent(*this); return;
        case Macro::ToggleComment:   EditorOps::do_toggle_comment(*this); return;
        case Macro::DeleteWordBack:  EditorOps::do_delete_word_back(*this); return;
        case Macro::Cut: {
            if (!selection_anchor_ || *selection_anchor_ == cursor_) {
                status_message_ = "Nothing selected";
                return;
            }
            EditorOps::copy_to_clipboards(*this, selected_text());
            EditorOps::erase_selection_if_active(*this, EditorOps::next_gid(*this));
            active_match_.reset();
            view_.preferred_vcol = -1;
            status_message_ = "Cut";
            return;
        }
        case Macro::Paste:
            if (!config_.clipboard_paste.empty()) {
                if (auto ext = clipboard::run_paste_command(config_.clipboard_paste)) {
                    EditorOps::handle_paste(*this, *ext);
                    return;
                }
            }
            if (clipboard_.empty()) {
                status_message_ = "Clipboard empty";
                return;
            }
            EditorOps::handle_paste(*this, clipboard_);
            return;
    }
}

void Editor::apply_token(TokenOp op, TokenKind kind, char32_t ch) {
    quit_armed_ = false;

    switch (op) {
        case TokenOp::Begin:
            prompt_.begin(kind);
            status_message_.clear();
            return;
        case TokenOp::Char:   prompt_.push_char(ch); return;
        case TokenOp::Erase:  prompt_.erase_char(); return;
        case TokenOp::Cancel:
            prompt_.cancel();
            status_message_.clear();
            return;
        case TokenOp::Done: {
            const TokenKind active = prompt_.kind();
            const std::string text = prompt_.take_text();
            if (active == TokenKind::Search) {
                const std::string query = text.empty() ? std::string(prompt_.last_search()) : text;
                if (!query.empty()) {
                    prompt_.set_last_search(query);
                    EditorOps::run_search(*this, query, true);
                }
            } else if (active == TokenKind::Goto) {
                if (auto target = parse_goto_spec(text)) {
                    goto_position(target->line, target->col);
                } else {
                    status_message_ = target.error();
                }
            } else if (active == TokenKind::ReplaceFind && !text.empty()) {
                if (auto check = PosixRegex::compile(text); !check) {
                    status_message_ = "Invalid regex: " + check.error();
                } else {
                    prompt_.set_replace_pattern(text);
                    prompt_.begin(TokenKind::ReplaceWith);
                }
            } else if (active == TokenKind::ReplaceWith) {
                EditorOps::run_replace_all(*this, prompt_.replace_pattern(), text);
            }
            return;
        }
    }
}

StepResult Editor::handle_event(const Event& ev) {
    StepResult result{};
    pending_osc52_.reset();

    if (const auto* resize = std::get_if<ResizeEvent>(&ev)) {
        set_viewport_size(resize->cols, resize->rows);
        return result;
    }
    if (std::holds_alternative<TickEvent>(ev)) {
        EditorOps::maybe_autosave(*this, true);
        return result;
    }
    if (const auto* paste = std::get_if<PasteEvent>(&ev)) {
        quit_armed_ = false;
        EditorOps::handle_paste(*this, paste->text);
        EditorOps::maybe_autosave(*this, false);
        return result;
    }

    const KeyAction action = map_key_event(std::get<KeyEvent>(ev), prompt_.kind());
    if (std::holds_alternative<QuitAction>(action)) {
        if (!modified_ || quit_armed_) {
            result.quit = true;
            return result;
        }
        quit_armed_ = true;
        status_message_ = "Unsaved changes — press Ctrl+Q again to quit";
        return result;
    }
    if (std::holds_alternative<FindNextAction>(action)) {
        if (!prompt_.last_search().empty()) {
            EditorOps::run_search(*this, prompt_.last_search(), true);
        }
    } else if (const auto* sym = std::get_if<SymbolAction>(&action)) {
        apply_symbol(sym->sym, sym->ch, sym->extend_selection);
    } else if (const auto* mac = std::get_if<MacroAction>(&action)) {
        apply_macro(mac->macro);
    } else if (const auto* tok = std::get_if<TokenAction>(&action)) {
        apply_token(tok->op, tok->kind, tok->ch);
    }

    EditorOps::maybe_autosave(*this, false);
    result.osc52_copy = std::move(pending_osc52_);
    return result;
}

CellGrid Editor::render(int cols, int rows) {
    set_viewport_size(cols, rows);
    adjust_viewport(
        doc_, cursor_, cols, rows,
        view_.show_line_numbers, view_.word_wrap, view_.tab_width,
        view_.scroll_row, view_.scroll_col
    );

    const std::string fname = filename_.string();
    ViewState state{
        .cursor = cursor_,
        .selection_anchor = selection_anchor_,
        .active_match = active_match_,
        .scroll_row = view_.scroll_row,
        .scroll_col = view_.scroll_col,
        .tab_width = view_.tab_width,
        .show_line_numbers = view_.show_line_numbers,
        .word_wrap = view_.word_wrap,
        .show_version = config_.show_version,
        .colorize = view_.colorize,
        .syntax_profile = syntax_profile_,
        .nesting_cache = &nesting_cache_,
        .modified = modified_,
        .filename = fname,
        .status_message = status_message_,
        .prompt_label = prompt_.label(),
        .prompt_text = prompt_.text(),
    };
    return mod::render(doc_, state, cols, rows);
}

} // namespace mod
