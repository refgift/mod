#include "controller/editor_ops.hpp"

#include "model/safety.hpp"

#include <algorithm>
#include <chrono>

namespace mod {

void EditorOps::sync_group_seq(Editor& ed) noexcept {
    std::uint64_t max_gid = ed.group_seq_;
    for (const auto& op : ed.undo_.undo_entries()) {
        max_gid = std::max(max_gid, op.group_id);
    }
    for (const auto& op : ed.undo_.redo_entries()) {
        max_gid = std::max(max_gid, op.group_id);
    }
    ed.group_seq_ = max_gid;
}

void EditorOps::maybe_autosave(Editor& ed, bool timer_tick) {
    if (!ed.modified_ || ed.save_blocked_ || ed.filename_.empty()) {
        return;
    }
    bool due = (ed.config_.autosave_edits > 0 && ed.edits_since_autosave_ >= ed.config_.autosave_edits);
    if (!due && timer_tick && ed.config_.autosave_seconds > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - ed.last_autosave_
        ).count();
        due = (elapsed >= ed.config_.autosave_seconds);
    }
    if (due) {
        (void)ed.write_recovery_if_modified();
    }
}

void EditorOps::save(Editor& ed) {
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
        (void)safety::save_undo_history(ed.undo_, safety::HistoryKey{ed.doc_, ed.filename_, ed.config_.undo_dir});
    }
    ed.status_message_ = "Saved " + ed.filename_.filename().string();
}

void EditorOps::restore_recovery(Editor& ed) {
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
    std::string old_all = ed.doc_.erase_range({0, 0}, {last_ln, ed.doc_.line_length(last_ln)});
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

} // namespace mod
