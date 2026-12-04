#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "qdnx_theme.hpp"

namespace qdnx {

struct ButtonPalette {
    const char* name;
    std::uint32_t fill, text, border; // RRGGBB
};

constexpr std::array<ButtonPalette, 4> buttonPalettes(ThemeMode theme) {
    const auto c = themeColors(theme);
    return {{
        {"plain",            c.surface, c.ink,       c.line},
        {"focused",          c.tint,    c.accent,    c.focus},
        {"selected",         c.primary, c.onPrimary, c.primary},
        {"selected-focused", c.primary, c.onPrimary, c.focusOnPrimary},
    }};
}

constexpr std::size_t buttonPaletteIndex(bool selected, bool focused) {
    return (selected ? 2u : 0u) + (focused ? 1u : 0u);
}

}
