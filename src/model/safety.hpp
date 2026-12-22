#pragma once

#include "model/document.hpp"
#include "model/undo.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string_view>

namespace mod::safety {

using Path = std::filesystem::path;

struct Fingerprint {
    std::uint64_t hash_a = 0;
    std::uint64_t hash_b = 0;
    std::uint64_t byte_len = 0;
    bool operator==(const Fingerprint&) const = default;
};

// Target file + optional history store root (empty => default_undo_dir).
struct HistoryKey {
    const Document& doc;
    Path file;
    Path store{};
};

[[nodiscard]] Fingerprint fingerprint_text(std::string_view text) noexcept;
[[nodiscard]] Fingerprint fingerprint_document(const Document& doc);

// Sibling recovery: ".<name>.mod.recovery" next to the edited path.
[[nodiscard]] Path recovery_path_for(const Path& file);
[[nodiscard]] bool has_recovery_file(const Path& file) noexcept;
[[nodiscard]] std::expected<void, IoError> write_recovery_file(const Document& doc, const Path& file);
void remove_recovery_file(const Path& file) noexcept;

// Per-user 0700 history root ($TMPDIR/mod-<uid> or /tmp/mod-<uid>).
[[nodiscard]] Path default_undo_dir();
[[nodiscard]] Path undo_path_for(const Path& file, const Path& store = {});

[[nodiscard]] bool save_undo_history(const UndoLog& log, const HistoryKey& key);
[[nodiscard]] bool load_undo_history(UndoLog& log, const HistoryKey& key);

} // namespace mod::safety
