#pragma once

#include "model/document.hpp"
#include "view/view.hpp"

#include <cstddef>
#include <expected>
#include <optional>
#include <regex.h>
#include <string>
#include <string_view>
#include <utility>

namespace mod {

// RAII wrapper around POSIX extended regular expressions (`regex_t`).
class PosixRegex {
public:
    [[nodiscard]] static std::expected<PosixRegex, std::string> compile(std::string_view pattern);
    ~PosixRegex();

    PosixRegex(const PosixRegex&) = delete;
    PosixRegex& operator=(const PosixRegex&) = delete;
    PosixRegex(PosixRegex&& other) noexcept;
    PosixRegex& operator=(PosixRegex&& other) noexcept;

    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>>
    search(const std::string& line, std::size_t from_col) const noexcept;

private:
    explicit PosixRegex(regex_t re) noexcept;
    regex_t re_{};
    bool valid_ = false;
};

struct SearchOutcome {
    std::optional<MatchSpan> match;
    bool wrapped = false;
    std::string error;
};

struct LineReplaceResult {
    std::string text;
    std::size_t count = 0;
};

struct GotoTarget {
    std::size_t line = 1;
    std::size_t col = 1;
};

[[nodiscard]] SearchOutcome find_next_match(
    const Document& doc,
    Position cursor,
    std::string_view pattern,
    bool from_next_char
);

[[nodiscard]] LineReplaceResult replace_in_line(
    const std::string& line,
    const PosixRegex& re,
    std::string_view replacement
);

[[nodiscard]] std::expected<GotoTarget, std::string> parse_goto_spec(std::string_view spec);

} // namespace mod
