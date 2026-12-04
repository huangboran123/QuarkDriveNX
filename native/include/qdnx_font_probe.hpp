#pragma once

#include <cstddef>
#include <cstdint>

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace qdnx {

inline constexpr const char* BundledChineseFontPath = "romfs:/fonts/NotoSansSC.ttf";

namespace font_probe_detail {

inline std::uint16_t readBe16(const std::uint8_t* p, std::size_t off) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[off]) << 8) | p[off + 1]);
}

inline std::uint32_t readBe32(const std::uint8_t* p, std::size_t off) {
    return (static_cast<std::uint32_t>(p[off]) << 24) |
           (static_cast<std::uint32_t>(p[off + 1]) << 16) |
           (static_cast<std::uint32_t>(p[off + 2]) << 8) |
           static_cast<std::uint32_t>(p[off + 3]);
}

inline bool format4HasCodepoint(const std::uint8_t* p, std::size_t size, std::size_t subOff, std::uint32_t cp) {
    if (cp > 0xFFFFu || subOff + 14 > size) return false;
    const std::uint16_t segCountX2 = readBe16(p, subOff + 6);
    if (segCountX2 < 2 || (segCountX2 & 1u)) return false;
    const std::size_t segCount = segCountX2 / 2;
    const std::size_t endOff = subOff + 14;
    const std::size_t startOff = endOff + segCountX2 + 2;
    const std::size_t deltaOff = startOff + segCountX2;
    const std::size_t rangeOff = deltaOff + segCountX2;
    if (rangeOff + segCountX2 > size) return false;

    for (std::size_t i = 0; i < segCount; ++i) {
        const std::uint16_t endCode = readBe16(p, endOff + i * 2);
        if (cp > endCode) continue;
        const std::uint16_t startCode = readBe16(p, startOff + i * 2);
        if (cp < startCode) return false;
        const std::uint16_t idRangeOffset = readBe16(p, rangeOff + i * 2);
        const std::int16_t idDelta = static_cast<std::int16_t>(readBe16(p, deltaOff + i * 2));
        if (idRangeOffset == 0) {
            const std::uint16_t gid = static_cast<std::uint16_t>(cp + static_cast<std::uint16_t>(idDelta));
            return gid != 0;
        }
        const std::size_t glyphIndexOff = rangeOff + i * 2 + idRangeOffset + (cp - startCode) * 2;
        if (glyphIndexOff + 2 > size) return false;
        const std::uint16_t raw = readBe16(p, glyphIndexOff);
        if (raw == 0) return false;
        const std::uint16_t gid = static_cast<std::uint16_t>(raw + static_cast<std::uint16_t>(idDelta));
        return gid != 0;
    }
    return false;
}

inline bool format12HasCodepoint(const std::uint8_t* p, std::size_t size, std::size_t subOff, std::uint32_t cp) {
    if (subOff + 16 > size) return false;
    const std::uint32_t numGroups = readBe32(p, subOff + 12);
    if (numGroups == 0 || numGroups > 0x100000u) return false;
    const std::size_t groupsOff = subOff + 16;
    if (groupsOff + static_cast<std::size_t>(numGroups) * 12 > size) return false;
    std::uint32_t lo = 0, hi = numGroups;
    while (lo < hi) {
        const std::uint32_t mid = lo + (hi - lo) / 2;
        const std::size_t gOff = groupsOff + static_cast<std::size_t>(mid) * 12;
        const std::uint32_t startChar = readBe32(p, gOff);
        const std::uint32_t endChar = readBe32(p, gOff + 4);
        if (cp < startChar) {
            hi = mid;
        } else if (cp > endChar) {
            lo = mid + 1;
        } else {
            const std::uint32_t startGlyph = readBe32(p, gOff + 8);
            return (startGlyph + (cp - startChar)) != 0;
        }
    }
    return false;
}

} // namespace font_probe_detail

// Verifies via the SFNT 'cmap' table whether an in-memory TTF/OTF actually maps
// representative Simplified Chinese glyphs (rejecting emulator Latin-only stub fonts).
inline bool ttfHasChineseGlyphs(const void* data, std::size_t size) {
    if (!data || size < 64) return false;
    const auto* p = static_cast<const std::uint8_t*>(data);
    const std::uint32_t sfnt = font_probe_detail::readBe32(p, 0);
    if (sfnt != 0x00010000u && sfnt != 0x4F54544Fu && sfnt != 0x74727565u) return false;

    const std::uint16_t numTables = font_probe_detail::readBe16(p, 4);
    if (numTables == 0 || 12u + static_cast<std::size_t>(numTables) * 16u > size) return false;

    std::size_t cmapOff = 0, cmapLen = 0;
    for (std::uint16_t i = 0; i < numTables; ++i) {
        const std::size_t rec = 12u + static_cast<std::size_t>(i) * 16u;
        if (font_probe_detail::readBe32(p, rec) == 0x636D6170u) { // 'cmap'
            cmapOff = font_probe_detail::readBe32(p, rec + 8);
            cmapLen = font_probe_detail::readBe32(p, rec + 12);
            break;
        }
    }
    if (!cmapOff || cmapLen < 4 || cmapOff + 4 > size) return false;

    const std::uint16_t subCount = font_probe_detail::readBe16(p, cmapOff + 2);
    if (subCount == 0 || cmapOff + 4u + static_cast<std::size_t>(subCount) * 8u > size) return false;

    constexpr std::uint32_t kSamples[] = {0x4E2Du, 0x6587u, 0x7F51u, 0x76D8u}; // 中 文 网 盘
    for (std::uint16_t i = 0; i < subCount; ++i) {
        const std::size_t rec = cmapOff + 4u + static_cast<std::size_t>(i) * 8u;
        const std::uint16_t platformId = font_probe_detail::readBe16(p, rec);
        const std::uint16_t encodingId = font_probe_detail::readBe16(p, rec + 2);
        const bool unicode = (platformId == 0) || (platformId == 3 && (encodingId == 1 || encodingId == 10));
        if (!unicode) continue;
        const std::size_t subOff = cmapOff + font_probe_detail::readBe32(p, rec + 4);
        if (subOff + 2 > size) continue;
        const std::uint16_t format = font_probe_detail::readBe16(p, subOff);
        bool allFound = true;
        if (format == 4) {
            for (std::uint32_t cp : kSamples) {
                if (!font_probe_detail::format4HasCodepoint(p, size, subOff, cp)) { allFound = false; break; }
            }
        } else if (format == 12) {
            for (std::uint32_t cp : kSamples) {
                if (!font_probe_detail::format12HasCodepoint(p, size, subOff, cp)) { allFound = false; break; }
            }
        } else {
            allFound = false;
        }
        if (allFound) return true;
    }
    return false;
}

#if defined(__SWITCH__)
// Strategy A: true on real Switch with firmware; false on emulators without
// firmware or with Latin-only stub shared fonts.
inline bool switchSharedChineseAvailable() {
    PlFontData font{};
    if (R_FAILED(plGetSharedFontByType(&font, PlSharedFontType_ChineseSimplified))) return false;
    return ttfHasChineseGlyphs(font.address, font.size);
}
#endif

} // namespace qdnx
