#pragma once

#include "model/document.hpp"
#include "model/undo.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace mod::safety {

struct Fingerprint {
    std::uint64_t hash_a = 0;
    std::uint64_t hash_b = 0;
    std::uint64_t byte_len = 0;
    bool operator==(const Fingerprint&) const = default;
};

[[nodiscard]] Fingerprint fingerprint_text(std::string_view text) noexcept;
[[nodiscard]] Fingerprint fingerprint_document(const Document& doc);

// Recovery file lives beside the edited file as ".<name>.mod.recovery" so it survives reboots.
[[nodiscard]] std::filesystem::path recovery_path_for(const std::filesystem::path& file);
[[nodiscard]] bool has_recovery_file(const std::filesystem::path& file) noexcept;
[[nodiscard]] std::expected<void, IoError> write_recovery_file(
    const Document& doc,
    const std::filesystem::path& file
);
void remove_recovery_file(const std::filesystem::path& file) noexcept;

// Persistent undo lives in a 0700 per-user directory ($TMPDIR/mod-<uid> or /tmp/mod-<uid>).
[[nodiscard]] std::filesystem::path default_undo_dir();
[[nodiscard]] std::filesystem::path undo_path_for(
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir = {}
);

[[nodiscard]] bool save_undo_history(
    const UndoLog& log,
    const Document& doc,
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir = {}
);

[[nodiscard]] bool load_undo_history(
    UndoLog& log,
    const Document& doc,
    const std::filesystem::path& file,
    const std::filesystem::path& undo_dir = {}
);

} // namespace mod::safety
