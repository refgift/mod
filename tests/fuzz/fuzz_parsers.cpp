#include "fuzz_harness.hpp"

#include "config/config.hpp"
#include "controller/search.hpp"
#include "model/document.hpp"
#include "model/safety.hpp"
#include "model/undo.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::size_t expected_op_cost(const mod::EditOp& op) noexcept {
    return sizeof(mod::EditOp) + op.text.size();
}

std::size_t compute_total_bytes(const mod::UndoLog& log) noexcept {
    std::size_t total = 0;
    for (const auto& op : log.undo_entries()) {
        total += expected_op_cost(op);
    }
    for (const auto& op : log.redo_entries()) {
        total += expected_op_cost(op);
    }
    return total;
}

mod::EditOp make_random_op(mod::fuzz::Rng& rng, std::uint64_t gid) {
    return mod::EditOp{
        .kind = rng.chance(1, 2) ? mod::EditKind::Insert : mod::EditKind::Delete,
        .pos = {rng.range(0, 50), rng.range(0, 100)},
        .text = rng.utf8_text(32, true),
        .cursor_before = {rng.range(0, 50), rng.range(0, 100)},
        .cursor_after = {rng.range(0, 50), rng.range(0, 100)},
        .group_id = gid,
    };
}

bool ops_equal(const std::deque<mod::EditOp>& a, const std::deque<mod::EditOp>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].kind != b[i].kind ||
            a[i].pos != b[i].pos ||
            a[i].text != b[i].text ||
            a[i].cursor_before != b[i].cursor_before ||
            a[i].cursor_after != b[i].cursor_after ||
            a[i].group_id != b[i].group_id) {
            return false;
        }
    }
    return true;
}

std::string random_regex_pattern(mod::fuzz::Rng& rng) {
    static constexpr std::array<std::string_view, 18> kInteresting = {
        "", "^", "$", ".*", ".+", "a*", "[0-9]+", "[a-z]*",
        "(", ")", "[", "[a-", "foo|bar", "^.*$", "\\(", "a{1,3}", "a{5,1}", "[^\\n]+"
    };
    if (rng.chance(1, 2)) {
        return std::string(kInteresting[rng.range(0, kInteresting.size() - 1)]);
    }
    static constexpr std::string_view kAlphabet = "abc012()[]{}^$.*+?|\\";
    const std::size_t len = rng.range(0, 16);
    std::string out;
    out.reserve(len);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kAlphabet[rng.range(0, kAlphabet.size() - 1)]);
    }
    return out;
}

} // namespace

MOD_FUZZ(search, "Regex search/replace zero-width termination and goto spec parser") {
    auto& rng = ctx.rng;
    mod::Document doc;
    (void)doc.insert_text({0, 0}, rng.utf8_text(160, true));

    const std::size_t trials = std::max<std::size_t>(1, ctx.steps / 4);
    for (std::size_t i = 0; i < trials; ++i) {
        const std::string pat = random_regex_pattern(rng);
        const std::size_t ln = rng.range(0, doc.line_count() - 1);
        const std::size_t col = rng.range(0, doc.line_length(ln));
        const bool from_next = rng.chance(1, 2);

        const mod::SearchOutcome out = mod::find_next_match(doc, {ln, col}, pat, from_next);
        if (out.match) {
            FUZZ_CHECK(out.error.empty(), "match returned alongside error");
            FUZZ_CHECK(out.match->line < doc.line_count(), "match line out of bounds");
            const std::size_t len = doc.line_length(out.match->line);
            FUZZ_CHECK(out.match->start_col <= out.match->end_col, "match start_col > end_col");
            FUZZ_CHECK(out.match->end_col <= len, "match end_col > line length");
        }

        // Replace in a single line (must terminate even for zero-width patterns like ^, $, .*, a*)
        if (auto re = mod::PosixRegex::compile(pat)) {
            const std::string line = doc.line_text(ln);
            const std::string repl = rng.utf8_text(8, false);
            const mod::LineReplaceResult rep = mod::replace_in_line(line, *re, repl);
            if (rep.count == 0) {
                FUZZ_CHECK(rep.text.empty(), "replace_in_line produced text with count == 0");
            }
        }

        // Goto spec parser
        std::string spec;
        const std::size_t kind = rng.range(0, 4);
        if (kind == 0) {
            spec = std::to_string(rng.range(0, 10000));
        } else if (kind == 1) {
            spec = std::to_string(rng.range(0, 10000)) + ":" + std::to_string(rng.range(0, 10000));
        } else if (kind == 2) {
            spec = std::to_string(rng.range(1, 50)) + ":";
        } else if (kind == 3) {
            spec = "99999999999999999999999999:99999999999999999999999999";
        } else {
            spec = rng.raw_bytes(24);
        }
        auto parsed = mod::parse_goto_spec(spec);
        if (parsed) {
            FUZZ_CHECK(parsed->line >= 1, "goto line < 1");
            FUZZ_CHECK(parsed->col >= 1, "goto col < 1");
        }

        ++ctx.ops;
    }
}

MOD_FUZZ(config, "Config::parse and parse_color_value resilience on arbitrary input") {
    auto& rng = ctx.rng;

    static constexpr std::array<std::string_view, 22> kKeys = {
        "tab_width", "spaces_for_tab", "show_line_numbers", "colorize",
        "word_wrap", "show_version", "persistent_undo", "autosave_edits",
        "autosave_seconds", "undo_dir", "system_clipboard", "clipboard_copy",
        "clipboard_paste", "nest1_fg", "nest2_fg", "nest6_fg",
        "mismatch_fg", "mismatch_bg", "status_bar_fg", "status_bar_bg",
        "unknown_key", ""
    };
    static constexpr std::array<std::string_view, 18> kVals = {
        "0", "1", "-1", "auto", "true", "false", "yes", "no", "999999999999",
        "-999999999999", "LIGHT_BLUE", "BRIGHT_RED", "DEFAULT", "255", "256",
        "-5", "", "   # comment"
    };

    std::string text;
    const std::size_t lines = rng.range(0, 32);
    for (std::size_t i = 0; i < lines; ++i) {
        if (rng.chance(1, 3)) {
            text.append(rng.raw_bytes(48));
        } else {
            text.append(kKeys[rng.range(0, kKeys.size() - 1)]);
            if (rng.chance(4, 5)) {
                text.push_back('=');
                text.append(kVals[rng.range(0, kVals.size() - 1)]);
            }
            if (rng.chance(1, 3)) {
                text.append(" # trailing");
            }
        }
        text.push_back(rng.chance(1, 4) ? '\r' : '\n');
        if (rng.chance(1, 2)) {
            text.push_back('\n');
        }
    }

    const mod::Config cfg = mod::Config::parse(text);
    FUZZ_CHECK(cfg.tab_width >= 1 && cfg.tab_width <= 32, "tab_width out of safe range");
    FUZZ_CHECK(cfg.autosave_edits >= 0, "autosave_edits negative");
    FUZZ_CHECK(cfg.autosave_seconds >= 0, "autosave_seconds negative");

    for (std::size_t q = 0; q < static_cast<std::size_t>(mod::Quality::Count); ++q) {
        const auto qual = static_cast<mod::Quality>(q);
        const mod::ColorSpec& cs = cfg.palette.for_quality(qual);
        FUZZ_CHECK(cs.fg >= -1 && cs.fg <= 255, "palette fg out of [-1, 255]");
        FUZZ_CHECK(cs.bg >= -1 && cs.bg <= 255, "palette bg out of [-1, 255]");
        const std::string sgr = cfg.palette.sgr(qual);
        FUZZ_CHECK(sgr.starts_with("\x1b["), "palette sgr missing CSI prefix");
        FUZZ_CHECK(sgr.ends_with("m"), "palette sgr missing 'm' terminator");
    }

    // Direct parse_color_value fuzzing
    for (int i = 0; i < 16; ++i) {
        const std::string tok = rng.chance(1, 2)
            ? std::string(kVals[rng.range(0, kVals.size() - 1)])
            : rng.raw_bytes(16);
        const auto c = mod::parse_color_value(tok);
        if (c) {
            FUZZ_CHECK(*c >= -1 && *c <= 255, "parse_color_value returned out-of-range color");
        }
        ++ctx.ops;
    }
}

MOD_FUZZ(undo_safety, "UndoLog byte accounting and MODU binary persistence/corruption resilience") {
    auto& rng = ctx.rng;

    // 1. UndoLog stateful byte accounting and cap invariants
    const std::size_t cap = rng.pick<std::size_t>({64, 256, 1024, 65536});
    mod::UndoLog log(cap);
    std::uint64_t gid = 1;

    const std::size_t log_steps = std::max<std::size_t>(1, ctx.steps / 2);
    for (std::size_t step = 0; step < log_steps; ++step) {
        const std::size_t op = rng.range(0, 99);
        if (op < 40) {
            log.record(make_random_op(rng, gid++));
            FUZZ_CHECK_EQ(log.redo_count(), 0u, "record() did not clear redo stack");
        } else if (op < 60) {
            if (auto popped = log.pop_undo()) {
                log.push_redo(std::move(*popped));
            }
        } else if (op < 78) {
            if (auto popped = log.pop_redo()) {
                log.repush_undo(std::move(*popped));
            }
        } else if (op < 90) {
            std::deque<mod::EditOp> u, r;
            const std::size_t nu = rng.range(0, 8);
            const std::size_t nr = rng.range(0, 8);
            for (std::size_t i = 0; i < nu; ++i) u.push_back(make_random_op(rng, gid++));
            for (std::size_t i = 0; i < nr; ++i) r.push_back(make_random_op(rng, gid++));
            log.restore(std::move(u), std::move(r));
        } else {
            log.clear();
            FUZZ_CHECK_EQ(log.undo_count(), 0u, "clear() left undo entries");
            FUZZ_CHECK_EQ(log.redo_count(), 0u, "clear() left redo entries");
            FUZZ_CHECK_EQ(log.total_bytes(), 0u, "clear() left non-zero total_bytes");
        }

        FUZZ_CHECK_EQ(log.total_bytes(), compute_total_bytes(log),
                      "UndoLog total_bytes drifted from actual entry sum");
        if (log.undo_count() > 1 || log.redo_count() > 0) {
            FUZZ_CHECK(log.total_bytes() <= cap, "UndoLog exceeded byte cap while evictable ops remain");
        }
        ++ctx.ops;
    }

    // 2. Binary MODU persistence round-trip & corruption fuzzing (run every 4th iter to keep I/O fast)
    if (ctx.iter % 4 != 0) {
        return;
    }

    mod::fuzz::TempDir tmp("mod_fuzz_undo_");
    FUZZ_CHECK(tmp.valid(), "failed to create TempDir");

    const std::filesystem::path target_file = tmp.path() / "doc.txt";
    const std::filesystem::path undo_dir = tmp.path() / "undo";

    mod::Document doc;
    (void)doc.insert_text({0, 0}, rng.utf8_text(120, true));
    auto saved_doc = doc.save_file(target_file);
    FUZZ_CHECK(saved_doc.has_value(), "failed to save temp doc");

    mod::UndoLog persisted(1024 * 1024);
    const std::size_t nu = rng.range(1, 10);
    const std::size_t nr = rng.range(0, 5);
    for (std::size_t i = 0; i < nu; ++i) {
        persisted.record(make_random_op(rng, i + 1));
    }
    for (std::size_t i = 0; i < nr; ++i) {
        if (auto p = persisted.pop_undo()) {
            persisted.push_redo(std::move(*p));
        }
    }

    FUZZ_CHECK(mod::safety::save_undo_history(persisted, mod::safety::HistoryKey{doc, target_file, undo_dir}),
               "save_undo_history failed");

    // Exact round-trip check
    mod::UndoLog loaded(1024 * 1024);
    FUZZ_CHECK(mod::safety::load_undo_history(loaded, mod::safety::HistoryKey{doc, target_file, undo_dir}),
               "load_undo_history failed on valid file");
    FUZZ_CHECK(ops_equal(loaded.undo_entries(), persisted.undo_entries()),
               "round-tripped undo entries differ");
    FUZZ_CHECK(ops_equal(loaded.redo_entries(), persisted.redo_entries()),
               "round-tripped redo entries differ");
    FUZZ_CHECK_EQ(loaded.total_bytes(), persisted.total_bytes(),
                  "round-tripped total_bytes differs");

    // Fingerprint mismatch must reject cleanly
    mod::Document modified_doc;
    (void)modified_doc.insert_text({0, 0}, doc.all_text() + "X");
    mod::UndoLog mismatch_log(1024 * 1024);
    FUZZ_CHECK(!mod::safety::load_undo_history(mismatch_log, mod::safety::HistoryKey{modified_doc, target_file, undo_dir}),
               "load_undo_history accepted mismatched fingerprint");

    // Read valid MODU bytes and fuzz corrupted variants
    const std::filesystem::path undo_file = mod::safety::undo_path_for(target_file, undo_dir);
    std::string valid_bytes;
    {
        std::ifstream in(undo_file, std::ios::binary);
        valid_bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    FUZZ_CHECK(!valid_bytes.empty(), "serialized undo file empty");

    for (int mut = 0; mut < 8; ++mut) {
        std::string corrupted = valid_bytes;
        const std::size_t kind = rng.range(0, 5);
        if (kind == 0) {
            // Truncate at random offset
            corrupted.resize(rng.range(0, corrupted.size()));
        } else if (kind == 1) {
            // Random bit flips
            const std::size_t flips = rng.range(1, 6);
            for (std::size_t f = 0; f < flips && !corrupted.empty(); ++f) {
                const std::size_t idx = rng.range(0, corrupted.size() - 1);
                corrupted[idx] ^= static_cast<char>(1u << rng.range(0, 7));
            }
        } else if (kind == 2) {
            // Append trailing garbage
            corrupted.append(rng.raw_bytes(32));
        } else if (kind == 3) {
            // Completely arbitrary bytes
            corrupted = rng.raw_bytes(96);
        } else if (kind == 4 && corrupted.size() >= 40) {
            // Corrupt undo/redo op counts to huge values (0xFFFFFFFF)
            const std::size_t off = rng.chance(1, 2) ? 32u : 36u;
            for (std::size_t k = 0; k < 4; ++k) {
                corrupted[off + k] = static_cast<char>(0xFF);
            }
        } else if (corrupted.size() >= 60) {
            // Corrupt an op text length field inside the body
            const std::size_t off = rng.range(40, corrupted.size() - 4);
            for (std::size_t k = 0; k < 4; ++k) {
                corrupted[off + k] = static_cast<char>(0xFF);
            }
        }

        {
            std::ofstream out(undo_file, std::ios::binary | std::ios::trunc);
            out.write(corrupted.data(), static_cast<std::streamsize>(corrupted.size()));
        }

        mod::UndoLog probe(1024 * 1024);
        const bool ok = mod::safety::load_undo_history(probe, mod::safety::HistoryKey{doc, target_file, undo_dir});
        // Whether rejected (expected almost always) or accepted (rare no-op mutation),
        // total_bytes accounting must remain exact and never crash/OOM.
        (void)ok;
        FUZZ_CHECK_EQ(probe.total_bytes(), compute_total_bytes(probe),
                      "UndoLog total_bytes corrupted after fuzz load");
        ++ctx.ops;
    }
}
