#pragma once

#include "model/gap_buffer.hpp"

#include <compare>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace mod {

struct Position {
    std::size_t line = 0;
    std::size_t col = 0; // byte offset within line
    auto operator<=>(const Position&) const = default;
};

enum class IoErrorKind {
    NotFound,
    NotRegularFile,
    Unreadable,
    TooLarge,
    BinaryFile,
    OverMemoryLimit,
    WriteFailed,
};

struct IoError {
    IoErrorKind kind;
    std::string message;
};

struct LoadLimits {
    std::size_t max_file_bytes = 10 * 1024 * 1024;
    std::size_t max_memory_bytes = 50 * 1024 * 1024;
};

class Document {
public:
    Document();

    [[nodiscard]] static std::expected<Document, IoError>
    load_file(const std::filesystem::path& path, LoadLimits limits = {});

    [[nodiscard]] std::expected<void, IoError>
    save_file(const std::filesystem::path& path) const;

    [[nodiscard]] std::size_t line_count() const noexcept;
    [[nodiscard]] std::size_t line_length(std::size_t line) const noexcept;
    [[nodiscard]] std::string line_text(std::size_t line) const;
    [[nodiscard]] std::string range_text(Position a, Position b) const;
    [[nodiscard]] std::string all_text() const;
    [[nodiscard]] Position clamp(Position pos) const noexcept;

    Position insert_text(Position pos, std::string_view text);
    std::string erase_range(Position a, Position b);

private:
    std::vector<GapBuffer> lines_;
};

} // namespace mod
