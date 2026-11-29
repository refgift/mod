#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace mod::clipboard {

// Runs an external shell command (e.g. "wl-copy") and pipes `text` to its stdin.
// Redirects child stdout/stderr to /dev/null so it never corrupts the terminal.
[[nodiscard]] bool run_copy_command(std::string_view cmd, std::string_view text) noexcept;

// Runs an external shell command (e.g. "wl-paste --no-newline") and captures stdout.
// Normalizes CRLF/CR to LF and strips NUL bytes. Returns nullopt on failure or empty output.
[[nodiscard]] std::optional<std::string> run_paste_command(std::string_view cmd);

} // namespace mod::clipboard
