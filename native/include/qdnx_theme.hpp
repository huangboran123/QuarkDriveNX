#pragma once

#include <cstdint>
#include <optional>

namespace qdnx {

enum class ThemeMode { Light, Dark };

constexpr ThemeMode resolveTheme(ThemeMode current, std::optional<ThemeMode> host) {
    return host.value_or(current); // Never flash back to light on a failed system read.
}

struct ThemeColors {
    std::uint32_t canvas, rail, surface, ink, sub, muted, line, tint, accent, focus, danger, success;
    std::uint32_t primary, onPrimary, focusOnPrimary, track, cached;
};

constexpr ThemeColors themeColors(ThemeMode mode) {
    // Aligned with wiliwili / Borealis official Switch Light & Dark theme tokens.
    if (mode == ThemeMode::Dark)
        return {0x2d2d2d, 0x333435, 0x373737, 0xffffff, 0xb2b7be, 0x9499a0, 0x4d4f52, 0x24343a,
                0x01ffc9, 0x89f1f2, 0xf2686b, 0x4cd99c, 0x146a9c, 0xffffff, 0x89f1f2, 0x52555a, 0x8e96a0};
    return {0xebebeb, 0xf5f6f7, 0xffffff, 0x2d2d2d, 0x686e76, 0x8c8c8c, 0xd6d8dc, 0xe7f4fa, 0x2d4ce0,
            0x0db6d5, 0xd6363f, 0x167d50, 0x2d4ce0, 0xffffff, 0x50efd9, 0xcbd2da, 0x8ea4bc};
}

}
