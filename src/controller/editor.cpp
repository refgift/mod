#include "controller/editor.hpp"

#include "controller/keymap.hpp"
#include "controller/search.hpp"
#include "model/safety.hpp"
#include "util/clipboard.hpp"
#include "util/utf8.hpp"

#include <algorithm>
#include <cctype>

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

std::size_t prev_word_col(std::string_view line, std::size_t start_col) noexcept {
    std::size_t pos = start_col;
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
    return pos;
}

} // namespace

struct EditorOps {
    static std::uint64_t next_gid(Editor& ed) noexcept { return ++ed.group_seq_; }

    static void record_insert(
        Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid
    ) {
        ed.undo_.record(EditOp{true, pos, std::move(text), before, after, gid});
        ed.modified_ = true;
        ++ed.edits_since_autosave_;
    }

    static void record_delete(
        Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid
    ) {
        ed.undo_.record(EditOp{false, pos, std::move(text), before, after, gid});
        ed.modified_ = true;
        ++ed.edits_since_autosave_;
    }

    static void sync_group_seq(Editor& ed) noexcept {
        std::uint64_t max_gid = ed.group_seq_;
        for (const auto& op : ed.undo_.undo_entries()) {
            max_gid = std::max(max_gid, op.group_id);
        }
        for (const auto& op : ed.undo_.redo_entries()) {
            max_gid = std::max(max_gid, op.group_id);
        }
        ed.group_seq_ = max_gid;
    }

    static void maybe_autosave(Editor& ed, bool timer_tick) {
        if (!ed.modified_ || ed.save_blocked_ || ed.filename_.empty()) {
            return;
        }
        bool due = false;
        if (ed.config_.autosave_edits > 0 && ed.edits_since_autosave_ >= ed.config_.autosave_edits) {
            due = true;
        }
        if (!due && timer_tick && ed.config_.autosave_seconds > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - ed.last_autosave_
            ).count();
            if (elapsed >= ed.config_.autosave_seconds) {
                due = true;
            }
        }
        if (due) {
            (void)ed.write_recovery_if_modified();
        }
    }

    static void do_restore_recovery(Editor& ed) {
        if (ed.filename_.empty() || !safety::has_recovery_file(ed.filename_)) {
            ed.status_message_ = "No recovery file";
            return;
        }
        auto loaded = Document::load_file(safety::recovery_path_for(ed.filename_));
        if (!loaded) {
            ed.status_message_ = "Recovery load failed: " + loaded.error().message;
            return;
        }
        const std::uint64_t gid = next_gid(ed);
        const Position before = ed.cursor_;
        const std::size_t last_ln = ed.doc_.line_count() - 1;
        const Position doc_end{last_ln, ed.doc_.line_length(last_ln)};
        std::string old_all = ed.doc_.erase_range({0, 0}, doc_end);
        if (!old_all.empty()) {
            record_delete(ed, {0, 0}, std::move(old_all), before, {0, 0}, gid);
        }
        std::string rec_all = loaded->all_text();
        if (!rec_all.empty()) {
            const Position after = ed.doc_.insert_text({0, 0}, rec_all);
            record_insert(ed, {0, 0}, std::move(rec_all), before, after, gid);
        }
        ed.nesting_cache_.clear();
        ed.cursor_ = {0, 0};
        ed.selection_anchor_.reset();
        ed.active_match_.reset();
        ed.recovery_available_ = false;
        ed.modified_ = true;
        ed.view_.preferred_vcol = -1;
        ed.status_message_ = "Recovered unsaved buffer — press Ctrl+S to save";
    }

    static void erase_selection_if_active(Editor& ed, std::uint64_t gid) {
        if (!ed.selection_anchor_ || *ed.selection_anchor_ == ed.cursor_) {
            ed.selection_anchor_.reset();
            return;
        }
        const Position a = std::min(*ed.selection_anchor_, ed.cursor_);
        const Position b = std::max(*ed.selection_anchor_, ed.cursor_);
        const Position before = ed.cursor_;
        std::string removed = ed.doc_.erase_range(a, b);
        ed.nesting_cache_.invalidate_from(a.line);
        ed.cursor_ = a;
        ed.selection_anchor_.reset();
        if (!removed.empty()) {
            record_delete(ed, a, std::move(removed), before, ed.cursor_, gid);
        }
    }

    static void insert_at_cursor(Editor& ed, std::string_view text) {
        if (text.empty()) {
            return;
        }
        const std::uint64_t gid = next_gid(ed);
        erase_selection_if_active(ed, gid);
        const Position before = ed.cursor_;
        const Position after = ed.doc_.insert_text(ed.cursor_, text);
        ed.nesting_cache_.invalidate_from(before.line);
        ed.cursor_ = after;
        record_insert(ed, before, std::string(text), before, after, gid);
        ed.active_match_.reset();
        ed.view_.preferred_vcol = -1;
    }

    static void move_cursor(Editor& ed, Position target, bool extend) noexcept {
        if (extend) {
            if (!ed.selection_anchor_) {
                ed.selection_anchor_ = ed.cursor_;
            }
        } else {
            ed.selection_anchor_.reset();
        }
        ed.cursor_ = ed.doc_.clamp(target);
    }

    static void move_vertical(Editor& ed, std::ptrdiff_t delta, bool extend) {
        if (ed.view_.preferred_vcol < 0) {
            ed.view_.preferred_vcol =
                utf8::visual_column(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col, ed.view_.tab_width);
        }
        const auto max_line = static_cast<std::ptrdiff_t>(ed.doc_.line_count() - 1);
        const std::ptrdiff_t raw = static_cast<std::ptrdiff_t>(ed.cursor_.line) + delta;
        if (raw < 0) {
            move_cursor(ed, {0, 0}, extend);
            return;
        }
        if (raw > max_line) {
            const auto last = static_cast<std::size_t>(max_line);
            move_cursor(ed, {last, ed.doc_.line_length(last)}, extend);
            return;
        }
        const auto target_line = static_cast<std::size_t>(raw);
        const std::size_t col = utf8::byte_offset_for_visual_col(
            ed.doc_.line_text(target_line), ed.view_.preferred_vcol, ed.view_.tab_width
        );
        move_cursor(ed, {target_line, col}, extend);
    }

    static void move_word(Editor& ed, bool forward, bool extend) {
        ed.view_.preferred_vcol = -1;
        if (!forward) {
            if (ed.cursor_.col == 0) {
                if (ed.cursor_.line > 0) {
                    const std::size_t prev = ed.cursor_.line - 1;
                    move_cursor(ed, {prev, ed.doc_.line_length(prev)}, extend);
                }
                return;
            }
            const std::string line = ed.doc_.line_text(ed.cursor_.line);
            move_cursor(ed, {ed.cursor_.line, prev_word_col(line, ed.cursor_.col)}, extend);
            return;
        }

        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        if (ed.cursor_.col >= line.size()) {
            if (ed.cursor_.line + 1 < ed.doc_.line_count()) {
                move_cursor(ed, {ed.cursor_.line + 1, 0}, extend);
            }
            return;
        }
        std::size_t pos = ed.cursor_.col;
        while (pos < line.size() && is_word_byte(static_cast<unsigned char>(line[pos]))) {
            pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
        }
        while (pos < line.size() && !is_word_byte(static_cast<unsigned char>(line[pos]))) {
            pos += std::max<std::size_t>(1, utf8::char_len(line, pos));
        }
        move_cursor(ed, {ed.cursor_.line, pos}, extend);
    }

    static void do_backspace(Editor& ed) {
        ed.view_.preferred_vcol = -1;
        ed.active_match_.reset();
        if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
            erase_selection_if_active(ed, next_gid(ed));
            return;
        }
        ed.selection_anchor_.reset();
        if (ed.cursor_.col > 0) {
            const std::string line = ed.doc_.line_text(ed.cursor_.line);
            const Position before = ed.cursor_;
            const Position a{ed.cursor_.line, utf8::prev_char(line, ed.cursor_.col)};
            std::string removed = ed.doc_.erase_range(a, ed.cursor_);
            ed.nesting_cache_.invalidate_from(a.line);
            ed.cursor_ = a;
            record_delete(ed, a, std::move(removed), before, ed.cursor_, next_gid(ed));
        } else if (ed.cursor_.line > 0) {
            const Position before = ed.cursor_;
            const Position a{ed.cursor_.line - 1, ed.doc_.line_length(ed.cursor_.line - 1)};
            std::string removed = ed.doc_.erase_range(a, ed.cursor_);
            ed.nesting_cache_.invalidate_from(a.line);
            ed.cursor_ = a;
            record_delete(ed, a, std::move(removed), before, ed.cursor_, next_gid(ed));
        }
    }

    static void do_delete(Editor& ed) {
        ed.view_.preferred_vcol = -1;
        ed.active_match_.reset();
        if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
            erase_selection_if_active(ed, next_gid(ed));
            return;
        }
        ed.selection_anchor_.reset();
        const std::size_t len = ed.doc_.line_length(ed.cursor_.line);
        if (ed.cursor_.col < len) {
            const std::string line = ed.doc_.line_text(ed.cursor_.line);
            const std::size_t step = std::max<std::size_t>(1, utf8::char_len(line, ed.cursor_.col));
            const Position before = ed.cursor_;
            std::string removed = ed.doc_.erase_range(ed.cursor_, {ed.cursor_.line, ed.cursor_.col + step});
            ed.nesting_cache_.invalidate_from(ed.cursor_.line);
            record_delete(ed, ed.cursor_, std::move(removed), before, ed.cursor_, next_gid(ed));
        } else if (ed.cursor_.line + 1 < ed.doc_.line_count()) {
            const Position before = ed.cursor_;
            std::string removed = ed.doc_.erase_range(ed.cursor_, {ed.cursor_.line + 1, 0});
            ed.nesting_cache_.invalidate_from(ed.cursor_.line);
            record_delete(ed, ed.cursor_, std::move(removed), before, ed.cursor_, next_gid(ed));
        }
    }

    static void do_undo(Editor& ed) {
        ed.view_.preferred_vcol = -1;
        ed.selection_anchor_.reset();
        ed.active_match_.reset();
        auto first = ed.undo_.pop_undo();
        if (!first) {
            ed.status_message_ = "Nothing to undo";
            return;
        }
        const std::uint64_t gid = first->group_id;
        auto apply_inverse = [&](EditOp op) {
            if (op.is_insert) {
                (void)ed.doc_.erase_range(op.pos, op.cursor_after);
            } else {
                (void)ed.doc_.insert_text(op.pos, op.text);
            }
            ed.nesting_cache_.invalidate_from(op.pos.line);
            ed.cursor_ = ed.doc_.clamp(op.cursor_before);
            ed.undo_.push_redo(std::move(op));
        };
        apply_inverse(std::move(*first));
        while (gid != 0 && ed.undo_.peek_undo_group() == gid) {
            if (auto next = ed.undo_.pop_undo()) {
                apply_inverse(std::move(*next));
            }
        }
        ed.modified_ = true;
    }

    static void do_redo(Editor& ed) {
        ed.view_.preferred_vcol = -1;
        ed.selection_anchor_.reset();
        ed.active_match_.reset();
        auto first = ed.undo_.pop_redo();
        if (!first) {
            ed.status_message_ = "Nothing to redo";
            return;
        }
        const std::uint64_t gid = first->group_id;
        auto reapply = [&](EditOp op) {
            if (op.is_insert) {
                op.cursor_after = ed.doc_.insert_text(op.pos, op.text);
            } else {
                Position end = op.pos;
                for (const char c : op.text) {
                    if (c == '\n') {
                        ++end.line;
                        end.col = 0;
                    } else {
                        ++end.col;
                    }
                }
                (void)ed.doc_.erase_range(op.pos, end);
            }
            ed.nesting_cache_.invalidate_from(op.pos.line);
            ed.cursor_ = ed.doc_.clamp(op.cursor_after);
            ed.undo_.push_undo_without_clearing_redo(std::move(op));
        };
        reapply(std::move(*first));
        while (gid != 0 && ed.undo_.peek_redo_group() == gid) {
            if (auto next = ed.undo_.pop_redo()) {
                reapply(std::move(*next));
            }
        }
        ed.modified_ = true;
    }

    static void copy_to_clipboards(Editor& ed, std::string text) {
        ed.clipboard_ = text;
        if (!ed.config_.clipboard_copy.empty()) {
            (void)clipboard::run_copy_command(ed.config_.clipboard_copy, text);
        }
        if (ed.config_.system_clipboard) {
            ed.pending_osc52_ = std::move(text);
        }
    }

    static void do_save(Editor& ed) {
        if (ed.save_blocked_) {
            ed.status_message_ = "Save blocked: file failed safety checks on load";
            return;
        }
        if (ed.filename_.empty()) {
            ed.status_message_ = "No filename";
            return;
        }
        auto res = ed.doc_.save_file(ed.filename_);
        if (!res) {
            ed.status_message_ = "Save failed: " + res.error().message;
            return;
        }
        ed.modified_ = false;
        ed.edits_since_autosave_ = 0;
        ed.recovery_available_ = false;
        ed.last_autosave_ = std::chrono::steady_clock::now();
        safety::remove_recovery_file(ed.filename_);
        if (ed.config_.persistent_undo) {
            (void)safety::save_undo_history(ed.undo_, ed.doc_, ed.filename_, ed.config_.undo_dir);
        }
        ed.status_message_ = "Saved " + ed.filename_.filename().string();
    }

    static void do_enter_indent(Editor& ed) {
        const std::uint64_t gid = next_gid(ed);
        erase_selection_if_active(ed, gid);
        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        const std::string_view prefix = std::string_view(line).substr(0, ed.cursor_.col);
        std::string indent = leading_whitespace(prefix);

        std::size_t scan = prefix.size();
        while (scan > 0 && (prefix[scan - 1] == ' ' || prefix[scan - 1] == '\t')) {
            --scan;
        }
        if (scan > 0 && (prefix[scan - 1] == '{' || prefix[scan - 1] == '(' || prefix[scan - 1] == '[')) {
            if (ed.config_.spaces_for_tab) {
                indent.append(static_cast<std::size_t>(ed.view_.tab_width), ' ');
            } else {
                indent.push_back('\t');
            }
        }

        std::string inserted;
        inserted.reserve(1 + indent.size());
        inserted.push_back('\n');
        inserted.append(indent);

        const Position before = ed.cursor_;
        const Position after = ed.doc_.insert_text(ed.cursor_, inserted);
        ed.nesting_cache_.invalidate_from(before.line);
        ed.cursor_ = after;
        record_insert(ed, before, std::move(inserted), before, after, gid);
        ed.active_match_.reset();
        ed.view_.preferred_vcol = -1;
    }

    static void do_unindent(Editor& ed) {
        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        std::size_t remove_count = 0;
        if (!line.empty() && line[0] == '\t') {
            remove_count = 1;
        } else {
            while (remove_count < static_cast<std::size_t>(ed.view_.tab_width) &&
                   remove_count < line.size() && line[remove_count] == ' ') {
                ++remove_count;
            }
        }
        if (remove_count == 0) {
            return;
        }
        const Position before = ed.cursor_;
        std::string removed = ed.doc_.erase_range({ed.cursor_.line, 0}, {ed.cursor_.line, remove_count});
        ed.nesting_cache_.invalidate_from(ed.cursor_.line);
        ed.cursor_.col = (ed.cursor_.col > remove_count) ? (ed.cursor_.col - remove_count) : 0;
        ed.selection_anchor_.reset();
        record_delete(ed, {ed.cursor_.line, 0}, std::move(removed), before, ed.cursor_, next_gid(ed));
        ed.view_.preferred_vcol = -1;
    }

    static void do_toggle_comment(Editor& ed) {
        const std::string_view token = comment_prefix_for(ed.syntax_profile_);
        std::size_t first_line = ed.cursor_.line;
        std::size_t last_line = ed.cursor_.line;
        if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
            const Position a = std::min(*ed.selection_anchor_, ed.cursor_);
            const Position b = std::max(*ed.selection_anchor_, ed.cursor_);
            first_line = a.line;
            last_line = b.line;
            if (b.col == 0 && last_line > first_line) {
                --last_line;
            }
        }

        bool has_non_empty = false;
        bool all_commented = true;
        for (std::size_t ln = first_line; ln <= last_line; ++ln) {
            const std::string text = ed.doc_.line_text(ln);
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

        const std::uint64_t gid = next_gid(ed);
        const Position orig_cursor = ed.cursor_;
        std::string insert_prefix(token);
        insert_prefix.push_back(' ');

        for (std::size_t ln = first_line; ln <= last_line; ++ln) {
            const std::string text = ed.doc_.line_text(ln);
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
                std::string removed = ed.doc_.erase_range(pos, {ln, indent_len + remove_len});
                if (ln == ed.cursor_.line) {
                    if (ed.cursor_.col > indent_len + remove_len) {
                        ed.cursor_.col -= remove_len;
                    } else if (ed.cursor_.col > indent_len) {
                        ed.cursor_.col = indent_len;
                    }
                }
                record_delete(ed, pos, std::move(removed), orig_cursor, ed.cursor_, gid);
            } else {
                if (indent_len == text.size() && first_line != last_line) {
                    continue;
                }
                const Position pos{ln, indent_len};
                const Position after = ed.doc_.insert_text(pos, insert_prefix);
                if (ln == ed.cursor_.line && ed.cursor_.col >= indent_len) {
                    ed.cursor_.col += insert_prefix.size();
                }
                record_insert(ed, pos, insert_prefix, orig_cursor, after, gid);
            }
        }
        ed.nesting_cache_.invalidate_from(first_line);
        ed.selection_anchor_.reset();
        ed.active_match_.reset();
        ed.view_.preferred_vcol = -1;
    }

    static void do_delete_word_back(Editor& ed) {
        ed.view_.preferred_vcol = -1;
        ed.active_match_.reset();
        if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
            erase_selection_if_active(ed, next_gid(ed));
            return;
        }
        ed.selection_anchor_.reset();
        if (ed.cursor_.col == 0) {
            do_backspace(ed);
            return;
        }
        const std::string line = ed.doc_.line_text(ed.cursor_.line);
        const Position before = ed.cursor_;
        const Position a{ed.cursor_.line, prev_word_col(line, ed.cursor_.col)};
        std::string removed = ed.doc_.erase_range(a, ed.cursor_);
        ed.nesting_cache_.invalidate_from(a.line);
        ed.cursor_ = a;
        record_delete(ed, a, std::move(removed), before, ed.cursor_, next_gid(ed));
    }

    static void handle_paste(Editor& ed, std::string_view text) {
        if (text.empty()) {
            return;
        }
        if (ed.prompt_.active()) {
            ed.prompt_.paste_first_line(text);
            return;
        }
        insert_at_cursor(ed, text);
    }

    static void run_search(Editor& ed, std::string_view pattern, bool from_next_char) {
        const SearchOutcome outcome = find_next_match(ed.doc_, ed.cursor_, pattern, from_next_char);
        if (!outcome.error.empty()) {
            ed.active_match_.reset();
            ed.status_message_ = outcome.error;
            return;
        }
        if (!outcome.match) {
            ed.active_match_.reset();
            ed.status_message_ = "Not found: " + std::string(pattern);
            return;
        }
        ed.cursor_ = {outcome.match->line, outcome.match->start_col};
        ed.selection_anchor_.reset();
        ed.active_match_ = outcome.match;
        ed.view_.preferred_vcol = -1;
        if (outcome.wrapped) {
            ed.status_message_ = "Wrapped search";
        }
    }

    static void run_replace_all(Editor& ed, std::string_view pattern, std::string_view replacement) {
        if (pattern.empty()) {
            return;
        }
        auto re = PosixRegex::compile(pattern);
        if (!re) {
            ed.status_message_ = "Invalid regex: " + re.error();
            return;
        }
        const std::uint64_t gid = next_gid(ed);
        const Position orig_cursor = ed.cursor_;
        std::size_t total_replaced = 0;
        std::size_t first_dirty = ed.doc_.line_count();

        for (std::size_t ln = 0; ln < ed.doc_.line_count(); ++ln) {
            const std::string old_line = ed.doc_.line_text(ln);
            LineReplaceResult line_res = replace_in_line(old_line, *re, replacement);
            if (line_res.count == 0) {
                continue;
            }
            total_replaced += line_res.count;
            if (first_dirty == ed.doc_.line_count()) {
                first_dirty = ln;
            }
            if (!old_line.empty()) {
                std::string removed = ed.doc_.erase_range({ln, 0}, {ln, old_line.size()});
                record_delete(ed, {ln, 0}, std::move(removed), orig_cursor, {ln, 0}, gid);
            }
            if (!line_res.text.empty()) {
                const Position after = ed.doc_.insert_text({ln, 0}, line_res.text);
                record_insert(ed, {ln, 0}, std::move(line_res.text), orig_cursor, after, gid);
            }
        }

        if (total_replaced == 0) {
            ed.status_message_ = "No matches for: " + std::string(pattern);
            return;
        }
        ed.nesting_cache_.invalidate_from(first_dirty);
        ed.selection_anchor_.reset();
        ed.active_match_.reset();
        ed.cursor_ = ed.doc_.clamp(orig_cursor);
        ed.view_.preferred_vcol = -1;
        ed.status_message_ = "Replaced " + std::to_string(total_replaced) +
                             (total_replaced == 1 ? " occurrence" : " occurrences");
    }
};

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
        if (ed.config_.persistent_undo) {
            if (safety::load_undo_history(ed.undo_, ed.doc_, path, ed.config_.undo_dir)) {
                EditorOps::sync_group_seq(ed);
            }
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
    auto res = safety::write_recovery_file(doc_, filename_);
    if (!res) {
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
    const std::size_t target_col =
        (one_based_col <= 1) ? 0 : std::min(one_based_col - 1, doc_.line_length(target_line));
    cursor_ = doc_.clamp({target_line, target_col});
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
        case Symbol::Newline:
            EditorOps::insert_at_cursor(*this, "\n");
            return;
        case Symbol::Left:
            view_.preferred_vcol = -1;
            if (!extend_selection && selection_anchor_ && *selection_anchor_ != cursor_) {
                EditorOps::move_cursor(*this, std::min(*selection_anchor_, cursor_), false);
            } else if (cursor_.col > 0) {
                const std::string line = doc_.line_text(cursor_.line);
                EditorOps::move_cursor(*this, {cursor_.line, utf8::prev_char(line, cursor_.col)}, extend_selection);
            } else if (cursor_.line > 0) {
                const std::size_t prev = cursor_.line - 1;
                EditorOps::move_cursor(*this, {prev, doc_.line_length(prev)}, extend_selection);
            }
            return;
        case Symbol::Right:
            view_.preferred_vcol = -1;
            if (!extend_selection && selection_anchor_ && *selection_anchor_ != cursor_) {
                EditorOps::move_cursor(*this, std::max(*selection_anchor_, cursor_), false);
            } else if (cursor_.col < doc_.line_length(cursor_.line)) {
                const std::string line = doc_.line_text(cursor_.line);
                const std::size_t step = std::max<std::size_t>(1, utf8::char_len(line, cursor_.col));
                EditorOps::move_cursor(*this, {cursor_.line, cursor_.col + step}, extend_selection);
            } else if (cursor_.line + 1 < doc_.line_count()) {
                EditorOps::move_cursor(*this, {cursor_.line + 1, 0}, extend_selection);
            }
            return;
        case Symbol::Up:        EditorOps::move_vertical(*this, -1, extend_selection); return;
        case Symbol::Down:      EditorOps::move_vertical(*this, 1, extend_selection); return;
        case Symbol::PageUp:    EditorOps::move_vertical(*this, -std::max(1, view_.rows - 1), extend_selection); return;
        case Symbol::PageDown:  EditorOps::move_vertical(*this, std::max(1, view_.rows - 1), extend_selection); return;
        case Symbol::WordLeft:  EditorOps::move_word(*this, false, extend_selection); return;
        case Symbol::WordRight: EditorOps::move_word(*this, true, extend_selection); return;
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
        case Symbol::Backspace: EditorOps::do_backspace(*this); return;
        case Symbol::Delete:    EditorOps::do_delete(*this); return;
        case Symbol::Undo:      EditorOps::do_undo(*this); return;
        case Symbol::Redo:      EditorOps::do_redo(*this); return;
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
        case Symbol::Save: EditorOps::do_save(*this); return;
        case Symbol::ToggleLineNumbers:
            view_.show_line_numbers = !view_.show_line_numbers;
            return;
        case Symbol::ToggleColorize:
            view_.colorize = !view_.colorize;
            status_message_ = view_.colorize ? "Colorization: on" : "Colorization: off";
            return;
        case Symbol::ToggleWordWrap:
            set_word_wrap(!view_.word_wrap);
            status_message_ = view_.word_wrap ? "Word wrap: on" : "Word wrap: off";
            return;
        case Symbol::RestoreRecovery:
            EditorOps::do_restore_recovery(*this);
            return;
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
        case Macro::Tab:
            if (config_.spaces_for_tab) {
                const int vcol = utf8::visual_column(doc_.line_text(cursor_.line), cursor_.col, view_.tab_width);
                const int spaces = view_.tab_width - (vcol % view_.tab_width);
                EditorOps::insert_at_cursor(*this, std::string(static_cast<std::size_t>(spaces), ' '));
            } else {
                EditorOps::insert_at_cursor(*this, "\t");
            }
            return;
        case Macro::Unindent:       EditorOps::do_unindent(*this); return;
        case Macro::ToggleComment:  EditorOps::do_toggle_comment(*this); return;
        case Macro::DeleteWordBack: EditorOps::do_delete_word_back(*this); return;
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
        case TokenOp::Char:
            prompt_.push_char(ch);
            return;
        case TokenOp::Erase:
            prompt_.erase_char();
            return;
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
        doc_,
        cursor_,
        cols,
        rows,
        view_.show_line_numbers,
        view_.word_wrap,
        view_.tab_width,
        view_.scroll_row,
        view_.scroll_col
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
