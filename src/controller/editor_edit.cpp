#include "controller/editor_ops.hpp"

#include "util/clipboard.hpp"
#include "util/utf8.hpp"

#include <algorithm>

namespace mod {

std::uint64_t EditorOps::next_gid(Editor& ed) noexcept {
    return ++ed.group_seq_;
}

void EditorOps::record_insert(
    Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid
) {
    ed.undo_.record(EditOp{true, pos, std::move(text), before, after, gid});
    ed.modified_ = true;
    ++ed.edits_since_autosave_;
}

void EditorOps::record_delete(
    Editor& ed, Position pos, std::string text, Position before, Position after, std::uint64_t gid
) {
    ed.undo_.record(EditOp{false, pos, std::move(text), before, after, gid});
    ed.modified_ = true;
    ++ed.edits_since_autosave_;
}

void EditorOps::erase_selection_if_active(Editor& ed, std::uint64_t gid) {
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

void EditorOps::insert_at_cursor(Editor& ed, std::string_view text) {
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

void EditorOps::do_backspace(Editor& ed) {
    ed.view_.preferred_vcol = -1;
    ed.active_match_.reset();
    if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
        erase_selection_if_active(ed, next_gid(ed));
        return;
    }
    ed.selection_anchor_.reset();
    if (ed.cursor_.col == 0 && ed.cursor_.line == 0) {
        return;
    }
    const Position before = ed.cursor_;
    const Position a = (ed.cursor_.col > 0)
                           ? Position{ed.cursor_.line, utf8::prev_char(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col)}
                           : Position{ed.cursor_.line - 1, ed.doc_.line_length(ed.cursor_.line - 1)};
    std::string removed = ed.doc_.erase_range(a, ed.cursor_);
    ed.nesting_cache_.invalidate_from(a.line);
    ed.cursor_ = a;
    record_delete(ed, a, std::move(removed), before, ed.cursor_, next_gid(ed));
}

void EditorOps::do_delete(Editor& ed) {
    ed.view_.preferred_vcol = -1;
    ed.active_match_.reset();
    if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
        erase_selection_if_active(ed, next_gid(ed));
        return;
    }
    ed.selection_anchor_.reset();
    const std::size_t len = ed.doc_.line_length(ed.cursor_.line);
    if (ed.cursor_.col >= len && ed.cursor_.line + 1 >= ed.doc_.line_count()) {
        return;
    }
    const Position before = ed.cursor_;
    const Position b = (ed.cursor_.col < len)
                           ? Position{ed.cursor_.line, ed.cursor_.col + std::max<std::size_t>(1, utf8::char_len(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col))}
                           : Position{ed.cursor_.line + 1, 0};
    std::string removed = ed.doc_.erase_range(ed.cursor_, b);
    ed.nesting_cache_.invalidate_from(ed.cursor_.line);
    record_delete(ed, ed.cursor_, std::move(removed), before, ed.cursor_, next_gid(ed));
}

void EditorOps::do_delete_word_back(Editor& ed) {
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

void EditorOps::do_undo(Editor& ed) {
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
        ed.cursor_.col = utf8::snap_to_boundary(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col);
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

void EditorOps::do_redo(Editor& ed) {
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
        ed.cursor_.col = utf8::snap_to_boundary(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col);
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

void EditorOps::copy_to_clipboards(Editor& ed, std::string text) {
    ed.clipboard_ = text;
    if (!ed.config_.clipboard_copy.empty()) {
        (void)clipboard::run_copy_command(ed.config_.clipboard_copy, text);
    }
    if (ed.config_.system_clipboard) {
        ed.pending_osc52_ = std::move(text);
    }
}

void EditorOps::handle_paste(Editor& ed, std::string_view text) {
    if (text.empty()) {
        return;
    }
    if (ed.prompt_.active()) {
        ed.prompt_.paste_first_line(text);
        return;
    }
    insert_at_cursor(ed, text);
}

} // namespace mod
