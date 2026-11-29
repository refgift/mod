#pragma once

#include "config/config.hpp"
#include "view/cell_grid.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace mod {

class AnsiEncoder {
public:
    static constexpr std::size_t kMaxOsc52Bytes = 100 * 1024;

    [[nodiscard]] static std::string_view enter_sequence() noexcept;
    [[nodiscard]] static std::string_view exit_sequence() noexcept;

    // Diffs `prev` (or full redraw if nullptr / resized) into `next`, wrapped in synchronized output.
    [[nodiscard]] static std::string diff(
        const CellGrid* prev,
        const CellGrid& next,
        const Palette& palette = Palette::defaults()
    );

    // Encodes clipboard text as OSC 52 (`ESC]52;c;<base64>BEL`). Returns empty if over cap.
    [[nodiscard]] static std::string osc52_copy(std::string_view text);
};

} // namespace mod
