#include "config/config.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace mod {

namespace {

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string to_upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::optional<bool> parse_bool(std::string_view v) noexcept {
    const std::string low = to_lower(v);
    if (low == "1" || low == "true" || low == "yes" || low == "on") {
        return true;
    }
    if (low == "0" || low == "false" || low == "no" || low == "off") {
        return false;
    }
    return std::nullopt;
}

std::optional<TriState> parse_tristate(std::string_view v) noexcept {
    const std::string low = to_lower(v);
    if (low == "auto") {
        return TriState::Auto;
    }
    if (auto b = parse_bool(low)) {
        return *b ? TriState::On : TriState::Off;
    }
    return std::nullopt;
}

void append_fg_sgr(std::string& out, int color) {
    if (color < 0) {
        return;
    }
    if (color < 8) {
        out.push_back(';');
        out.append(std::to_string(30 + color));
    } else if (color < 16) {
        out.push_back(';');
        out.append(std::to_string(90 + (color - 8)));
    } else if (color <= 255) {
        out.append(";38;5;");
        out.append(std::to_string(color));
    }
}

void append_bg_sgr(std::string& out, int color) {
    if (color < 0) {
        return;
    }
    if (color < 8) {
        out.push_back(';');
        out.append(std::to_string(40 + color));
    } else if (color < 16) {
        out.push_back(';');
        out.append(std::to_string(100 + (color - 8)));
    } else if (color <= 255) {
        out.append(";48;5;");
        out.append(std::to_string(color));
    }
}

} // namespace

Palette Palette::defaults() noexcept {
    Palette p;
    p.styles[static_cast<std::size_t>(Quality::Normal)]        = ColorSpec{-1, -1, false, false};
    p.styles[static_cast<std::size_t>(Quality::Selection)]     = ColorSpec{-1, -1, false, true};
    p.styles[static_cast<std::size_t>(Quality::LineNumber)]    = ColorSpec{8, -1, false, false};
    p.styles[static_cast<std::size_t>(Quality::StatusBar)]     = ColorSpec{-1, -1, false, true};
    p.styles[static_cast<std::size_t>(Quality::StatusMessage)] = ColorSpec{3, -1, true, false};
    p.styles[static_cast<std::size_t>(Quality::Match)]         = ColorSpec{0, 3, false, false};
    p.styles[static_cast<std::size_t>(Quality::Nest1)]         = ColorSpec{12, -1, true, false}; // Bright Blue
    p.styles[static_cast<std::size_t>(Quality::Nest2)]         = ColorSpec{14, -1, true, false}; // Bright Cyan
    p.styles[static_cast<std::size_t>(Quality::Nest3)]         = ColorSpec{10, -1, true, false}; // Bright Green
    p.styles[static_cast<std::size_t>(Quality::Nest4)]         = ColorSpec{11, -1, true, false}; // Bright Yellow
    p.styles[static_cast<std::size_t>(Quality::Nest5)]         = ColorSpec{13, -1, true, false}; // Bright Magenta
    p.styles[static_cast<std::size_t>(Quality::Nest6)]         = ColorSpec{9, -1, true, false};  // Bright Red
    p.styles[static_cast<std::size_t>(Quality::Mismatch)]      = ColorSpec{15, 1, true, false};  // Bright White on Red
    return p;
}

const ColorSpec& Palette::for_quality(Quality q) const noexcept {
    const auto idx = static_cast<std::size_t>(q);
    if (idx < styles.size()) {
        return styles[idx];
    }
    return styles[0];
}

std::string Palette::sgr(Quality q) const {
    const ColorSpec& c = for_quality(q);
    std::string out = "\x1b[0";
    if (c.bold) {
        out.append(";1");
    }
    if (c.reverse) {
        out.append(";7");
    }
    append_fg_sgr(out, c.fg);
    append_bg_sgr(out, c.bg);
    out.push_back('m');
    return out;
}

std::optional<int> parse_color_value(std::string_view token) noexcept {
    token = trim(token);
    if (token.empty()) {
        return std::nullopt;
    }

    int numeric = -1;
    const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), numeric);
    if (ec == std::errc{} && ptr == token.data() + token.size()) {
        if (numeric >= 0 && numeric <= 255) {
            return numeric;
        }
        return std::nullopt;
    }

    const std::string up = to_upper(token);
    if (up == "DEFAULT" || up == "NONE") return -1;
    if (up == "BLACK")   return 0;
    if (up == "RED")     return 1;
    if (up == "GREEN")   return 2;
    if (up == "YELLOW")  return 3;
    if (up == "BLUE")    return 4;
    if (up == "MAGENTA") return 5;
    if (up == "CYAN")    return 6;
    if (up == "WHITE")   return 7;
    if (up == "GRAY" || up == "GREY" || up == "LIGHT_BLACK" || up == "BRIGHT_BLACK") return 8;
    if (up == "LIGHT_RED"     || up == "BRIGHT_RED")     return 9;
    if (up == "LIGHT_GREEN"   || up == "BRIGHT_GREEN")   return 10;
    if (up == "LIGHT_YELLOW"  || up == "BRIGHT_YELLOW")  return 11;
    if (up == "LIGHT_BLUE"    || up == "BRIGHT_BLUE")    return 12;
    if (up == "LIGHT_MAGENTA" || up == "BRIGHT_MAGENTA") return 13;
    if (up == "LIGHT_CYAN"    || up == "BRIGHT_CYAN")    return 14;
    if (up == "LIGHT_WHITE"   || up == "BRIGHT_WHITE")   return 15;
    return std::nullopt;
}

Config Config::defaults() noexcept {
    return Config{};
}

Config Config::parse(std::string_view text) {
    Config cfg = Config::defaults();
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(pos, end - pos);
        pos = (end < text.size()) ? (end + 1) : text.size();

        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        line = trim(line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string key = to_lower(trim(line.substr(0, eq)));
        const std::string_view val = trim(line.substr(eq + 1));

        if (key == "tab_width") {
            int n = 0;
            const auto [p, ec] = std::from_chars(val.data(), val.data() + val.size(), n);
            if (ec == std::errc{} && p == val.data() + val.size() && n >= 1 && n <= 16) {
                cfg.tab_width = n;
            }
        } else if (key == "spaces_for_tab") {
            if (auto b = parse_bool(val)) cfg.spaces_for_tab = *b;
        } else if (key == "show_line_numbers") {
            if (auto t = parse_tristate(val)) cfg.show_line_numbers = *t;
        } else if (key == "colorize") {
            if (auto t = parse_tristate(val)) cfg.colorize = *t;
        } else if (key == "word_wrap") {
            if (auto b = parse_bool(val)) cfg.word_wrap = *b;
        } else if (key == "show_version") {
            if (auto b = parse_bool(val)) cfg.show_version = *b;
        } else if (key == "persistent_undo") {
            if (auto b = parse_bool(val)) cfg.persistent_undo = *b;
        } else if (key == "autosave_edits") {
            int n = 0;
            const auto [p, ec] = std::from_chars(val.data(), val.data() + val.size(), n);
            if (ec == std::errc{} && p == val.data() + val.size() && n >= 0 && n <= 100000) {
                cfg.autosave_edits = n;
            }
        } else if (key == "autosave_seconds") {
            int n = 0;
            const auto [p, ec] = std::from_chars(val.data(), val.data() + val.size(), n);
            if (ec == std::errc{} && p == val.data() + val.size() && n >= 0 && n <= 86400) {
                cfg.autosave_seconds = n;
            }
        } else if (key == "system_clipboard") {
            if (auto b = parse_bool(val)) cfg.system_clipboard = *b;
        } else if (key == "clipboard_copy") {
            cfg.clipboard_copy = std::string(val);
        } else if (key == "clipboard_paste") {
            cfg.clipboard_paste = std::string(val);
        } else {
            const auto set_fg = [&](Quality q) {
                if (auto c = parse_color_value(val)) {
                    cfg.palette.styles[static_cast<std::size_t>(q)].fg = *c;
                }
            };
            const auto set_bg = [&](Quality q) {
                if (auto c = parse_color_value(val)) {
                    cfg.palette.styles[static_cast<std::size_t>(q)].bg = *c;
                }
            };
            if (key == "nest1_fg") set_fg(Quality::Nest1);
            else if (key == "nest2_fg") set_fg(Quality::Nest2);
            else if (key == "nest3_fg") set_fg(Quality::Nest3);
            else if (key == "nest4_fg") set_fg(Quality::Nest4);
            else if (key == "nest5_fg") set_fg(Quality::Nest5);
            else if (key == "nest6_fg") set_fg(Quality::Nest6);
            else if (key == "mismatch_fg") set_fg(Quality::Mismatch);
            else if (key == "mismatch_bg") set_bg(Quality::Mismatch);
            else if (key == "line_number_fg") set_fg(Quality::LineNumber);
            else if (key == "match_fg") set_fg(Quality::Match);
            else if (key == "match_bg") set_bg(Quality::Match);
        }
    }
    return cfg;
}

std::filesystem::path Config::default_config_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::filesystem::path(xdg) / "mod" / "mod.conf";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "mod" / "mod.conf";
    }
    return {};
}

std::string Config::default_config_text() {
    return
        "# mod configuration file\n"
        "# Uncomment any setting below to override its default.\n"
        "\n"
        "# Indentation\n"
        "# tab_width=4\n"
        "# spaces_for_tab=0\n"
        "\n"
        "# Display (0, 1, or auto)\n"
        "# show_line_numbers=0\n"
        "# colorize=auto\n"
        "# word_wrap=0\n"
        "# show_version=1\n"
        "\n"
        "# Data safety\n"
        "# persistent_undo=1\n"
        "# autosave_edits=50\n"
        "# autosave_seconds=60\n"
        "\n"
        "# Clipboard\n"
        "# system_clipboard=1\n"
        "# clipboard_copy=wl-copy\n"
        "# clipboard_paste=wl-paste --no-newline\n"
        "\n"
        "# Nesting delimiter palette (color names, LIGHT_* / BRIGHT_*, DEFAULT, or 0-255)\n"
        "# nest1_fg=LIGHT_BLUE\n"
        "# nest2_fg=LIGHT_CYAN\n"
        "# nest3_fg=LIGHT_GREEN\n"
        "# nest4_fg=LIGHT_YELLOW\n"
        "# nest5_fg=LIGHT_MAGENTA\n"
        "# nest6_fg=LIGHT_RED\n"
        "# mismatch_fg=LIGHT_WHITE\n"
        "# mismatch_bg=RED\n";
}

void Config::write_default_if_missing(const std::filesystem::path& path) {
    if (path.empty()) {
        return;
    }
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        return;
    }
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (out) {
        out << default_config_text();
    }
}

Config Config::load_or_default(const std::filesystem::path& path) {
    if (path.empty()) {
        return Config::defaults();
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return Config::defaults();
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return Config::parse(oss.str());
}

} // namespace mod
