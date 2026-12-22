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

void UndoLog::discard_future() noexcept {
    for (const auto& op : future_) {
        total_bytes_ -= op_cost(op);
    }
    future_.clear();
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
    while (total_bytes_ > max_bytes_ && past_.size() > 1) {
        total_bytes_ -= op_cost(past_.front());
        past_.pop_front();
    }
    while (total_bytes_ > max_bytes_ && !future_.empty()) {
        total_bytes_ -= op_cost(future_.front());
        future_.pop_front();
    }
}

void UndoLog::record(EditOp op) {
    discard_future();
    add(past_, std::move(op));
    enforce_cap();
}

std::optional<EditOp> UndoLog::pop_undo() {
    return pop(past_);
}

std::optional<EditOp> UndoLog::pop_redo() {
    return pop(future_);
}

void UndoLog::push_redo(EditOp op) {
    add(future_, std::move(op));
    enforce_cap();
}

void UndoLog::repush_undo(EditOp op) {
    add(past_, std::move(op));
    enforce_cap();
}

void UndoLog::clear() noexcept {
    past_.clear();
    future_.clear();
    total_bytes_ = 0;
}

void UndoLog::restore(std::deque<EditOp> past, std::deque<EditOp> future) {
    clear();
    total_bytes_ = sum_cost(past) + sum_cost(future);
    past_ = std::move(past);
    future_ = std::move(future);
    enforce_cap();
}

std::size_t UndoLog::undo_count() const noexcept {
    return past_.size();
}

std::size_t UndoLog::redo_count() const noexcept {
    return future_.size();
}

std::size_t UndoLog::total_bytes() const noexcept {
    return total_bytes_;
}

const std::deque<EditOp>& UndoLog::undo_entries() const noexcept {
    return past_;
}

const std::deque<EditOp>& UndoLog::redo_entries() const noexcept {
    return future_;
}

std::optional<std::uint64_t> UndoLog::peek_undo_group() const noexcept {
    if (past_.empty()) {
        return std::nullopt;
    }
    return past_.back().group_id;
}

std::optional<std::uint64_t> UndoLog::peek_redo_group() const noexcept {
    if (future_.empty()) {
        return std::nullopt;
    }
    return future_.back().group_id;
}

} // namespace mod
