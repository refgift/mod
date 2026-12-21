#include "model/undo.hpp"

namespace mod {

Position EditOp::text_end() const noexcept {
    Position end = pos;
    for (const char c : text) {
        if (c == '\n') {
            ++end.line;
            end.col = 0;
        } else {
            ++end.col;
        }
    }
    return end;
}

UndoLog::UndoLog(std::size_t max_bytes) noexcept
    : max_bytes_(max_bytes) {}

std::size_t UndoLog::op_cost(const EditOp& op) noexcept {
    return sizeof(EditOp) + op.text.size();
}

std::size_t UndoLog::sum_cost(const std::deque<EditOp>& ops) noexcept {
    std::size_t n = 0;
    for (const auto& op : ops) {
        n += op_cost(op);
    }
    return n;
}

void UndoLog::discard_redo() noexcept {
    for (const auto& op : redo_) {
        total_bytes_ -= op_cost(op);
    }
    redo_.clear();
}

void UndoLog::add(std::deque<EditOp>& side, EditOp op) {
    total_bytes_ += op_cost(op);
    side.push_back(std::move(op));
}

std::optional<EditOp> UndoLog::pop(std::deque<EditOp>& side) {
    if (side.empty()) {
        return std::nullopt;
    }
    EditOp op = std::move(side.back());
    side.pop_back();
    total_bytes_ -= op_cost(op);
    return op;
}

void UndoLog::enforce_cap() noexcept {
    while (total_bytes_ > max_bytes_ && undo_.size() > 1) {
        total_bytes_ -= op_cost(undo_.front());
        undo_.pop_front();
    }
    while (total_bytes_ > max_bytes_ && !redo_.empty()) {
        total_bytes_ -= op_cost(redo_.front());
        redo_.pop_front();
    }
}

void UndoLog::record(EditOp op) {
    discard_redo();
    add(undo_, std::move(op));
    enforce_cap();
}

std::optional<EditOp> UndoLog::pop_undo() {
    return pop(undo_);
}

std::optional<EditOp> UndoLog::pop_redo() {
    return pop(redo_);
}

void UndoLog::push_redo(EditOp op) {
    add(redo_, std::move(op));
    enforce_cap();
}

void UndoLog::repush_undo(EditOp op) {
    add(undo_, std::move(op));
    enforce_cap();
}

void UndoLog::clear() noexcept {
    undo_.clear();
    redo_.clear();
    total_bytes_ = 0;
}

void UndoLog::restore(std::deque<EditOp> undo_ops, std::deque<EditOp> redo_ops) {
    clear();
    total_bytes_ = sum_cost(undo_ops) + sum_cost(redo_ops);
    undo_ = std::move(undo_ops);
    redo_ = std::move(redo_ops);
    enforce_cap();
}

std::size_t UndoLog::undo_count() const noexcept {
    return undo_.size();
}

std::size_t UndoLog::redo_count() const noexcept {
    return redo_.size();
}

std::size_t UndoLog::total_bytes() const noexcept {
    return total_bytes_;
}

const std::deque<EditOp>& UndoLog::undo_entries() const noexcept {
    return undo_;
}

const std::deque<EditOp>& UndoLog::redo_entries() const noexcept {
    return redo_;
}

std::optional<std::uint64_t> UndoLog::peek_undo_group() const noexcept {
    if (undo_.empty()) {
        return std::nullopt;
    }
    return undo_.back().group_id;
}

std::optional<std::uint64_t> UndoLog::peek_redo_group() const noexcept {
    if (redo_.empty()) {
        return std::nullopt;
    }
    return redo_.back().group_id;
}

} // namespace mod
