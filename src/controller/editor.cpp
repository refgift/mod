#include "controller/editor.hpp"

#include "util/clipboard.hpp"
#include "util/utf8.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <expected>
#include <regex.h>

namespace mod {

namespace {

bool is_word_byte(unsigned char c) noexcept {
    return std::isalnum(c) != 0 || c == '_' || c >= 0x80;
}

std::string leading_whitespace(std::string_view line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    return std::string(line.substr(0, i));
}

std::string_view comment_prefix_for(SyntaxProfile profile) noexcept {
    switch (profile) {
        case SyntaxProfile::CLike: return "//";
        case SyntaxProfile::Lisp:  return ";";
        case SyntaxProfile::Hash:
        case SyntaxProfile::Generic:
        default:                   return "#";
    }
}

bool resolve_tristate(TriState t, bool auto_default) noexcept {
    switch (t) {
        case TriState::On:   return true;
        case TriState::Off:  return false;
        case TriState::Auto: return auto_default;
    }
    return auto_default;
}

// Local Certainty RAII wrapper around POSIX extended regex (`regex_t`).
class PosixRegex {
public:
    [[nodiscard]] static std::expected<PosixRegex, std::string> compile(std::string_view pattern) {
        std::string zpat(pattern);
        regex_t compiled{};
        const int rc = ::regcomp(&compiled, zpat.c_str(), REG_EXTENDED);
        if (rc != 0) {
            char buf[256];
            ::regerror(rc, &compiled, buf, sizeof(buf));
            return std::unexpected(std::string(buf));
        }
        return PosixRegex(compiled);
    }

    ~PosixRegex() {
        if (valid_) {
            ::regfree(&re_);
        }
    }

    PosixRegex(const PosixRegex&) = delete;
    PosixRegex& operator=(const PosixRegex&) = delete;

    PosixRegex(PosixRegex&& other) noexcept : re_(other.re_), valid_(other.valid_) {
        other.valid_ = false;
    }
    PosixRegex& operator=(PosixRegex&& other) noexcept {
        if (this != &other) {
            if (valid_) {
                ::regfree(&re_);
            }
            re_ = other.re_;
            valid_ = other.valid_;
            other.valid_ = false;
        }
        return *this;
    }

    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>>
    search(const std::string& line, std::size_t from_col) const noexcept {
        if (!valid_ || from_col > line.size()) {
            return std::nullopt;
        }
        regmatch_t m{};
        const int flags = (from_col > 0) ? REG_NOTBOL : 0;
        if (::regexec(&re_, line.c_str() + from_col, 1, &m, flags) == 0 && m.rm_so >= 0) {
            const std::size_t s = from_col + static_cast<std::size_t>(m.rm_so);
            const std::size_t e = from_col + static_cast<std::size_t>(m.rm_eo);
            return std::pair{s, e};
        }
        return std::nullopt;
    }

private:
    explicit PosixRegex(regex_t re) noexcept : re_(re), valid_(true) {}
    regex_t re_{};
    bool valid_ = false;
};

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
      tab_width_(config_.tab_width > 0 ? config_.tab_width : 4),
      show_line_numbers_(resolve_tristate(config_.show_line_numbers, default_colorize_for_path(filename_))),
      word_wrap_(config_.word_wrap),
      colorize_(resolve_tristate(config_.colorize, default_colorize_for_path(filename_))),
      syntax_profile_(detect_profile(filename_)),
      save_blocked_(save_blocked),
      status_message_(std::move(initial_status)) {}

Editor Editor::open_file(const std::filesystem::path& path, Config config, LoadLimits limits) {
    auto loaded = Document::load_file(path, limits);
    if (loaded) {
        return Editor(std::move(*loaded), path, false, {}, std::move(config));
    }
    if (loaded.error().kind == IoErrorKind::NotFound) {
        return Editor(Document{}, path, false, "New file", std::move(config));
    }
    return Editor(
        Document{},
        path,
        true,
        "Read blocked (" + loaded.error().message + "); saving disabled",
        std::move(config)
    );
}

std::string Editor::selected_text() const {
    if (!selection_anchor_ || *selection_anchor_ == cursor_) {
        return {};
    }
    return doc_.range_text(*selection_anchor_, cursor_);
}

void Editor::goto_position(std::size_t one_based_line, std::size_t one_based_col) {
    const std::size_t target_line =
        (one_based_line == 0) ? 0 : std::min(one_based_line - 1, doc_.line_count() - 1);
    const std::string text = doc_.line_text(target_line);
    const std::size_t target_col =
        (one_based_col <= 1) ? 0 : std::min(one_based_col - 1, text.size());
    cursor_ = doc_.clamp({target_line, target_col});
    selection_anchor_.reset();
    preferred_vcol_ = -1;
}

void Editor::record_insert(
    Position pos,
    std::string text,
    Position before,
    Position after,
    std::uint64_t group_id
) {
    undo_.record(EditOp{true, pos, std::move(text), before, after, group_id});
    modified_ = true;
}

void Editor::record_delete(
    Position pos,
    std::string text,
    Position before,
    Position after,
    std::uint64_t group_id
) {
    undo_.record(EditOp{false, pos, std::move(text), before, after, group_id});
    modified_ = true;
}

void Editor::erase_selection_if_active(std::uint64_t group_id) {
    if (!selection_anchor_ || *selection_anchor_ == cursor_) {
        selection_anchor_.reset();
        return;
    }
    const Position a = std::min(*selection_anchor_, cursor_);
    const Position b = std::max(*selection_anchor_, cursor_);
    const Position before = cursor_;
    std::string removed = doc_.erase_range(a, b);
    nesting_cache_.invalidate_from(a.line);
    cursor_ = a;
    selection_anchor_.reset();
    if (!removed.empty()) {
        record_delete(a, std::move(removed), before, cursor_, group_id);
    }
}

void Editor::insert_at_cursor(std::string_view text) {
    if (text.empty()) {
        return;
    }
    const std::uint64_t gid = next_group_id();
    erase_selection_if_active(gid);
    const Position before = cursor_;
    const Position after = doc_.insert_text(cursor_, text);
    nesting_cache_.invalidate_from(before.line);
    cursor_ = after;
    record_insert(before, std::string(text), before, after, gid);
    active_match_.reset();
    preferred_vcol_ = -1;
}

void Editor::move_cursor(Position target, bool extend_selection) noexcept {
    if (extend_selection) {
        if (!selection_anchor_) {
            selection_anchor_ = cursor_;
        }
    } else {
        selection_anchor_.reset();
    }
    cursor_ = doc_.clamp(target);
}

void Editor::apply_symbol(Symbol sym, char32_t ch, bool extend_selection) {
    quit_armed_ = false;
    status_message_.clear();

    switch (sym) {
        case Symbol::InsertChar: {
            if (ch != 0) {
                insert_at_cursor(utf8::encode_one(ch));
            }
            return;
        }
        case Symbol::Newline: {
            insert_at_cursor("\n");
            return;
        }
        case Symbol::Left: {
            preferred_vcol_ = -1;
            if (!extend_selection && selection_anchor_ && *selection_anchor_ != cursor_) {
                move_cursor(std::min(*selection_anchor_, cursor_), false);
                return;
            }
            if (cursor_.col > 0) {
                const std::string line = doc_.line_text(cursor_.line);
                move_cursor({cursor_.line, utf8::prev_char(line, cursor_.col)}, extend_selection);
            } else if (cursor_.line > 0) {
                const std::size_t prev_line = cursor_.line - 1;
                move_cursor({prev_line, doc_.line_length(prev_line)}, extend_selection);
            }
            return;
        }
        case Symbol::Right: {
            preferred_vcol_ = -1;
            if (!extend_selection && selection_anchor_ && *selection_anchor_ != cursor_) {
                move_cursor(std::max(*selection_anchor_, cursor_), false);
                return;
            }
            const std::size_t len = doc_.line_length(cursor_.line);
            if (cursor_.col < len) {
                const std::string line = doc_.line_text(cursor_.line);
                const std::size_t step = utf8::char_len(line, cursor_.col);
                move_cursor({cursor_.line, cursor_.col + std::max<std::size_t>(1, step)}, extend_selection);
            } else if (cursor_.line + 1 < doc_.line_count()) {
                move_cursor({cursor_.line + 1, 0}, extend_selection);
            }
            return;
        }
        case Symbol::Up: {
            if (preferred_vcol_ < 0) {
                preferred_vcol_ = utf8::visual_column(doc_.line_text(cursor_.line), cursor_.col, tab_width_);
            }
            if (cursor_.line > 0) {
                const std::size_t target_line = cursor_.line - 1;
                const std::size_t col =
                    utf8::byte_offset_for_visual_col(doc_.line_text(target_line), preferred_vcol_, tab_width_);
                move_cursor({target_line, col}, extend_selection);
            } else {
                move_cursor({0, 0}, extend_selection);
            }
            return;
        }
        case Symbol::Down: {
            if (preferred_vcol_ < 0) {
                preferred_vcol_ = utf8::visual_column(doc_.line_text(cursor_.line), cursor_.col, tab_width_);
            }
            if (cursor_.line + 1 < doc_.line_count()) {
                const std::size_t target_line = cursor_.line + 1;
                const std::size_t col =
                    utf8::byte_offset_for_visual_col(doc_.line_text(target_line), preferred_vcol_, tab_width_);
                move_cursor({target_line, col}, extend_selection);
            } else {
                const std::size_t last = doc_.line_count() - 1;
                move_cursor({last, doc_.line_length(last)}, extend_selection);
            }
            return;
        }
        case Symbol::Home: {
            preferred_vcol_ = -1;
            move_cursor({cursor_.line, 0}, extend_selection);
            return;
        }
        case Symbol::End: {
            preferred_vcol_ = -1;
            move_cursor({cursor_.line, doc_.line_length(cursor_.line)}, extend_selection);
            return;
        }
        case Symbol::Top: {
            preferred_vcol_ = -1;
            move_cursor({0, 0}, extend_selection);
            return;
        }
        case Symbol::Bottom: {
            preferred_vcol_ = -1;
            const std::size_t last = doc_.line_count() - 1;
            move_cursor({last, doc_.line_length(last)}, extend_selection);
            return;
        }
        case Symbol::PageUp: {
            const std::size_t page = static_cast<std::size_t>(std::max(1, viewport_rows_ - 1));
            if (preferred_vcol_ < 0) {
                preferred_vcol_ = utf8::visual_column(doc_.line_text(cursor_.line), cursor_.col, tab_width_);
            }
            const std::size_t target_line = (cursor_.line > page) ? (cursor_.line - page) : 0;
            const std::size_t col =
                utf8::byte_offset_for_visual_col(doc_.line_text(target_line), preferred_vcol_, tab_width_);
            move_cursor({target_line, col}, extend_selection);
            return;
        }
        case Symbol::PageDown: {
            const std::size_t page = static_cast<std::size_t>(std::max(1, viewport_rows_ - 1));
            if (preferred_vcol_ < 0) {
                preferred_vcol_ = utf8::visual_column(doc_.line_text(cursor_.line), cursor_.col, tab_width_);
            }
            const std::size_t target_line = std::min(doc_.line_count() - 1, cursor_.line + page);
            const std::size_t col =
                utf8::byte_offset_for_visual_col(doc_.line_text(target_line), preferred_vcol_, tab_width_);
            move_cursor({target_line, col}, extend_selection);
            return;
        }
        case Symbol::WordLeft: {
            preferred_vcol_ = -1;
            if (cursor_.col == 0) {
                if (cursor_.line > 0) {
                    const std::size_t prev = cursor_.line - 1;
                    move_cursor({prev, doc_.line_length(prev)}, extend_selection);
                }
                return;
            }
            const std::string line = doc_.line_text(cursor_.line);
            std::size_t pos = cursor_.col;
            while (pos > 0) {
                const std::size_t p = utf8::prev_char(line, pos);
                if (is_word_byte(static_cast<unsigned char>(line[p]))) {
                    break;
                }
                pos = p;
            }
            while (pos > 0) {
                const std::size_t p = utf8::prev_char(line, pos);
                if (!is_word_byte(static_cast<unsigned char>(line[p]))) {
                    break;
                }
                pos = p;
            }
            move_cursor({cursor_.line, pos}, extend_selection);
            return;
        }
        case Symbol::WordRight: {
            preferred_vcol_ = -1;
            const std::string line = doc_.line_text(cursor_.line);
            if (cursor_.col >= line.size()) {
                if (cursor_.line + 1 < doc_.line_count()) {
                    move_cursor({cursor_.line + 1, 0}, extend_selection);
                }
                return;
            }
            std::size_t pos = cursor_.col;
            while (pos < line.size() && is_word_byte(static_cast<unsigned char>(line[pos]))) {
                pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
            }
            while (pos < line.size() && !is_word_byte(static_cast<unsigned char>(line[pos]))) {
                pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
            }
            move_cursor({cursor_.line, pos}, extend_selection);
            return;
        }
        case Symbol::Backspace: {
            preferred_vcol_ = -1;
            active_match_.reset();
            if (selection_anchor_ && *selection_anchor_ != cursor_) {
                erase_selection_if_active(next_group_id());
                return;
            }
            selection_anchor_.reset();
            if (cursor_.col > 0) {
                const std::string line = doc_.line_text(cursor_.line);
                const std::size_t start = utf8::prev_char(line, cursor_.col);
                const Position before = cursor_;
                const Position a{cursor_.line, start};
                std::string removed = doc_.erase_range(a, cursor_);
                nesting_cache_.invalidate_from(a.line);
                cursor_ = a;
                record_delete(a, std::move(removed), before, cursor_, next_group_id());
            } else if (cursor_.line > 0) {
                const Position before = cursor_;
                const Position a{cursor_.line - 1, doc_.line_length(cursor_.line - 1)};
                std::string removed = doc_.erase_range(a, cursor_);
                nesting_cache_.invalidate_from(a.line);
                cursor_ = a;
                record_delete(a, std::move(removed), before, cursor_, next_group_id());
            }
            return;
        }
        case Symbol::Delete: {
            preferred_vcol_ = -1;
            active_match_.reset();
            if (selection_anchor_ && *selection_anchor_ != cursor_) {
                erase_selection_if_active(next_group_id());
                return;
            }
            selection_anchor_.reset();
            const std::size_t len = doc_.line_length(cursor_.line);
            if (cursor_.col < len) {
                const std::string line = doc_.line_text(cursor_.line);
                const std::size_t step = std::max<std::size_t>(1, utf8::char_len(line, cursor_.col));
                const Position before = cursor_;
                std::string removed = doc_.erase_range(cursor_, {cursor_.line, cursor_.col + step});
                nesting_cache_.invalidate_from(cursor_.line);
                record_delete(cursor_, std::move(removed), before, cursor_, next_group_id());
            } else if (cursor_.line + 1 < doc_.line_count()) {
                const Position before = cursor_;
                std::string removed = doc_.erase_range(cursor_, {cursor_.line + 1, 0});
                nesting_cache_.invalidate_from(cursor_.line);
                record_delete(cursor_, std::move(removed), before, cursor_, next_group_id());
            }
            return;
        }
        case Symbol::Undo: {
            preferred_vcol_ = -1;
            selection_anchor_.reset();
            active_match_.reset();
            auto first = undo_.pop_undo();
            if (!first) {
                status_message_ = "Nothing to undo";
                return;
            }
            const std::uint64_t gid = first->group_id;
            auto apply_inverse = [&](EditOp op) {
                if (op.is_insert) {
                    const Position end = op.cursor_after;
                    (void)doc_.erase_range(op.pos, end);
                } else {
                    (void)doc_.insert_text(op.pos, op.text);
                }
                nesting_cache_.invalidate_from(op.pos.line);
                cursor_ = doc_.clamp(op.cursor_before);
                undo_.push_redo(std::move(op));
            };
            apply_inverse(std::move(*first));
            while (gid != 0 && undo_.peek_undo_group() == gid) {
                if (auto next = undo_.pop_undo()) {
                    apply_inverse(std::move(*next));
                }
            }
            modified_ = true;
            return;
        }
        case Symbol::Redo: {
            preferred_vcol_ = -1;
            selection_anchor_.reset();
            active_match_.reset();
            auto first = undo_.pop_redo();
            if (!first) {
                status_message_ = "Nothing to redo";
                return;
            }
            const std::uint64_t gid = first->group_id;
            auto reapply = [&](EditOp op) {
                if (op.is_insert) {
                    const Position after = doc_.insert_text(op.pos, op.text);
                    op.cursor_after = after;
                } else {
                    // Recompute end position of deleted text
                    Position end = op.pos;
                    for (const char c : op.text) {
                        if (c == '\n') {
                            ++end.line;
                            end.col = 0;
                        } else {
                            ++end.col;
                        }
                    }
                    (void)doc_.erase_range(op.pos, end);
                }
                nesting_cache_.invalidate_from(op.pos.line);
                cursor_ = doc_.clamp(op.cursor_after);
                undo_.push_undo_without_clearing_redo(std::move(op));
            };
            reapply(std::move(*first));
            while (gid != 0 && undo_.peek_redo_group() == gid) {
                if (auto next = undo_.pop_redo()) {
                    reapply(std::move(*next));
                }
            }
            modified_ = true;
            return;
        }
        case Symbol::SelectAll: {
            preferred_vcol_ = -1;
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
            clipboard_ = sel;
            if (!config_.clipboard_copy.empty()) {
                (void)clipboard::run_copy_command(config_.clipboard_copy, sel);
            }
            if (config_.system_clipboard) {
                pending_osc52_ = std::move(sel);
            }
            status_message_ = "Copied";
            return;
        }
        case Symbol::Save: {
            if (save_blocked_) {
                status_message_ = "Save blocked: file failed safety checks on load";
                return;
            }
            if (filename_.empty()) {
                status_message_ = "No filename";
                return;
            }
            auto res = doc_.save_file(filename_);
            if (!res) {
                status_message_ = "Save failed: " + res.error().message;
                return;
            }
            modified_ = false;
            status_message_ = "Saved " + filename_.filename().string();
            return;
        }
        case Symbol::ToggleLineNumbers: {
            show_line_numbers_ = !show_line_numbers_;
            return;
        }
        case Symbol::ToggleColorize: {
            colorize_ = !colorize_;
            status_message_ = colorize_ ? "Colorization: on" : "Colorization: off";
            return;
        }
        case Symbol::ToggleWordWrap: {
            set_word_wrap(!word_wrap_);
            status_message_ = word_wrap_ ? "Word wrap: on" : "Word wrap: off";
            return;
        }
        case Symbol::JumpMatchingDelim: {
            preferred_vcol_ = -1;
            if (auto match = find_matching_delim(doc_, cursor_, syntax_profile_)) {
                move_cursor(*match, extend_selection);
            } else {
                status_message_ = "No matching delimiter";
            }
            return;
        }
        case Symbol::ClearSelection: {
            selection_anchor_.reset();
            active_match_.reset();
            return;
        }
    }
}

void Editor::apply_macro(Macro macro) {
    quit_armed_ = false;
    status_message_.clear();

    switch (macro) {
        case Macro::EnterWithIndent: {
            const std::uint64_t gid = next_group_id();
            erase_selection_if_active(gid);
            const std::string line = doc_.line_text(cursor_.line);
            const std::string_view prefix = std::string_view(line).substr(0, cursor_.col);
            std::string indent = leading_whitespace(prefix);

            // Smart indent: add one indent level when Enter follows an opening delimiter.
            std::size_t scan = prefix.size();
            while (scan > 0 && (prefix[scan - 1] == ' ' || prefix[scan - 1] == '\t')) {
                --scan;
            }
            if (scan > 0 && (prefix[scan - 1] == '{' || prefix[scan - 1] == '(' || prefix[scan - 1] == '[')) {
                if (config_.spaces_for_tab) {
                    indent.append(static_cast<std::size_t>(tab_width_), ' ');
                } else {
                    indent.push_back('\t');
                }
            }

            std::string inserted;
            inserted.reserve(1 + indent.size());
            inserted.push_back('\n');
            inserted.append(indent);

            const Position before = cursor_;
            const Position after = doc_.insert_text(cursor_, inserted);
            nesting_cache_.invalidate_from(before.line);
            cursor_ = after;
            record_insert(before, std::move(inserted), before, after, gid);
            active_match_.reset();
            preferred_vcol_ = -1;
            return;
        }
        case Macro::Tab: {
            if (config_.spaces_for_tab) {
                const std::string line = doc_.line_text(cursor_.line);
                const int vcol = utf8::visual_column(line, cursor_.col, tab_width_);
                const int spaces = tab_width_ - (vcol % tab_width_);
                insert_at_cursor(std::string(static_cast<std::size_t>(spaces), ' '));
            } else {
                insert_at_cursor("\t");
            }
            return;
        }
        case Macro::Unindent: {
            const std::string line = doc_.line_text(cursor_.line);
            std::size_t remove_count = 0;
            if (!line.empty() && line[0] == '\t') {
                remove_count = 1;
            } else {
                while (remove_count < static_cast<std::size_t>(tab_width_) &&
                       remove_count < line.size() && line[remove_count] == ' ') {
                    ++remove_count;
                }
            }
            if (remove_count == 0) {
                return;
            }
            const Position before = cursor_;
            std::string removed = doc_.erase_range({cursor_.line, 0}, {cursor_.line, remove_count});
            nesting_cache_.invalidate_from(cursor_.line);
            cursor_.col = (cursor_.col > remove_count) ? (cursor_.col - remove_count) : 0;
            selection_anchor_.reset();
            record_delete({cursor_.line, 0}, std::move(removed), before, cursor_, next_group_id());
            preferred_vcol_ = -1;
            return;
        }
        case Macro::ToggleComment: {
            const std::string_view token = comment_prefix_for(syntax_profile_);
            std::size_t first_line = cursor_.line;
            std::size_t last_line = cursor_.line;
            if (selection_anchor_ && *selection_anchor_ != cursor_) {
                const Position a = std::min(*selection_anchor_, cursor_);
                const Position b = std::max(*selection_anchor_, cursor_);
                first_line = a.line;
                last_line = b.line;
                if (b.col == 0 && last_line > first_line) {
                    --last_line;
                }
            }

            // Decide whether to uncomment (every non-empty line already has comment prefix) or comment.
            bool has_non_empty = false;
            bool all_commented = true;
            for (std::size_t ln = first_line; ln <= last_line; ++ln) {
                const std::string text = doc_.line_text(ln);
                const std::size_t indent_len = leading_whitespace(text).size();
                if (indent_len == text.size()) {
                    continue;
                }
                has_non_empty = true;
                if (!std::string_view(text).substr(indent_len).starts_with(token)) {
                    all_commented = false;
                    break;
                }
            }
            const bool uncomment = has_non_empty && all_commented;

            const std::uint64_t gid = next_group_id();
            const Position orig_cursor = cursor_;
            std::string insert_prefix(token);
            insert_prefix.push_back(' ');

            for (std::size_t ln = first_line; ln <= last_line; ++ln) {
                const std::string text = doc_.line_text(ln);
                const std::size_t indent_len = leading_whitespace(text).size();
                if (uncomment) {
                    const std::string_view rest = std::string_view(text).substr(indent_len);
                    if (!rest.starts_with(token)) {
                        continue;
                    }
                    std::size_t remove_len = token.size();
                    if (rest.size() > remove_len && rest[remove_len] == ' ') {
                        ++remove_len;
                    }
                    const Position pos{ln, indent_len};
                    std::string removed = doc_.erase_range(pos, {ln, indent_len + remove_len});
                    if (ln == cursor_.line) {
                        if (cursor_.col > indent_len + remove_len) {
                            cursor_.col -= remove_len;
                        } else if (cursor_.col > indent_len) {
                            cursor_.col = indent_len;
                        }
                    }
                    record_delete(pos, std::move(removed), orig_cursor, cursor_, gid);
                } else {
                    if (indent_len == text.size() && first_line != last_line) {
                        continue;
                    }
                    const Position pos{ln, indent_len};
                    const Position after = doc_.insert_text(pos, insert_prefix);
                    if (ln == cursor_.line && cursor_.col >= indent_len) {
                        cursor_.col += insert_prefix.size();
                    }
                    record_insert(pos, insert_prefix, orig_cursor, after, gid);
                }
            }
            nesting_cache_.invalidate_from(first_line);
            selection_anchor_.reset();
            active_match_.reset();
            preferred_vcol_ = -1;
            return;
        }
        case Macro::DeleteWordBack: {
            preferred_vcol_ = -1;
            active_match_.reset();
            if (selection_anchor_ && *selection_anchor_ != cursor_) {
                erase_selection_if_active(next_group_id());
                return;
            }
            selection_anchor_.reset();
            if (cursor_.col == 0) {
                if (cursor_.line > 0) {
                    const Position before = cursor_;
                    const Position a{cursor_.line - 1, doc_.line_length(cursor_.line - 1)};
                    std::string removed = doc_.erase_range(a, cursor_);
                    nesting_cache_.invalidate_from(a.line);
                    cursor_ = a;
                    record_delete(a, std::move(removed), before, cursor_, next_group_id());
                }
                return;
            }
            const std::string line = doc_.line_text(cursor_.line);
            std::size_t pos = cursor_.col;
            while (pos > 0) {
                const std::size_t p = utf8::prev_char(line, pos);
                if (is_word_byte(static_cast<unsigned char>(line[p]))) {
                    break;
                }
                pos = p;
            }
            while (pos > 0) {
                const std::size_t p = utf8::prev_char(line, pos);
                if (!is_word_byte(static_cast<unsigned char>(line[p]))) {
                    break;
                }
                pos = p;
            }
            const Position before = cursor_;
            const Position a{cursor_.line, pos};
            std::string removed = doc_.erase_range(a, cursor_);
            nesting_cache_.invalidate_from(a.line);
            cursor_ = a;
            record_delete(a, std::move(removed), before, cursor_, next_group_id());
            return;
        }
        case Macro::Cut: {
            if (!selection_anchor_ || *selection_anchor_ == cursor_) {
                status_message_ = "Nothing selected";
                return;
            }
            std::string sel = selected_text();
            clipboard_ = sel;
            if (!config_.clipboard_copy.empty()) {
                (void)clipboard::run_copy_command(config_.clipboard_copy, sel);
            }
            if (config_.system_clipboard) {
                pending_osc52_ = std::move(sel);
            }
            erase_selection_if_active(next_group_id());
            active_match_.reset();
            preferred_vcol_ = -1;
            status_message_ = "Cut";
            return;
        }
        case Macro::Paste: {
            if (!config_.clipboard_paste.empty()) {
                if (auto ext = clipboard::run_paste_command(config_.clipboard_paste)) {
                    handle_paste(*ext);
                    return;
                }
            }
            if (clipboard_.empty()) {
                status_message_ = "Clipboard empty";
                return;
            }
            handle_paste(clipboard_);
            return;
        }
    }
}

void Editor::handle_paste(std::string_view text) {
    if (text.empty()) {
        return;
    }
    if (token_kind_ != TokenKind::None) {
        // Paste first line only into active prompt.
        const std::size_t nl = text.find('\n');
        const std::string_view first_line = (nl == std::string_view::npos) ? text : text.substr(0, nl);
        prompt_text_.append(first_line);
        return;
    }
    // Lossless insert into document (zero border/markdown stripping).
    insert_at_cursor(text);
}

bool Editor::run_search(std::string_view pattern, bool from_next_char) {
    if (pattern.empty()) {
        active_match_.reset();
        return false;
    }
    auto re = PosixRegex::compile(pattern);
    if (!re) {
        active_match_.reset();
        status_message_ = "Invalid regex: " + re.error();
        return false;
    }

    const std::size_t n = doc_.line_count();
    const std::size_t start_line = cursor_.line;
    std::size_t start_col = cursor_.col;
    if (from_next_char) {
        const std::string cur = doc_.line_text(start_line);
        if (start_col < cur.size()) {
            start_col += std::max<std::size_t>(1, utf8::char_len(cur, start_col));
        } else {
            start_col = cur.size() + 1;
        }
    }

    const auto search_line = [&](std::size_t ln, std::size_t from_col) -> std::optional<MatchSpan> {
        const std::string text = doc_.line_text(ln);
        if (auto hit = re->search(text, from_col)) {
            return MatchSpan{ln, hit->first, hit->second};
        }
        return std::nullopt;
    };

    // Pass 1: current line from start_col to end, then subsequent lines
    if (auto hit = search_line(start_line, start_col)) {
        cursor_ = {hit->line, hit->start_col};
        selection_anchor_.reset();
        active_match_ = hit;
        preferred_vcol_ = -1;
        return true;
    }
    for (std::size_t ln = start_line + 1; ln < n; ++ln) {
        if (auto hit = search_line(ln, 0)) {
            cursor_ = {hit->line, hit->start_col};
            selection_anchor_.reset();
            active_match_ = hit;
            preferred_vcol_ = -1;
            return true;
        }
    }
    // Pass 2: wrap around from line 0 up to start_line
    for (std::size_t ln = 0; ln <= start_line; ++ln) {
        if (auto hit = search_line(ln, 0)) {
            cursor_ = {hit->line, hit->start_col};
            selection_anchor_.reset();
            active_match_ = hit;
            preferred_vcol_ = -1;
            status_message_ = "Wrapped search";
            return true;
        }
    }

    active_match_.reset();
    status_message_ = "Not found: " + std::string(pattern);
    return false;
}

void Editor::run_replace_all(std::string_view pattern, std::string_view replacement) {
    if (pattern.empty()) {
        return;
    }
    auto re = PosixRegex::compile(pattern);
    if (!re) {
        status_message_ = "Invalid regex: " + re.error();
        return;
    }

    const std::uint64_t gid = next_group_id();
    const Position orig_cursor = cursor_;
    std::size_t total_replaced = 0;
    std::size_t first_dirty = doc_.line_count();

    for (std::size_t ln = 0; ln < doc_.line_count(); ++ln) {
        const std::string old_line = doc_.line_text(ln);
        std::string new_line;
        std::size_t pos = 0;
        std::size_t line_hits = 0;

        while (pos <= old_line.size()) {
            auto hit = re->search(old_line, pos);
            if (!hit) {
                break;
            }
            const auto [s, e] = *hit;
            new_line.append(old_line.data() + pos, s - pos);
            new_line.append(replacement);
            ++line_hits;
            if (e > s) {
                pos = e;
            } else {
                // Zero-length match: copy one char forward so we always terminate.
                if (s < old_line.size()) {
                    const std::size_t step = std::max<std::size_t>(1, utf8::char_len(old_line, s));
                    new_line.append(old_line.data() + s, step);
                    pos = s + step;
                } else {
                    pos = old_line.size() + 1;
                    break;
                }
            }
        }

        if (line_hits == 0) {
            continue;
        }
        if (pos < old_line.size()) {
            new_line.append(old_line.data() + pos, old_line.size() - pos);
        }

        total_replaced += line_hits;
        if (first_dirty == doc_.line_count()) {
            first_dirty = ln;
        }

        if (!old_line.empty()) {
            std::string removed = doc_.erase_range({ln, 0}, {ln, old_line.size()});
            record_delete({ln, 0}, std::move(removed), orig_cursor, {ln, 0}, gid);
        }
        if (!new_line.empty()) {
            const Position after = doc_.insert_text({ln, 0}, new_line);
            record_insert({ln, 0}, std::move(new_line), orig_cursor, after, gid);
        }
    }

    if (total_replaced == 0) {
        status_message_ = "No matches for: " + std::string(pattern);
        return;
    }

    nesting_cache_.invalidate_from(first_dirty);
    selection_anchor_.reset();
    active_match_.reset();
    cursor_ = doc_.clamp(orig_cursor);
    preferred_vcol_ = -1;
    status_message_ = "Replaced " + std::to_string(total_replaced) +
                      (total_replaced == 1 ? " occurrence" : " occurrences");
}

void Editor::run_goto(std::string_view spec) {
    if (spec.empty()) {
        return;
    }
    std::size_t line_num = 0;
    std::size_t col_num = 1;

    const std::size_t colon = spec.find(':');
    const std::string_view line_part = (colon == std::string_view::npos) ? spec : spec.substr(0, colon);
    auto [p1, ec1] = std::from_chars(line_part.data(), line_part.data() + line_part.size(), line_num);
    if (ec1 != std::errc{} || p1 != line_part.data() + line_part.size() || line_num == 0) {
        status_message_ = "Invalid line number";
        return;
    }

    if (colon != std::string_view::npos) {
        const std::string_view col_part = spec.substr(colon + 1);
        if (!col_part.empty()) {
            auto [p2, ec2] = std::from_chars(col_part.data(), col_part.data() + col_part.size(), col_num);
            if (ec2 != std::errc{} || p2 != col_part.data() + col_part.size() || col_num == 0) {
                status_message_ = "Invalid column number";
                return;
            }
        }
    }

    goto_position(line_num, col_num);
}

void Editor::apply_token(TokenOp op, TokenKind kind, char32_t ch) {
    quit_armed_ = false;

    switch (op) {
        case TokenOp::Begin: {
            token_kind_ = kind;
            prompt_text_.clear();
            status_message_.clear();
            return;
        }
        case TokenOp::Char: {
            if (token_kind_ != TokenKind::None && ch != 0) {
                utf8::encode(ch, prompt_text_);
            }
            return;
        }
        case TokenOp::Erase: {
            if (token_kind_ != TokenKind::None && !prompt_text_.empty()) {
                const std::size_t prev = utf8::prev_char(prompt_text_, prompt_text_.size());
                prompt_text_.erase(prev);
            }
            return;
        }
        case TokenOp::Done: {
            const TokenKind active = token_kind_;
            const std::string text = std::move(prompt_text_);
            token_kind_ = TokenKind::None;
            prompt_text_.clear();

            if (active == TokenKind::Search) {
                const std::string query = text.empty() ? last_search_ : text;
                if (!query.empty()) {
                    last_search_ = query;
                    (void)run_search(query, true);
                }
            } else if (active == TokenKind::Goto) {
                run_goto(text);
            } else if (active == TokenKind::ReplaceFind) {
                if (!text.empty()) {
                    auto check = PosixRegex::compile(text);
                    if (!check) {
                        status_message_ = "Invalid regex: " + check.error();
                        return;
                    }
                    replace_pattern_ = text;
                    token_kind_ = TokenKind::ReplaceWith;
                    prompt_text_.clear();
                }
            } else if (active == TokenKind::ReplaceWith) {
                run_replace_all(replace_pattern_, text);
            }
            return;
        }
        case TokenOp::Cancel: {
            token_kind_ = TokenKind::None;
            prompt_text_.clear();
            status_message_.clear();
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

    if (const auto* paste = std::get_if<PasteEvent>(&ev)) {
        quit_armed_ = false;
        handle_paste(paste->text);
        return result;
    }

    const auto& key = std::get<KeyEvent>(ev);

    // Active prompt (Token) captures keys first
    if (token_kind_ != TokenKind::None) {
        switch (key.code) {
            case KeyCode::Enter:
                apply_token(TokenOp::Done);
                break;
            case KeyCode::Escape:
                apply_token(TokenOp::Cancel);
                break;
            case KeyCode::Backspace:
                apply_token(TokenOp::Erase);
                break;
            case KeyCode::Char:
                if (key.mods.ctrl && (key.cp == U'c' || key.cp == U'g' || key.cp == U'q')) {
                    apply_token(TokenOp::Cancel);
                } else if (!key.mods.ctrl && !key.mods.alt) {
                    apply_token(TokenOp::Char, token_kind_, key.cp);
                }
                break;
            default:
                break;
        }
        return result;
    }

    // Ctrl shortcuts
    if (key.code == KeyCode::Char && key.mods.ctrl && !key.mods.alt) {
        switch (key.cp) {
            case U'q':
                if (!modified_ || quit_armed_) {
                    result.quit = true;
                    return result;
                }
                quit_armed_ = true;
                status_message_ = "Unsaved changes — press Ctrl+Q again to quit";
                return result;
            case U's': apply_symbol(Symbol::Save); break;
            case U'z': apply_symbol(Symbol::Undo); break;
            case U'y': apply_symbol(Symbol::Redo); break;
            case U'a': apply_symbol(Symbol::SelectAll); break;
            case U'c': apply_symbol(Symbol::Copy); break;
            case U'x': apply_macro(Macro::Cut); break;
            case U'v': apply_macro(Macro::Paste); break;
            case U'/':
            case U'f': apply_token(TokenOp::Begin, TokenKind::Search); break;
            case U'r': apply_token(TokenOp::Begin, TokenKind::ReplaceFind); break;
            case U'g': apply_token(TokenOp::Begin, TokenKind::Goto); break;
            case U'k': apply_macro(Macro::ToggleComment); break;
            case U'w': apply_macro(Macro::DeleteWordBack); break;
            case U']': apply_symbol(Symbol::JumpMatchingDelim); break;
            default: break;
        }
        result.osc52_copy = std::move(pending_osc52_);
        return result;
    }

    // Regular & navigation keys
    switch (key.code) {
        case KeyCode::Char:
            if (!key.mods.ctrl && !key.mods.alt) {
                apply_symbol(Symbol::InsertChar, key.cp);
            }
            break;
        case KeyCode::Enter:
            apply_macro(Macro::EnterWithIndent);
            break;
        case KeyCode::Tab:
            apply_macro(Macro::Tab);
            break;
        case KeyCode::BackTab:
            apply_macro(Macro::Unindent);
            break;
        case KeyCode::Backspace:
            apply_symbol(Symbol::Backspace);
            break;
        case KeyCode::Delete:
            apply_symbol(Symbol::Delete);
            break;
        case KeyCode::Escape:
            apply_symbol(Symbol::ClearSelection);
            break;
        case KeyCode::Left:
            apply_symbol(key.mods.ctrl ? Symbol::WordLeft : Symbol::Left, 0, key.mods.shift);
            break;
        case KeyCode::Right:
            apply_symbol(key.mods.ctrl ? Symbol::WordRight : Symbol::Right, 0, key.mods.shift);
            break;
        case KeyCode::Up:
            apply_symbol(Symbol::Up, 0, key.mods.shift);
            break;
        case KeyCode::Down:
            apply_symbol(Symbol::Down, 0, key.mods.shift);
            break;
        case KeyCode::Home:
            apply_symbol(key.mods.ctrl ? Symbol::Top : Symbol::Home, 0, key.mods.shift);
            break;
        case KeyCode::End:
            apply_symbol(key.mods.ctrl ? Symbol::Bottom : Symbol::End, 0, key.mods.shift);
            break;
        case KeyCode::PageUp:
            apply_symbol(Symbol::PageUp, 0, key.mods.shift);
            break;
        case KeyCode::PageDown:
            apply_symbol(Symbol::PageDown, 0, key.mods.shift);
            break;
        case KeyCode::F2:
            apply_symbol(Symbol::ToggleLineNumbers);
            break;
        case KeyCode::F3:
            if (!last_search_.empty()) {
                (void)run_search(last_search_, true);
            }
            break;
        case KeyCode::F4:
            apply_symbol(Symbol::ToggleColorize);
            break;
        case KeyCode::F5:
            apply_symbol(Symbol::ToggleWordWrap);
            break;
        default:
            break;
    }

    result.osc52_copy = std::move(pending_osc52_);
    return result;
}

CellGrid Editor::render(int cols, int rows) {
    set_viewport_size(cols, rows);
    adjust_viewport(doc_, cursor_, cols, rows, show_line_numbers_, word_wrap_, tab_width_, scroll_row_, scroll_col_);

    std::string_view label;
    if (token_kind_ == TokenKind::Search) {
        label = "Search: ";
    } else if (token_kind_ == TokenKind::Goto) {
        label = "Goto (line[:col]): ";
    } else if (token_kind_ == TokenKind::ReplaceFind) {
        label = "Replace (regex): ";
    } else if (token_kind_ == TokenKind::ReplaceWith) {
        label = "Replace with: ";
    }

    const std::string fname = filename_.string();
    ViewState state{
        .cursor = cursor_,
        .selection_anchor = selection_anchor_,
        .active_match = active_match_,
        .scroll_row = scroll_row_,
        .scroll_col = scroll_col_,
        .tab_width = tab_width_,
        .show_line_numbers = show_line_numbers_,
        .word_wrap = word_wrap_,
        .show_version = config_.show_version,
        .colorize = colorize_,
        .syntax_profile = syntax_profile_,
        .nesting_cache = &nesting_cache_,
        .modified = modified_,
        .filename = fname,
        .status_message = status_message_,
        .prompt_label = label,
        .prompt_text = prompt_text_,
    };
    return mod::render(doc_, state, cols, rows);
}

} // namespace mod
