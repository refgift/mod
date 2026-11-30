#include "controller/search.hpp"

#include "util/utf8.hpp"

#include <algorithm>
#include <charconv>

namespace mod {

PosixRegex::PosixRegex(regex_t re) noexcept : re_(re), valid_(true) {}

PosixRegex::~PosixRegex() {
    if (valid_) {
        ::regfree(&re_);
    }
}

PosixRegex::PosixRegex(PosixRegex&& other) noexcept
    : re_(other.re_), valid_(other.valid_) {
    other.valid_ = false;
}

PosixRegex& PosixRegex::operator=(PosixRegex&& other) noexcept {
    if (this != &other) {
        if (valid_) {
            ::regfree(&re_);
        }
        re_ = other.re_;
        valid_ = other.valid_;
        other.valid_ = false;
    }
    return *this;
}

std::expected<PosixRegex, std::string> PosixRegex::compile(std::string_view pattern) {
    std::string zpat(pattern);
    regex_t compiled{};
    const int rc = ::regcomp(&compiled, zpat.c_str(), REG_EXTENDED);
    if (rc != 0) {
        char buf[256];
        ::regerror(rc, &compiled, buf, sizeof(buf));
        return std::unexpected(std::string(buf));
    }
    return PosixRegex(compiled);
}

std::optional<std::pair<std::size_t, std::size_t>>
PosixRegex::search(const std::string& line, std::size_t from_col) const noexcept {
    if (!valid_ || from_col > line.size()) {
        return std::nullopt;
    }
    regmatch_t m{};
    const int flags = (from_col > 0) ? REG_NOTBOL : 0;
    if (::regexec(&re_, line.c_str() + from_col, 1, &m, flags) == 0 && m.rm_so >= 0) {
        const std::size_t s = from_col + static_cast<std::size_t>(m.rm_so);
        const std::size_t e = from_col + static_cast<std::size_t>(m.rm_eo);
        return std::pair{s, e};
    }
    return std::nullopt;
}

SearchOutcome find_next_match(
    const Document& doc,
    Position cursor,
    std::string_view pattern,
    bool from_next_char
) {
    if (pattern.empty()) {
        return {};
    }
    auto re = PosixRegex::compile(pattern);
    if (!re) {
        return SearchOutcome{.match = std::nullopt, .wrapped = false, .error = "Invalid regex: " + re.error()};
    }

    const std::size_t total = doc.line_count();
    const std::size_t start_line = cursor.line;
    std::size_t start_col = cursor.col;
    if (from_next_char) {
        const std::string cur = doc.line_text(start_line);
        if (start_col < cur.size()) {
            start_col += std::max<std::size_t>(1, utf8::char_len(cur, start_col));
        } else {
            start_col = cur.size() + 1;
        }
    }

    const auto probe = [&](std::size_t ln, std::size_t col) -> std::optional<MatchSpan> {
        const std::string text = doc.line_text(ln);
        if (auto hit = re->search(text, col)) {
            return MatchSpan{ln, hit->first, hit->second};
        }
        return std::nullopt;
    };

    if (auto hit = probe(start_line, start_col)) {
        return SearchOutcome{.match = hit, .wrapped = false, .error = {}};
    }
    for (std::size_t ln = start_line + 1; ln < total; ++ln) {
        if (auto hit = probe(ln, 0)) {
            return SearchOutcome{.match = hit, .wrapped = false, .error = {}};
        }
    }
    for (std::size_t ln = 0; ln <= start_line; ++ln) {
        if (auto hit = probe(ln, 0)) {
            return SearchOutcome{.match = hit, .wrapped = true, .error = {}};
        }
    }
    return {};
}

LineReplaceResult replace_in_line(
    const std::string& line,
    const PosixRegex& re,
    std::string_view replacement
) {
    LineReplaceResult res;
    std::size_t pos = 0;
    while (pos <= line.size()) {
        auto hit = re.search(line, pos);
        if (!hit) {
            break;
        }
        const auto [s, e] = *hit;
        res.text.append(line.data() + pos, s - pos);
        res.text.append(replacement);
        ++res.count;
        if (e > s) {
            pos = e;
        } else if (s < line.size()) {
            const std::size_t step = std::max<std::size_t>(1, utf8::char_len(line, s));
            res.text.append(line.data() + s, step);
            pos = s + step;
        } else {
            pos = line.size() + 1;
            break;
        }
    }
    if (res.count > 0 && pos < line.size()) {
        res.text.append(line.data() + pos, line.size() - pos);
    }
    return res;
}

std::expected<GotoTarget, std::string> parse_goto_spec(std::string_view spec) {
    if (spec.empty()) {
        return std::unexpected(std::string("Empty line specification"));
    }
    std::size_t line_num = 0;
    std::size_t col_num = 1;

    const std::size_t colon = spec.find(':');
    const std::string_view line_part = (colon == std::string_view::npos) ? spec : spec.substr(0, colon);
    auto [p1, ec1] = std::from_chars(line_part.data(), line_part.data() + line_part.size(), line_num);
    if (ec1 != std::errc{} || p1 != line_part.data() + line_part.size() || line_num == 0) {
        return std::unexpected(std::string("Invalid line number"));
    }

    if (colon != std::string_view::npos) {
        const std::string_view col_part = spec.substr(colon + 1);
        if (!col_part.empty()) {
            auto [p2, ec2] = std::from_chars(col_part.data(), col_part.data() + col_part.size(), col_num);
            if (ec2 != std::errc{} || p2 != col_part.data() + col_part.size() || col_num == 0) {
                return std::unexpected(std::string("Invalid column number"));
            }
        }
    }

    return GotoTarget{line_num, col_num};
}

} // namespace mod
