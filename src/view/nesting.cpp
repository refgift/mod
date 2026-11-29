#include "view/nesting.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace mod {

namespace {

std::string lowercase_ext(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext;
}

std::string lowercase_filename(const std::filesystem::path& path) {
    std::string name = path.filename().string();
    for (char& c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return name;
}

std::optional<DelimKind> open_delim_kind(char c) noexcept {
    switch (c) {
        case '(': return DelimKind::Paren;
        case '{': return DelimKind::Brace;
        case '[': return DelimKind::Bracket;
        default: return std::nullopt;
    }
}

std::optional<DelimKind> close_delim_kind(char c) noexcept {
    switch (c) {
        case ')': return DelimKind::Paren;
        case '}': return DelimKind::Brace;
        case ']': return DelimKind::Bracket;
        default: return std::nullopt;
    }
}

constexpr std::size_t kind_index(DelimKind k) noexcept {
    return static_cast<std::size_t>(k);
}

// Shared single-line lexer callback so highlighting and Ctrl+] matching use identical rules.
template <typename OnDelim>
void lex_line_delims(
    std::string_view line,
    SyntaxProfile profile,
    NestingState& state,
    OnDelim&& on_delim
) {
    const std::size_t n = line.size();
    std::size_t i = 0;
    bool in_single_quote = false;
    bool in_double_quote = state.in_multiline_string;
    state.in_multiline_string = false;

    while (i < n) {
        const char c = line[i];

        // Inside block comment
        if (state.block_comment_depth > 0) {
            if (profile == SyntaxProfile::CLike) {
                if (c == '*' && i + 1 < n && line[i + 1] == '/') {
                    state.block_comment_depth = 0;
                    i += 2;
                    continue;
                }
            } else if (profile == SyntaxProfile::Lisp) {
                if (c == '#' && i + 1 < n && line[i + 1] == '|') {
                    ++state.block_comment_depth;
                    i += 2;
                    continue;
                }
                if (c == '|' && i + 1 < n && line[i + 1] == '#') {
                    --state.block_comment_depth;
                    i += 2;
                    continue;
                }
            }
            ++i;
            continue;
        }

        // Inside double-quoted string
        if (in_double_quote) {
            if (c == '\\') {
                if (i + 1 < n) {
                    i += 2;
                    continue;
                }
                // Trailing backslash continues string on next line in C-like / Hash
                if (profile == SyntaxProfile::CLike || profile == SyntaxProfile::Hash) {
                    state.in_multiline_string = true;
                }
                ++i;
                continue;
            }
            if (c == '"') {
                in_double_quote = false;
            }
            ++i;
            continue;
        }

        // Inside single-quoted literal (never used in Lisp where ' is quote!)
        if (in_single_quote) {
            if (c == '\\' && i + 1 < n) {
                i += 2;
                continue;
            }
            if (c == '\'') {
                in_single_quote = false;
            }
            ++i;
            continue;
        }

        // Comments
        if (profile == SyntaxProfile::CLike) {
            if (c == '/' && i + 1 < n && line[i + 1] == '/') {
                break; // rest of line is comment
            }
            if (c == '/' && i + 1 < n && line[i + 1] == '*') {
                state.block_comment_depth = 1;
                i += 2;
                continue;
            }
        } else if (profile == SyntaxProfile::Lisp) {
            if (c == ';') {
                break; // rest of line is comment
            }
            if (c == '#' && i + 1 < n && line[i + 1] == '|') {
                state.block_comment_depth = 1;
                i += 2;
                continue;
            }
            // Common Lisp / Scheme character literal: #\( #\) #\{ etc.
            if (c == '#' && i + 2 < n && line[i + 1] == '\\') {
                i += 3;
                continue;
            }
            // Emacs Lisp / Scheme backslash escape on char literal ?\(
            if (c == '?' && i + 2 < n && line[i + 1] == '\\') {
                i += 3;
                continue;
            }
        } else if (profile == SyntaxProfile::Hash) {
            if (c == '#') {
                break;
            }
        }

        // Strings & char literals
        if (c == '"') {
            in_double_quote = true;
            ++i;
            continue;
        }
        if (c == '\'' && (profile == SyntaxProfile::CLike || profile == SyntaxProfile::Hash)) {
            in_single_quote = true;
            ++i;
            continue;
        }

        // Delimiters
        if (auto open_k = open_delim_kind(c)) {
            on_delim(i, *open_k, true);
            ++i;
            continue;
        }
        if (auto close_k = close_delim_kind(c)) {
            on_delim(i, *close_k, false);
            ++i;
            continue;
        }

        ++i;
    }

    // Lisp strings naturally span multiple lines without trailing backslashes.
    if (in_double_quote && profile == SyntaxProfile::Lisp) {
        state.in_multiline_string = true;
    }
}

} // namespace

Quality LineHighlights::at(std::size_t byte_col) const noexcept {
    const auto it = std::lower_bound(
        marks.begin(),
        marks.end(),
        byte_col,
        [](const std::pair<std::size_t, Quality>& entry, std::size_t col) {
            return entry.first < col;
        }
    );
    if (it != marks.end() && it->first == byte_col) {
        return it->second;
    }
    return Quality::Normal;
}

SyntaxProfile detect_profile(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return SyntaxProfile::Generic;
    }
    const std::string ext = lowercase_ext(path);
    if (ext == ".lisp" || ext == ".lsp" || ext == ".cl" || ext == ".el" ||
        ext == ".scm" || ext == ".ss" || ext == ".rkt" || ext == ".clj" ||
        ext == ".cljs" || ext == ".cljc" || ext == ".edn" || ext == ".fnl") {
        return SyntaxProfile::Lisp;
    }
    if (ext == ".c" || ext == ".h" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" ||
        ext == ".hpp" || ext == ".hh" || ext == ".hxx" || ext == ".js" || ext == ".jsx" ||
        ext == ".ts" || ext == ".tsx" || ext == ".rs" || ext == ".go" || ext == ".java" ||
        ext == ".cs" || ext == ".swift" || ext == ".kt" || ext == ".css" || ext == ".json" ||
        ext == ".l" || ext == ".lex" || ext == ".y") {
        return SyntaxProfile::CLike;
    }
    const std::string fname = lowercase_filename(path);
    if (ext == ".py" || ext == ".sh" || ext == ".bash" || ext == ".zsh" ||
        ext == ".rb" || ext == ".pl" || ext == ".toml" || ext == ".yaml" ||
        ext == ".yml" || ext == ".conf" || fname == "makefile" || fname == "gnumakefile") {
        return SyntaxProfile::Hash;
    }
    return SyntaxProfile::Generic;
}

bool default_colorize_for_path(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return false;
    }
    const std::string ext = lowercase_ext(path);
    if (ext == ".txt" || ext == ".text" || ext == ".md" || ext == ".markdown" ||
        ext == ".rst" || ext == ".log") {
        return false;
    }
    return detect_profile(path) != SyntaxProfile::Generic;
}

Quality quality_for_depth(std::uint32_t depth) noexcept {
    if (depth == 0) {
        return Quality::Mismatch;
    }
    switch ((depth - 1) % 6) {
        case 0: return Quality::Nest1;
        case 1: return Quality::Nest2;
        case 2: return Quality::Nest3;
        case 3: return Quality::Nest4;
        case 4: return Quality::Nest5;
        default: return Quality::Nest6;
    }
}

LineHighlights scan_line(std::string_view line, SyntaxProfile profile, NestingState& state) {
    LineHighlights out;
    lex_line_delims(line, profile, state, [&](std::size_t col, DelimKind kind, bool is_open) {
        if (is_open) {
            const std::uint32_t depth = ++state.depths[kind_index(kind)];
            state.stack.push_back(OpenDelim{kind, depth});
            out.marks.emplace_back(col, quality_for_depth(depth));
            return;
        }

        // Closing delimiter: validate against the active delimiter stack.
        if (!state.stack.empty() && state.stack.back().kind == kind) {
            const OpenDelim matched = state.stack.back();
            state.stack.pop_back();
            if (state.depths[kind_index(kind)] > 0) {
                --state.depths[kind_index(kind)];
            }
            out.marks.emplace_back(col, quality_for_depth(matched.kind_depth));
            return;
        }

        // Mismatch! Highlight in error color. If a matching opener exists lower on the
        // stack (e.g. an unclosed '(' inside '{ ... }'), unwind to recover cleanly.
        out.marks.emplace_back(col, Quality::Mismatch);
        for (std::size_t idx = state.stack.size(); idx > 0; --idx) {
            if (state.stack[idx - 1].kind == kind) {
                while (state.stack.size() >= idx) {
                    const DelimKind popped = state.stack.back().kind;
                    state.stack.pop_back();
                    if (state.depths[kind_index(popped)] > 0) {
                        --state.depths[kind_index(popped)];
                    }
                }
                break;
            }
        }
    });
    return out;
}

std::optional<Position> find_matching_delim(
    const Document& doc,
    Position cursor,
    SyntaxProfile profile
) {
    if (doc.line_count() == 0) {
        return std::nullopt;
    }
    cursor = doc.clamp(cursor);
    const std::string cur_line = doc.line_text(cursor.line);

    // Check char at cursor; if cursor is at EOL or non-delim, also check char just before cursor.
    std::optional<Position> probe;
    if (cursor.col < cur_line.size() &&
        (open_delim_kind(cur_line[cursor.col]) || close_delim_kind(cur_line[cursor.col]))) {
        probe = cursor;
    } else if (cursor.col > 0 &&
               (open_delim_kind(cur_line[cursor.col - 1]) || close_delim_kind(cur_line[cursor.col - 1]))) {
        probe = Position{cursor.line, cursor.col - 1};
    }
    if (!probe) {
        return std::nullopt;
    }

    struct StackEntry {
        DelimKind kind;
        Position pos;
    };

    NestingState lex_state;
    std::vector<StackEntry> stack;
    std::optional<Position> found;

    for (std::size_t ln = 0; ln < doc.line_count() && !found; ++ln) {
        const std::string text = doc.line_text(ln);
        lex_line_delims(text, profile, lex_state, [&](std::size_t col, DelimKind kind, bool is_open) {
            if (found) {
                return;
            }
            const Position pos{ln, col};
            if (is_open) {
                stack.push_back(StackEntry{kind, pos});
                return;
            }
            if (!stack.empty() && stack.back().kind == kind) {
                const Position opener = stack.back().pos;
                stack.pop_back();
                if (opener == *probe) {
                    found = pos;
                } else if (pos == *probe) {
                    found = opener;
                }
            }
        });
    }

    return found;
}

void NestingCache::invalidate_from(std::size_t line) noexcept {
    if (line < valid_count_) {
        valid_count_ = line;
    }
}

void NestingCache::clear() noexcept {
    end_states_.clear();
    valid_count_ = 0;
}

void NestingCache::ensure_start_state(const Document& doc, std::size_t line, SyntaxProfile profile) {
    if (cached_profile_ != profile) {
        clear();
        cached_profile_ = profile;
    }
    const std::size_t total = doc.line_count();
    if (end_states_.size() != total) {
        end_states_.resize(total);
        if (valid_count_ > total) {
            valid_count_ = total;
        }
    }
    if (line <= valid_count_) {
        return;
    }

    NestingState running = (valid_count_ > 0) ? end_states_[valid_count_ - 1] : NestingState{};
    for (std::size_t ln = valid_count_; ln < line && ln < total; ++ln) {
        (void)scan_line(doc.line_text(ln), profile, running);
        end_states_[ln] = running;
    }
    valid_count_ = std::min(line, total);
}

LineHighlights NestingCache::highlight_line(
    const Document& doc,
    std::size_t line,
    SyntaxProfile profile
) {
    if (line >= doc.line_count()) {
        return {};
    }
    ensure_start_state(doc, line, profile);
    NestingState state = (line > 0) ? end_states_[line - 1] : NestingState{};
    LineHighlights hl = scan_line(doc.line_text(line), profile, state);

    if (line == valid_count_) {
        end_states_[line] = std::move(state);
        ++valid_count_;
    }
    return hl;
}

} // namespace mod
