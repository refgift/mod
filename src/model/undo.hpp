#pragma once

#include "model/document.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>

namespace mod {

enum class EditKind : std::uint8_t {
    Insert,
    Delete,
};

struct EditOp {
    EditKind kind = EditKind::Insert;
    Position pos{};
    std::string text;
    Position cursor_before{};
    Position cursor_after{};
    std::uint64_t group_id = 0;

    // End position of `text` laid out from `pos` (byte cols; newline advances line).
    [[nodiscard]] Position text_end() const noexcept;
};

class UndoLog {
public:
    explicit UndoLog(std::size_t max_bytes = 32 * 1024 * 1024) noexcept;

    void record(EditOp op);
    [[nodiscard]] std::optional<EditOp> pop_undo();
    [[nodiscard]] std::optional<EditOp> pop_redo();
    void push_redo(EditOp op);
    void repush_undo(EditOp op);
    void clear() noexcept;
    void restore(std::deque<EditOp> undo_ops, std::deque<EditOp> redo_ops);

    [[nodiscard]] std::size_t undo_count() const noexcept;
    [[nodiscard]] std::size_t redo_count() const noexcept;
    [[nodiscard]] std::size_t total_bytes() const noexcept;
    [[nodiscard]] const std::deque<EditOp>& undo_entries() const noexcept;
    [[nodiscard]] const std::deque<EditOp>& redo_entries() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> peek_undo_group() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> peek_redo_group() const noexcept;

private:
    static std::size_t op_cost(const EditOp& op) noexcept;
    static std::size_t sum_cost(const std::deque<EditOp>& ops) noexcept;
    void enforce_cap() noexcept;
    void discard_redo() noexcept;
    void add(std::deque<EditOp>& side, EditOp op);
    [[nodiscard]] std::optional<EditOp> pop(std::deque<EditOp>& side);

    std::deque<EditOp> undo_;
    std::deque<EditOp> redo_;
    std::size_t total_bytes_ = 0;
    std::size_t max_bytes_ = 0;
};

} // namespace mod
