#include "controller/editor_ops.hpp"

#include "controller/search.hpp"
#include "util/utf8.hpp"

#include <algorithm>

namespace mod {

namespace {

std::string leading_whitespace(std::string_view line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    return std::string(line.substr(0, i));
}

std::string_view comment_prefix_for(SyntaxProfile profile) noexcept {
    switch (profile) {
        case SyntaxProfile::CLike: return "//";
        case SyntaxProfile::Lisp:  return ";";
        case SyntaxProfile::Hash:
        case SyntaxProfile::Generic:
        default:                   return "#";
    }
}

bool range_all_commented(
    const Document& doc,
    std::size_t first_line,
    std::size_t last_line,
    std::string_view token
) {
    bool has_non_empty = false;
    for (std::size_t ln = first_line; ln <= last_line; ++ln) {
        const std::string text = doc.line_text(ln);
        const std::size_t indent_len = leading_whitespace(text).size();
        if (indent_len == text.size()) {
            continue;
        }
        has_non_empty = true;
        if (!std::string_view(text).substr(indent_len).starts_with(token)) {
            return false;
        }
    }
    return has_non_empty;
}

} // namespace

void EditorOps::do_enter_indent(Editor& ed) {
    const std::uint64_t gid = next_gid(ed);
    erase_selection_if_active(ed, gid);
    const std::string line = ed.doc_.line_text(ed.cursor_.line);
    const std::string_view prefix = std::string_view(line).substr(0, ed.cursor_.col);
    std::string indent = leading_whitespace(prefix);

    std::size_t scan = prefix.size();
    while (scan > 0 && (prefix[scan - 1] == ' ' || prefix[scan - 1] == '\t')) {
        --scan;
    }
    if (scan > 0 && (prefix[scan - 1] == '{' || prefix[scan - 1] == '(' || prefix[scan - 1] == '[')) {
        if (ed.config_.spaces_for_tab) {
            indent.append(static_cast<std::size_t>(ed.view_.tab_width), ' ');
        } else {
            indent.push_back('\t');
        }
    }

    std::string inserted;
    inserted.reserve(1 + indent.size());
    inserted.push_back('\n');
    inserted.append(indent);

    const Position before = ed.cursor_;
    const Position after = ed.doc_.insert_text(ed.cursor_, inserted);
    ed.nesting_cache_.invalidate_from(before.line);
    ed.cursor_ = after;
    record_insert(ed, before, std::move(inserted), before, after, gid);
    ed.active_match_.reset();
    ed.view_.preferred_vcol = -1;
}

void EditorOps::do_tab(Editor& ed) {
    if (ed.config_.spaces_for_tab) {
        const int vcol = utf8::visual_column(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col, ed.view_.tab_width);
        const int spaces = ed.view_.tab_width - (vcol % ed.view_.tab_width);
        insert_at_cursor(ed, std::string(static_cast<std::size_t>(spaces), ' '));
    } else {
        insert_at_cursor(ed, "\t");
    }
}

void EditorOps::do_unindent(Editor& ed) {
    const std::string line = ed.doc_.line_text(ed.cursor_.line);
    std::size_t remove_count = 0;
    if (!line.empty() && line[0] == '\t') {
        remove_count = 1;
    } else {
        while (remove_count < static_cast<std::size_t>(ed.view_.tab_width) &&
               remove_count < line.size() && line[remove_count] == ' ') {
            ++remove_count;
        }
    }
    if (remove_count == 0) {
        return;
    }
    const Position before = ed.cursor_;
    std::string removed = ed.doc_.erase_range({ed.cursor_.line, 0}, {ed.cursor_.line, remove_count});
    ed.nesting_cache_.invalidate_from(ed.cursor_.line);
    ed.cursor_.col = (ed.cursor_.col > remove_count) ? (ed.cursor_.col - remove_count) : 0;
    ed.selection_anchor_.reset();
    record_delete(ed, {ed.cursor_.line, 0}, std::move(removed), before, ed.cursor_, next_gid(ed));
    ed.view_.preferred_vcol = -1;
}

void EditorOps::do_toggle_comment(Editor& ed) {
    const std::string_view token = comment_prefix_for(ed.syntax_profile_);
    std::size_t first_line = ed.cursor_.line;
    std::size_t last_line = ed.cursor_.line;
    if (ed.selection_anchor_ && *ed.selection_anchor_ != ed.cursor_) {
        const Position a = std::min(*ed.selection_anchor_, ed.cursor_);
        const Position b = std::max(*ed.selection_anchor_, ed.cursor_);
        first_line = a.line;
        last_line = (b.col == 0 && b.line > a.line) ? (b.line - 1) : b.line;
    }

    const bool uncomment = range_all_commented(ed.doc_, first_line, last_line, token);
    const std::uint64_t gid = next_gid(ed);
    const Position orig_cursor = ed.cursor_;
    std::string insert_prefix(token);
    insert_prefix.push_back(' ');

    for (std::size_t ln = first_line; ln <= last_line; ++ln) {
        const std::string text = ed.doc_.line_text(ln);
        const std::size_t indent_len = leading_whitespace(text).size();
        if (uncomment) {
            const std::string_view rest = std::string_view(text).substr(indent_len);
            if (!rest.starts_with(token)) {
                continue;
            }
            std::size_t rem = token.size() + ((rest.size() > token.size() && rest[token.size()] == ' ') ? 1u : 0u);
            const Position pos{ln, indent_len};
            std::string removed = ed.doc_.erase_range(pos, {ln, indent_len + rem});
            if (ln == ed.cursor_.line && ed.cursor_.col > indent_len) {
                ed.cursor_.col = (ed.cursor_.col > indent_len + rem) ? (ed.cursor_.col - rem) : indent_len;
            }
            record_delete(ed, pos, std::move(removed), orig_cursor, ed.cursor_, gid);
        } else if (indent_len < text.size() || first_line == last_line) {
            const Position pos{ln, indent_len};
            const Position after = ed.doc_.insert_text(pos, insert_prefix);
            if (ln == ed.cursor_.line && ed.cursor_.col >= indent_len) {
                ed.cursor_.col += insert_prefix.size();
            }
            record_insert(ed, pos, insert_prefix, orig_cursor, after, gid);
        }
    }
    ed.nesting_cache_.invalidate_from(first_line);
    ed.selection_anchor_.reset();
    ed.active_match_.reset();
    ed.view_.preferred_vcol = -1;
}

void EditorOps::run_search(Editor& ed, std::string_view pattern, bool from_next_char) {
    const SearchOutcome outcome = find_next_match(ed.doc_, ed.cursor_, pattern, from_next_char);
    if (!outcome.error.empty()) {
        ed.active_match_.reset();
        ed.status_message_ = outcome.error;
        return;
    }
    if (!outcome.match) {
        ed.active_match_.reset();
        ed.status_message_ = "Not found: " + std::string(pattern);
        return;
    }
    const std::string matched_line = ed.doc_.line_text(outcome.match->line);
    ed.cursor_ = {outcome.match->line, utf8::snap_to_boundary(matched_line, outcome.match->start_col)};
    ed.selection_anchor_.reset();
    ed.active_match_ = outcome.match;
    ed.view_.preferred_vcol = -1;
    if (outcome.wrapped) {
        ed.status_message_ = "Wrapped search";
    }
}

void EditorOps::run_replace_all(Editor& ed, std::string_view pattern, std::string_view replacement) {
    if (pattern.empty()) {
        return;
    }
    auto re = PosixRegex::compile(pattern);
    if (!re) {
        ed.status_message_ = "Invalid regex: " + re.error();
        return;
    }
    const std::uint64_t gid = next_gid(ed);
    const Position orig_cursor = ed.cursor_;
    std::size_t total_replaced = 0;
    std::size_t first_dirty = ed.doc_.line_count();

    for (std::size_t ln = 0; ln < ed.doc_.line_count(); ++ln) {
        const std::string old_line = ed.doc_.line_text(ln);
        LineReplaceResult line_res = replace_in_line(old_line, *re, replacement);
        if (line_res.count == 0) {
            continue;
        }
        total_replaced += line_res.count;
        first_dirty = std::min(first_dirty, ln);
        if (!old_line.empty()) {
            std::string removed = ed.doc_.erase_range({ln, 0}, {ln, old_line.size()});
            record_delete(ed, {ln, 0}, std::move(removed), orig_cursor, {ln, 0}, gid);
        }
        if (!line_res.text.empty()) {
            const Position after = ed.doc_.insert_text({ln, 0}, line_res.text);
            record_insert(ed, {ln, 0}, std::move(line_res.text), orig_cursor, after, gid);
        }
    }

    if (total_replaced == 0) {
        ed.status_message_ = "No matches for: " + std::string(pattern);
        return;
    }
    ed.nesting_cache_.invalidate_from(first_dirty);
    ed.selection_anchor_.reset();
    ed.active_match_.reset();
    ed.cursor_ = ed.doc_.clamp(orig_cursor);
    ed.cursor_.col = utf8::snap_to_boundary(ed.doc_.line_text(ed.cursor_.line), ed.cursor_.col);
    ed.view_.preferred_vcol = -1;
    ed.status_message_ = "Replaced " + std::to_string(total_replaced) +
                         (total_replaced == 1 ? " occurrence" : " occurrences");
}

} // namespace mod
