#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include <borealis/extern/nanovg/nanovg.h>

#include "qdnx_layout.hpp"
#include "qdnx_theme.hpp"
#include "qdnx_view.hpp"

namespace qdnx::wili_anim {

inline float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }

inline float easeOutCubic(float t) {
    t = clamp01(t);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeOutQuad(float t) {
    t = clamp01(t);
    return 1.f - (1.f - t) * (1.f - t);
}

// Frame-rate-independent exponential smoothing (tauMs ~ 40..120ms).
inline float approach(float current, float target, float dtMs, float tauMs) {
    if (tauMs <= 0.f || dtMs <= 0.f) return target;
    const float clampedDt = std::clamp(dtMs, 0.f, 64.f);
    const float factor = 1.f - std::exp(-clampedDt / tauMs);
    const float next = current + (target - current) * factor;
    return std::fabs(target - next) < 0.001f ? target : next;
}

// Linear progress stepper for crisp fixed-duration open/close transitions.
inline float stepLinear(float current, float target, float dtMs, float durationMs) {
    if (durationMs <= 0.f || dtMs <= 0.f) return target;
    const float step = std::clamp(dtMs, 0.f, 64.f) / durationMs;
    if (current < target) return std::min(target, current + step);
    if (current > target) return std::max(target, current - step);
    return target;
}

struct FrameClock {
    std::uint64_t lastMs = 0;
    float tick(std::uint64_t nowMs) {
        if (!lastMs || nowMs < lastMs) {
            lastMs = nowMs;
            return 16.6f;
        }
        const float dt = static_cast<float>(std::min<std::uint64_t>(nowMs - lastMs, 64));
        lastMs = nowMs;
        return dt;
    }
    void reset() { lastMs = 0; }
};

inline NVGcolor withAlpha(NVGcolor c, float mul) {
    c.a = clamp01(c.a * mul);
    return c;
}

// Matches wiliwili MPVCore::getCacheSpeed() formatting.
inline std::string formatNetSpeed(std::uint64_t bytesPerSec) {
    char out[40]{};
    if (bytesPerSec >= 1048576ULL)
        std::snprintf(out, sizeof(out), "%.2f MB/s", static_cast<double>(bytesPerSec) / 1048576.0);
    else if (bytesPerSec >= 1024ULL)
        std::snprintf(out, sizeof(out), "%.2f KB/s", static_cast<double>(bytesPerSec) / 1024.0);
    else
        std::snprintf(out, sizeof(out), "%llu B/s", static_cast<unsigned long long>(bytesPerSec));
    return out;
}

inline std::uint64_t effectiveLiveSpeed(const View& v) {
    std::uint64_t rate = 0;
    if (v.playback) {
        rate = v.playback->liveSpeedBytes;
        if (v.playback->cacheSpeedBytes > 0)
            rate = std::max<std::uint64_t>(rate, static_cast<std::uint64_t>(v.playback->cacheSpeedBytes));
    }
    if (!rate && v.liveSpeedBytes > 0) rate = v.liveSpeedBytes;
    if (!rate && v.report.io.liveMBps && *v.report.io.liveMBps > 0.)
        rate = static_cast<std::uint64_t>(std::llround(*v.report.io.liveMBps * 1048576.));
    return rate;
}

// Authentic Borealis View::drawShadow (nvgBoxGradient with NVG_HOLE).
inline void drawWiliShadow(NVGcontext* vg, float x, float y, float w, float h, float radius,
                           float alpha = 1.f, float feather = 12.f, float offset = 10.f, float maxOpacity = 0.25f) {
    if (alpha <= 0.01f || w <= 0.f || h <= 0.f) return;
    nvgSave(vg);
    const NVGpaint shadow = nvgBoxGradient(
        vg, x, y + 2.f, w, h, radius * 2.f, feather,
        nvgRGBAf(0.f, 0.f, 0.f, clamp01(maxOpacity * alpha)), nvgRGBAf(0.f, 0.f, 0.f, 0.f));
    nvgBeginPath(vg);
    nvgRect(vg, x - offset, y - offset, w + offset * 2.f, h + offset * 3.f);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
    nvgPathWinding(vg, NVG_HOLE);
    nvgFillPaint(vg, shadow);
    nvgFill(vg);
    nvgRestore(vg);
}

// Authentic Borealis / Nintendo Switch breathing cyan-teal gradient focus highlight.
// Modeled directly after borealis/source/library/lib/core/view.cpp::drawHighlight.
inline void drawWiliHighlight(NVGcontext* vg, float x, float y, float w, float h, ThemeMode theme,
                              float radius, std::uint64_t timeMs, float alpha = 1.f,
                              bool fillBg = false, float strokeWidth = 3.5f) {
    if (alpha <= 0.01f || w <= 0.f || h <= 0.f) return;
    const bool dark = theme == ThemeMode::Dark;
    const NVGcolor color1 = dark ? nvgRGB(25, 138, 198) : nvgRGB(13, 182, 213);
    const NVGcolor color2 = dark ? nvgRGB(137, 241, 242) : nvgRGB(80, 239, 217);
    const NVGcolor bgCol = dark ? nvgRGB(36, 48, 54) : nvgRGB(244, 250, 253);

    nvgSave(vg);
    if (fillBg) {
        nvgBeginPath(vg);
        if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
        else nvgRect(vg, x, y, w, h);
        nvgFillColor(vg, withAlpha(bgCol, alpha));
        nvgFill(vg);
    }

    // Soft elevation shadow outside focused frame.
    drawWiliShadow(vg, x, y, w, h, radius, alpha, 10.f, 9.f, dark ? 0.36f : 0.18f);

    // Breathing gradient phase matching Borealis highlight animation (~2.6s full orbit).
    constexpr float kTwoPi = 6.28318530718f;
    const float phase = static_cast<float>(timeMs % 2600ULL) / 2600.f;
    const float angle = phase * kTwoPi;
    const float gx = 0.5f + 0.5f * std::cos(angle);
    const float gy = 0.5f + 0.5f * std::sin(angle);
    const float pulse = 0.5f + 0.5f * std::sin(phase * kTwoPi);

    const NVGcolor baseStroke = nvgRGBAf(
        color1.r * (0.85f + 0.15f * pulse) + color2.r * (0.15f * (1.f - pulse)),
        color1.g * (0.85f + 0.15f * pulse) + color2.g * (0.15f * (1.f - pulse)),
        color1.b * (0.85f + 0.15f * pulse) + color2.b * (0.15f * (1.f - pulse)),
        clamp01(alpha));

    nvgBeginPath(vg);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
    nvgStrokeColor(vg, baseStroke);
    nvgStrokeWidth(vg, strokeWidth);
    nvgStroke(vg);

    const NVGcolor shimmer = withAlpha(color2, 0.72f * alpha);
    const NVGcolor clear = nvgRGBAf(color2.r, color2.g, color2.b, 0.f);
    const float inR = strokeWidth * 8.f;
    const float outR = strokeWidth * 36.f;

    const NVGpaint p1 = nvgRadialGradient(vg, x + gx * w, y + gy * h, inR, outR, shimmer, clear);
    nvgBeginPath(vg);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
    nvgStrokePaint(vg, p1);
    nvgStrokeWidth(vg, strokeWidth);
    nvgStroke(vg);

    const NVGpaint p2 = nvgRadialGradient(vg, x + (1.f - gx) * w, y + (1.f - gy) * h, inR, outR, shimmer, clear);
    nvgBeginPath(vg);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
    nvgStrokePaint(vg, p2);
    nvgStrokeWidth(vg, strokeWidth);
    nvgStroke(vg);

    nvgRestore(vg);
}

// Authentic Borealis ProgressSpinner (8 radial bars, smooth continuous rotation).
// Modeled directly after borealis/source/library/lib/views/progress_spinner.cpp.
inline void drawWiliSpinner(NVGcontext* vg, float cx, float cy, float size, std::uint64_t timeMs,
                            NVGcolor barColor, float alpha = 1.f, bool large = false) {
    if (alpha <= 0.01f || size <= 2.f) return;
    constexpr float kTwoPi = 6.28318530718f;
    const float gapMul = large ? 0.207f : 0.20f;
    const float widthMul = large ? 0.044f : 0.065f;
    const float radius = size * 0.5f;
    const float innerR = size * gapMul;
    const float barW = std::max(2.f, size * widthMul);
    const float phase = static_cast<float>(timeMs % 1000ULL) / 1000.f;

    nvgSave(vg);
    nvgLineCap(vg, NVG_ROUND);
    nvgStrokeWidth(vg, barW);
    for (int i = 0; i < 8; ++i) {
        const float frac = static_cast<float>(i) / 8.f;
        const float angle = frac * kTwoPi;
        const float sx = std::sin(angle);
        const float sy = -std::cos(angle);
        // Smooth trailing decay behind the rotating head bar.
        float dist = frac - phase;
        if (dist < 0.f) dist += 1.f;
        const float intensity = 0.16f + 0.84f * std::pow(dist, 1.6f);

        nvgBeginPath(vg);
        nvgMoveTo(vg, cx + innerR * sx, cy + innerR * sy);
        nvgLineTo(vg, cx + (radius - barW * 0.5f) * sx, cy + (radius - barW * 0.5f) * sy);
        nvgStrokeColor(vg, withAlpha(barColor, intensity * alpha));
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

// Authentic Borealis Header left accent bar.
inline void drawWiliSectionBar(NVGcontext* vg, float x, float y, float h, NVGcolor accent, float alpha = 1.f) {
    if (alpha <= 0.01f) return;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, 4.5f, h, 2.25f);
    nvgFillColor(vg, withAlpha(accent, alpha));
    nvgFill(vg);
}

// Crisp wiliwili / Borealis boolean switch capsule.
inline void drawWiliToggle(NVGcontext* vg, float x, float y, float w, float h, bool on,
                           NVGcolor accent, NVGcolor trackOff, float alpha = 1.f) {
    if (alpha <= 0.01f) return;
    const float r = h * 0.5f;
    nvgSave(vg);
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, w, h, r);
    nvgFillColor(vg, withAlpha(on ? accent : trackOff, alpha));
    nvgFill(vg);
    const float knobR = r - 3.f;
    const float knobCx = on ? (x + w - r) : (x + r);
    nvgBeginPath(vg);
    nvgCircle(vg, knobCx, y + r, knobR);
    nvgFillColor(vg, nvgRGBAf(1.f, 1.f, 1.f, clamp01(alpha)));
    nvgFill(vg);
    nvgRestore(vg);
}

} // namespace qdnx::wili_anim
