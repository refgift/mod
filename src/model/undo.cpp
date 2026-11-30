#include "model/undo.hpp"

namespace mod {

UndoLog::UndoLog(std::size_t max_bytes) noexcept
    : max_bytes_(max_bytes) {}

std::size_t UndoLog::op_cost(const EditOp& op) noexcept {
    return sizeof(EditOp) + op.text.size();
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
    for (const auto& r : redo_) {
        total_bytes_ -= op_cost(r);
    }
    redo_.clear();

    total_bytes_ += op_cost(op);
    undo_.push_back(std::move(op));
    enforce_cap();
}

std::optional<EditOp> UndoLog::pop_undo() {
    if (undo_.empty()) {
        return std::nullopt;
    }
    EditOp op = std::move(undo_.back());
    undo_.pop_back();
    total_bytes_ -= op_cost(op);
    return op;
}

std::optional<EditOp> UndoLog::pop_redo() {
    if (redo_.empty()) {
        return std::nullopt;
    }
    EditOp op = std::move(redo_.back());
    redo_.pop_back();
    total_bytes_ -= op_cost(op);
    return op;
}

void UndoLog::push_redo(EditOp op) {
    total_bytes_ += op_cost(op);
    redo_.push_back(std::move(op));
    enforce_cap();
}

void UndoLog::push_undo_without_clearing_redo(EditOp op) {
    total_bytes_ += op_cost(op);
    undo_.push_back(std::move(op));
    enforce_cap();
}

void UndoLog::clear() noexcept {
    undo_.clear();
    redo_.clear();
    total_bytes_ = 0;
}

void UndoLog::restore(std::deque<EditOp> undo_ops, std::deque<EditOp> redo_ops) {
    clear();
    for (const auto& op : undo_ops) {
        total_bytes_ += op_cost(op);
    }
    for (const auto& op : redo_ops) {
        total_bytes_ += op_cost(op);
    }
    undo_ = std::move(undo_ops);
    redo_ = std::move(redo_ops);
    enforce_cap();
}

} // namespace mod
