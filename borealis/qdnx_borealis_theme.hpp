#pragma once

#include <nanovg.h>

#include "qdnx_brand.hpp"
#include "qdnx_theme.hpp"

namespace qdnx {

inline NVGcolor nvgRgb(std::uint32_t value) {
    return nvgRGB(static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 8),
                  static_cast<unsigned char>(value));
}

struct ChromeColors {
    NVGcolor canvas, rail, surface, ink, sub, line, tint, accent, focus, danger, success, primary, white, track, cached;
};

inline ChromeColors chromeColors(ThemeMode mode) {
    const auto t = themeColors(mode);
    return {nvgRgb(t.canvas), nvgRgb(t.rail), nvgRgb(t.surface), nvgRgb(t.ink), nvgRgb(t.sub), nvgRgb(t.line),
            nvgRgb(t.tint), nvgRgb(t.accent), nvgRgb(t.focus), nvgRgb(t.danger), nvgRgb(t.success),
            nvgRgb(t.primary), nvgRgb(t.onPrimary), nvgRgb(t.track), nvgRgb(t.cached)};
}

inline void drawQuarkMark(NVGcontext* vg, float x, float y, float scale, bool dark = false) {
    nvgSave(vg);
    nvgTranslate(vg, x, y);
    nvgScale(vg, scale, scale);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    nvgStrokeWidth(vg, 3.2f);
    const auto mapColor = [dark](std::uint32_t rgb) {
        if (dark && rgb == QuarkBlue) return nvgRgb(0x4696ff);
        return nvgRgb(rgb);
    };
    for (const auto& p : QuarkMark) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, p.ax, p.ay);
        nvgBezierTo(vg, p.bx, p.by, p.cx, p.cy, p.dx, p.dy);
        if (p.start == p.end) nvgStrokeColor(vg, mapColor(p.start));
        else nvgStrokePaint(vg, nvgLinearGradient(vg, p.ax, p.ay, p.dx, p.dy, mapColor(p.start), mapColor(p.end)));
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

}
