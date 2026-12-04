#include "qdnx_button_palette.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

double luminance(std::uint32_t rgb) {
    const auto channel = [rgb](unsigned shift) {
        const auto u = static_cast<double>((rgb >> shift) & 255u) / 255.;
        return u <= .04045 ? u / 12.92 : std::pow((u + .055) / 1.055, 2.4);
    };
    return .2126 * channel(16) + .7152 * channel(8) + .0722 * channel(0);
}

int main() {
    using namespace qdnx;
    for (const auto theme : {ThemeMode::Light, ThemeMode::Dark}) {
        const auto palette = buttonPalettes(theme);
        if (palette.front().fill != themeColors(theme).surface) return EXIT_FAILURE;
        for (const bool selected : {false, true}) {
            for (const bool focused : {false, true}) {
                const auto& p = palette[buttonPaletteIndex(selected, focused)];
                const double a = luminance(p.fill), b = luminance(p.text);
                const double contrast = (std::max(a, b) + .05) / (std::min(a, b) + .05);
                if (contrast < 4.5 || (focused && p.fill == p.border) ||
                    (selected && (p.fill == 0xffffff || p.text != 0xffffff))) {
                    std::cerr << p.name << " insufficient contrast: " << contrast << '\n';
                    return EXIT_FAILURE;
                }
                std::cout << (theme == ThemeMode::Dark ? "dark " : "light ") << p.name << ": " << contrast << ":1\n";
            }
        }
    }
}
