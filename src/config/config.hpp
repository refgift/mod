#pragma once

#include "view/cell_grid.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace mod {

enum class TriState : std::uint8_t {
    Auto = 0,
    Off,
    On,
};

// ANSI color value: -1 = terminal default, 0..15 = standard/bright 16 colors, 16..255 = 256-color.
struct ColorSpec {
    int fg = -1;
    int bg = -1;
    bool bold = false;
    bool reverse = false;
    bool operator==(const ColorSpec&) const = default;
};

struct Palette {
    std::array<ColorSpec, static_cast<std::size_t>(Quality::Count)> styles{};

    [[nodiscard]] static Palette defaults() noexcept;
    [[nodiscard]] const ColorSpec& for_quality(Quality q) const noexcept;
    [[nodiscard]] std::string sgr(Quality q) const;
};

struct Config {
    int tab_width = 4;
    bool spaces_for_tab = false;
    TriState show_line_numbers = TriState::Off;
    TriState colorize = TriState::Auto;
    bool word_wrap = false;
    bool show_version = true;
    bool persistent_undo = true;
    int autosave_edits = 50;
    int autosave_seconds = 60;
    std::filesystem::path undo_dir;
    bool system_clipboard = true;
    std::string clipboard_copy;
    std::string clipboard_paste;
    Palette palette = Palette::defaults();

    [[nodiscard]] static Config defaults() noexcept;
    [[nodiscard]] static Config parse(std::string_view text);
    [[nodiscard]] static std::filesystem::path default_config_path();
    [[nodiscard]] static Config load_or_default(const std::filesystem::path& path);
    static void write_default_if_missing(const std::filesystem::path& path);
    [[nodiscard]] static std::string default_config_text();
};

// Parse color name (e.g. "LIGHT_BLUE", "RED", "DEFAULT", "208").
[[nodiscard]] std::optional<int> parse_color_value(std::string_view token) noexcept;

} // namespace mod
