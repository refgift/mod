#pragma once

#include "model/document.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>

namespace mod {

struct EditOp {
    bool is_insert = true; // true = text was inserted at `pos`, false = text was deleted at `pos`
    Position pos{};
    std::string text;
    Position cursor_before{};
    Position cursor_after{};
    std::uint64_t group_id = 0;
};

class UndoLog {
public:
    explicit UndoLog(std::size_t max_bytes = 32 * 1024 * 1024) noexcept;

    void record(EditOp op);
    [[nodiscard]] std::optional<EditOp> pop_undo();
    [[nodiscard]] std::optional<EditOp> pop_redo();
    void push_redo(EditOp op);
    void push_undo_without_clearing_redo(EditOp op);
    void clear() noexcept;

    [[nodiscard]] std::size_t undo_count() const noexcept { return undo_.size(); }
    [[nodiscard]] std::size_t redo_count() const noexcept { return redo_.size(); }
    [[nodiscard]] std::size_t total_bytes() const noexcept { return total_bytes_; }
    [[nodiscard]] const std::deque<EditOp>& undo_entries() const noexcept { return undo_; }
    [[nodiscard]] const std::deque<EditOp>& redo_entries() const noexcept { return redo_; }
    void restore(std::deque<EditOp> undo_ops, std::deque<EditOp> redo_ops);
    [[nodiscard]] std::optional<std::uint64_t> peek_undo_group() const noexcept {
        return undo_.empty() ? std::nullopt : std::optional<std::uint64_t>(undo_.back().group_id);
    }
    [[nodiscard]] std::optional<std::uint64_t> peek_redo_group() const noexcept {
        return redo_.empty() ? std::nullopt : std::optional<std::uint64_t>(redo_.back().group_id);
    }

private:
    static std::size_t op_cost(const EditOp& op) noexcept;
    void enforce_cap() noexcept;

    std::deque<EditOp> undo_;
    std::deque<EditOp> redo_;
    std::size_t total_bytes_ = 0;
    std::size_t max_bytes_;
};

} // namespace mod
