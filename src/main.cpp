#include "config/config.hpp"
#include "controller/editor.hpp"
#include "terminal/ansi_encoder.hpp"
#include "terminal/raw_terminal.hpp"
#include "version.hpp"

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct CliArgs {
    std::optional<std::filesystem::path> file;
    std::optional<std::filesystem::path> config_path;
    std::optional<std::size_t> line;
    std::optional<std::size_t> col;
    std::optional<bool> colorize;
    std::optional<bool> word_wrap;
    bool show_help = false;
    bool show_version = false;
};

std::optional<std::size_t> parse_positive(std::string_view s) {
    if (s.empty()) {
        return std::nullopt;
    }
    std::size_t val = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || val == 0) {
        return std::nullopt;
    }
    return val;
}

CliArgs parse_cli(int argc, char* argv[]) {
    CliArgs args;
    for (int i = 1; i < argc; ++i) {
        std::string_view a(argv[i]);
        if (a == "-h" || a == "--help") {
            args.show_help = true;
            return args;
        }
        if (a == "-v" || a == "--version") {
            args.show_version = true;
            return args;
        }
        if (a == "--color") {
            args.colorize = true;
            continue;
        }
        if (a == "--no-color") {
            args.colorize = false;
            continue;
        }
        if (a == "--wrap") {
            args.word_wrap = true;
            continue;
        }
        if (a == "--no-wrap") {
            args.word_wrap = false;
            continue;
        }
        if (a == "--config" && i + 1 < argc) {
            args.config_path = std::filesystem::path(argv[++i]);
            continue;
        }
        if (a.size() > 1 && a[0] == '+') {
            if (auto ln = parse_positive(a.substr(1))) {
                args.line = *ln;
                continue;
            }
        }
        if (!args.file) {
            // Support file:line[:col] only when the literal path does not already exist.
            std::filesystem::path literal(a);
            std::error_code ec;
            if (!std::filesystem::exists(literal, ec)) {
                const std::size_t last_colon = a.rfind(':');
                if (last_colon != std::string_view::npos) {
                    if (auto n1 = parse_positive(a.substr(last_colon + 1))) {
                        std::string_view before = a.substr(0, last_colon);
                        const std::size_t prev_colon = before.rfind(':');
                        if (prev_colon != std::string_view::npos) {
                            if (auto n0 = parse_positive(before.substr(prev_colon + 1))) {
                                args.file = std::filesystem::path(before.substr(0, prev_colon));
                                args.line = *n0;
                                args.col = *n1;
                                continue;
                            }
                        }
                        args.file = std::filesystem::path(before);
                        args.line = *n1;
                        continue;
                    }
                }
            }
            args.file = std::move(literal);
        }
    }
    return args;
}

void print_help() {
    std::cout
        << "mod - minimal C++23 ANSI terminal editor\n\n"
        << "Usage:\n"
        << "  mod [--color | --no-color] [--wrap | --no-wrap] [--config FILE] [file[:line[:col]]] [+line]\n\n"
        << "Keys:\n"
        << "  Ctrl+S        Save\n"
        << "  Ctrl+Q        Quit (press twice if modified)\n"
        << "  Ctrl+Z / Y    Undo / Redo\n"
        << "  Ctrl+A        Select all\n"
        << "  Ctrl+C/X/V    Copy (OSC 52) / Cut / Paste\n"
        << "  Ctrl+/ or F   Regex search (F3 next match)\n"
        << "  Ctrl+R        Regex replace all (one undo step)\n"
        << "  Ctrl+G        Go to line[:col]\n"
        << "  Ctrl+K        Toggle line comment\n"
        << "  Ctrl+W        Delete previous word\n"
        << "  Ctrl+]        Jump to matching () / {} / []\n"
        << "  F2            Toggle line numbers\n"
        << "  F4            Toggle nesting colorization\n"
        << "  F5            Toggle soft word wrap\n"
        << "  F6            Restore crash recovery file\n";
}

} // namespace

int main(int argc, char* argv[]) {
    const CliArgs cli = parse_cli(argc, argv);
    if (cli.show_help) {
        print_help();
        return EXIT_SUCCESS;
    }
    if (cli.show_version) {
        std::cout << mod::kProgramName << " " << mod::kVersion << "\n";
        return EXIT_SUCCESS;
    }

    const std::filesystem::path cfg_path =
        cli.config_path ? *cli.config_path : mod::Config::default_config_path();
    if (!cli.config_path) {
        mod::Config::write_default_if_missing(cfg_path);
    }
    const mod::Config cfg = mod::Config::load_or_default(cfg_path);

    mod::Editor editor =
        cli.file ? mod::Editor::open_file(*cli.file, cfg)
                 : mod::Editor(mod::Document{}, {}, false, {}, cfg);
    if (cli.colorize) {
        editor.set_colorize(*cli.colorize);
    }
    if (cli.word_wrap) {
        editor.set_word_wrap(*cli.word_wrap);
    }
    if (cli.line) {
        editor.goto_position(*cli.line, cli.col.value_or(1));
    }

    auto term_res = mod::RawTerminal::open();
    if (!term_res) {
        std::cerr << "mod: " << term_res.error() << "\n";
        return EXIT_FAILURE;
    }
    mod::RawTerminal term = std::move(*term_res);

    std::optional<mod::CellGrid> prev_grid;
    for (;;) {
        const auto [cols, rows] = term.size();
        mod::CellGrid next_grid = editor.render(cols, rows);
        const std::string frame =
            mod::AnsiEncoder::diff(prev_grid ? &*prev_grid : nullptr, next_grid, editor.config().palette);
        if (!frame.empty() && !term.write_all(frame)) {
            break;
        }
        prev_grid = std::move(next_grid);

        const int idle_ms = (editor.modified() && editor.config().autosave_seconds > 0)
                                ? std::min(10000, editor.config().autosave_seconds * 1000)
                                : -1;
        auto ev = term.next_event(idle_ms);
        if (!ev) {
            // Terminal closed / SIGTERM / SIGHUP: atomically persist unsaved buffer.
            (void)editor.write_recovery_if_modified();
            break;
        }
        const mod::StepResult step = editor.handle_event(*ev);
        if (step.osc52_copy) {
            const std::string osc = mod::AnsiEncoder::osc52_copy(*step.osc52_copy);
            if (!osc.empty()) {
                (void)term.write_all(osc);
            }
        }
        if (step.quit) {
            editor.cleanup_recovery();
            break;
        }
    }

    return EXIT_SUCCESS;
}
