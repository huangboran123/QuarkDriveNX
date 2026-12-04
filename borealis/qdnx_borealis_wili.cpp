#include "qdnx_borealis_wili.hpp"

#if defined(QDNX_WILI_OSD)
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "qdnx_wili_osd.hpp"
#include "../native/upstream/wiliwili/osd/osd_assets.hpp"

namespace qdnx::wiliui {
namespace {

using namespace wili_anim;

enum Icon { PlayIcon, PauseIcon, ReplayIcon, ThumbIcon, SettingsIcon, VolumeIcon, MuteIcon,
    FullscreenIcon, WindowIcon, LockIcon, UnlockIcon };
struct Asset { const unsigned char* data; int length; };
template <std::size_t N> constexpr Asset asset(const unsigned char (&data)[N]) { return {data, N}; }
constexpr Asset icons[]{asset(assets::Play), asset(assets::Pause), asset(assets::Replay), asset(assets::Thumb),
    asset(assets::Settings), asset(assets::Volume), asset(assets::Mute), asset(assets::Fullscreen),
    asset(assets::Window), asset(assets::Lock), asset(assets::Unlock)};

struct Colors {
    NVGcolor bg, surface, text, dim, separator, accent, focus, focusBack, rail, backdrop, toggleOff;
};
Colors colors(ThemeMode theme) {
    const bool dark = theme == ThemeMode::Dark;
    return {
        dark ? nvgRGB(45, 45, 45) : nvgRGB(235, 235, 235),
        dark ? nvgRGB(55, 55, 55) : nvgRGB(255, 255, 255),
        dark ? nvgRGB(255, 255, 255) : nvgRGB(45, 45, 45),
        dark ? nvgRGB(176, 176, 176) : nvgRGB(110, 115, 122),
        dark ? nvgRGB(78, 78, 78) : nvgRGB(208, 208, 208),
        dark ? nvgRGB(1, 255, 201) : nvgRGB(49, 79, 235),
        dark ? nvgRGB(137, 241, 242) : nvgRGB(13, 182, 213),
        dark ? nvgRGB(36, 48, 54) : nvgRGB(244, 250, 253),
        nvgRGB(140, 140, 140),
        nvgRGBA(0, 0, 0, 178),
        dark ? nvgRGB(96, 98, 102) : nvgRGB(190, 195, 202),
    };
}

void shapeF(NVGcontext* vg, float x, float y, float w, float h, float radius) {
    nvgBeginPath(vg);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
}
void shape(NVGcontext* vg, Box b, float radius) {
    shapeF(vg, static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.w), static_cast<float>(b.h), radius);
}
void fillF(NVGcontext* vg, float x, float y, float w, float h, float radius, NVGcolor c) {
    if (w <= 0.f || h <= 0.f || c.a <= 0.004f) return;
    shapeF(vg, x, y, w, h, radius);
    nvgFillColor(vg, c);
    nvgFill(vg);
}
void fill(NVGcontext* vg, Box b, float radius, NVGcolor c) {
    fillF(vg, static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.w), static_cast<float>(b.h), radius, c);
}
void shade(NVGcontext* vg, Box b, int from, int to, float alpha = 1.f) {
    if (alpha <= 0.01f) return;
    shape(vg, b, 0);
    nvgFillPaint(vg, nvgLinearGradient(
        vg, b.x, b.y, b.x, b.bottom(),
        nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(from * alpha))),
        nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(to * alpha)))));
    nvgFill(vg);
}
void stroke(NVGcontext* vg, NVGcolor c, float w) {
    if (c.a <= 0.004f) return;
    nvgStrokeColor(vg, c);
    nvgStrokeWidth(vg, w);
    nvgStroke(vg);
}
void mark(NVGcontext* vg, Box b, NVGcolor c, char type) {
    if (c.a <= 0.004f) return;
    const float x = static_cast<float>(b.middle()), y = b.y + b.h * 0.5f;
    nvgSave(vg);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    nvgBeginPath(vg);
    if (type == '<') {
        nvgMoveTo(vg, x + 4.f, y - 8.f); nvgLineTo(vg, x - 4.f, y); nvgLineTo(vg, x + 4.f, y + 8.f);
    } else if (type == '>') {
        nvgMoveTo(vg, x - 3.f, y - 6.f); nvgLineTo(vg, x + 3.f, y); nvgLineTo(vg, x - 3.f, y + 6.f);
    } else if (type == 'v') {
        nvgMoveTo(vg, x - 7.f, y); nvgLineTo(vg, x - 2.f, y + 5.f); nvgLineTo(vg, x + 8.f, y - 5.f);
    } else {
        nvgMoveTo(vg, x - 7.f, y - 7.f); nvgLineTo(vg, x + 7.f, y + 7.f);
        nvgMoveTo(vg, x + 7.f, y - 7.f); nvgLineTo(vg, x - 7.f, y + 7.f);
    }
    stroke(vg, c, 2.5f);
    nvgRestore(vg);
}

int setupFont(NVGcontext* vg, float size) {
    static NVGcontext* cachedVg = nullptr;
    static int cachedFont = -1;
    if (vg != cachedVg) {
        cachedVg = vg;
        cachedFont = nvgFindFont(vg, "zh-Hans");
    }
    if (cachedFont >= 0) nvgFontFaceId(vg, cachedFont);
    else nvgFontFace(vg, "regular");
    nvgFontSize(vg, size);
    return cachedFont;
}

float measureText(NVGcontext* vg, float size, std::string_view word) {
    if (word.empty()) return 0.f;
    setupFont(vg, size);
    return nvgTextBounds(vg, 0, 0, word.data(), word.data() + word.size(), nullptr);
}

void text(NVGcontext* vg, float x, float y, float size, NVGcolor c, std::string_view word,
          int width = 0, int align = NVG_ALIGN_LEFT, bool truncate = false) {
    if (word.empty() || c.a <= 0.004f) return;
    nvgSave(vg);
    setupFont(vg, size);
    nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, c);
    const float left = align == NVG_ALIGN_RIGHT ? x - width : align == NVG_ALIGN_CENTER ? x - width * 0.5f : x;
    if (width) nvgIntersectScissor(vg, left, y - size, static_cast<float>(width), size * 2.f);
    const char* start = word.data();
    const char* end = start + word.size();
    // UTF-8 safe ellipsis for the filename only, without drawing over the gear.
    if (truncate && align == NVG_ALIGN_LEFT && width > 0 &&
        nvgTextBounds(vg, 0, 0, start, end, nullptr) > width) {
        constexpr char ellipsis[] = "…";
        const float budget = width - nvgTextBounds(vg, 0, 0, ellipsis, nullptr, nullptr) - 2.f;
        int lo = 0, hi = static_cast<int>(word.size());
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            int boundary = mid;
            while (boundary > 0 && (static_cast<unsigned char>(start[boundary]) & 0xc0) == 0x80) --boundary;
            if (nvgTextBounds(vg, 0, 0, start, start + boundary, nullptr) <= budget) lo = mid;
            else hi = mid;
        }
        while (lo > 0 && (static_cast<unsigned char>(start[lo]) & 0xc0) == 0x80) --lo;
        const float advance = lo > 0 ? nvgText(vg, x, y, start, start + lo) : x;
        nvgText(vg, advance, y, ellipsis, nullptr);
    } else nvgText(vg, x, y, start, end);
    nvgRestore(vg);
}
std::string timeText(double time) {
    const int s = static_cast<int>(std::clamp(std::isfinite(time) ? time : 0., 0., 3599999.));
    char value[24]{};
    if (s >= 3600) std::snprintf(value, sizeof(value), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(value, sizeof(value), "%02d:%02d", s / 60, s % 60);
    return value;
}
std::string speedText(double speed) {
    char value[20]{};
    std::snprintf(value, sizeof(value), "%.3g×", speed);
    return value;
}
std::string decimal(double d, int digits = 1) {
    char value[32]{};
    std::snprintf(value, sizeof(value), "%.*f", digits, d);
    return value;
}
std::string number(std::optional<std::uint64_t> count) { return count ? std::to_string(*count) : "—"; }
std::string cacheText(const View& v, int i) {
    auto tune = v.tuning;
    tune.cacheChoice = i;
    return v.nextMode == PlaybackMode::Wiliwili && !i ? "关闭" : std::to_string(tune.forwardMiB(v.nextMode)) + " MiB";
}
std::string trackName(const PlaybackStatus::Track& track) {
    std::string label;
    if (!track.language.empty()) label = track.language;
    if (!track.title.empty() && track.title != track.language) {
        if (!label.empty()) label += " · ";
        label += track.title;
    }
    return label.empty() ? "轨道 " + std::to_string(track.id) : label + " · " + std::to_string(track.id);
}
const char* panelTitle(Modal m) {
    switch (m) {
        case Modal::WiliQuality: return "画质";
        case Modal::WiliSpeed: return "播放倍速";
        case Modal::WiliPlaylist: return "播放列表 · 当前目录页";
        case Modal::WiliAudio: return "音频轨道";
        case Modal::WiliSubtitle: return "字幕轨道";
        case Modal::WiliAspect: return "画面比例";
        case Modal::WiliCache: return "解码缓存 · 下次播放";
        default: return "";
    }
}
std::string itemText(const View& v, int row) {
    switch (v.modal) {
        case Modal::WiliQuality: return hlsLabel(v.cloudQualities.at(row));
        case Modal::WiliSpeed: return speedText(PlaybackSpeeds[row]);
        case Modal::WiliAspect: return AspectLabels[row];
        case Modal::WiliCache: return cacheText(v, row);
        case Modal::WiliAudio: return trackName(v.playback->audioTracks[row]);
        case Modal::WiliSubtitle: return row ? trackName(v.playback->subtitleTracks[row - 1]) : "关闭字幕";
        case Modal::WiliPlaylist: {
            const auto idx = v.wili.playlist[row];
            if (v.page && idx < v.page->entries.size()) return v.page->entries[idx].name;
            return {};
        }
        default: return {};
    }
}
std::string settingValue(const View& v, int row) {
    const auto track = [&](bool sub) -> std::string {
        if (!v.playback) return "—";
        const auto& p = *v.playback;
        const auto& tracks = sub ? p.subtitleTracks : p.audioTracks;
        for (std::size_t i = 0, n = sub ? p.subtitleCount : p.audioCount; i < n; ++i)
            if (tracks[i].id == (sub ? p.subtitleId : p.audioId)) return trackName(tracks[i]);
        return sub ? (p.loaded && !p.subtitleCount ? "无内封字幕" : "关闭") : p.audioCount ? "自动" : "无";
    };
    switch (row) {
        case Subtitle: return track(true);
        case Audio: return track(false);
        case Aspect: return AspectLabels[static_cast<int>(v.aspect)];
        case Mirror: return v.mirror ? "开启" : "关闭";
        case LowDecode: return v.tuning.lowQualityDecode ? "开启" : "关闭";
        case Hardware: return v.tryHardware ? "自动（优先硬解）" : "关闭";
        case Cache: return cacheText(v, v.tuning.cacheChoice);
        case AutoHide: return keepControls(v) ? "关闭" : "开启";
        case Diagnostics: return {};
        default: return {};
    }
}

void profile(NVGcontext* vg, const View& v, const Colors& c, float anim) {
    const float ease = easeOutCubic(anim);
    if (ease <= 0.01f) return;
    const auto& d = v.report;
    const auto white = withAlpha(nvgRGB(255, 255, 255), ease);
    const auto lightGray = withAlpha(nvgRGB(205, 210, 218), ease);
    const auto accent = withAlpha(c.accent, ease);

    nvgSave(vg);
    nvgTranslate(vg, -18.f * (1.f - ease), 0.f);
    drawWiliShadow(vg, Profile.x, Profile.y, Profile.w, Profile.h, 8.f, ease, 16.f, 10.f, 0.35f);
    fill(vg, Profile, 8.f, nvgRGBA(24, 26, 30, static_cast<unsigned char>(std::lround(212 * ease))));
    shape(vg, Profile, 8.f);
    stroke(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(std::lround(28 * ease))), 1.f);
    drawWiliSectionBar(vg, Profile.x + 10.f, Profile.y + 11.f, 18.f, c.accent, ease);
    text(vg, Profile.x + 22, Profile.y + 20, 16, white, "播放诊断");
    mark(vg, ProfileClose, white, 'x');
    fillF(vg, Profile.x + 10.f, Profile.y + 37.f, Profile.w - 20.f, 1.f, 0.f,
          nvgRGBA(255, 255, 255, static_cast<unsigned char>(std::lround(24 * ease))));
    int y = Profile.y + 52;
    const auto group = [&](const char* title) {
        text(vg, Profile.x + 12, y, 13, accent, title);
        y += 17;
    };
    const auto row = [&](const char* name, std::string value) {
        text(vg, Profile.x + 24, y, 12, white, name, 125);
        text(vg, Profile.x + 154, y, 12, lightGray, value, Profile.w - 165);
        y += 17;
    };
    const auto activeRate = d.io.liveMbps();
    const auto liveBps = effectiveLiveSpeed(v);
    std::string netStr = "—";
    if (activeRate && d.io.liveMBps)
        netStr = decimal(*activeRate) + " Mbps / " + decimal(*d.io.liveMBps, 2) + " MB/s";
    else if (liveBps > 0)
        netStr = formatNetSpeed(liveBps);
    group("文件");
    row("容器 / 播放源", (d.formats.container.empty() ? "—" : d.formats.container) + std::string(" / ") +
        (v.mediaKind == PreviewKind::Audio ? "音频" : hlsLabel(v.cloudSource)));
    row("实时网速", netStr);
    row("缓存 / 首帧", (d.cacheSeconds ? decimal(*d.cacheSeconds) + " s" : "—") + std::string(" / ") +
        (d.firstFrameUs ? std::to_string(*d.firstFrameUs / 1000) + " ms" : "—"));
    group("视频");
    row("分辨率 / 帧率", (d.width > 0 ? std::to_string(d.width) + "×" + std::to_string(d.height) : "—") +
        std::string(" / 源 ") + (d.sourceFps ? decimal(*d.sourceFps) : "—") + " / 实际 " +
        (d.pictures ? decimal(d.pictures->fps) : "—") + " FPS");
    row("解码 / 渲染", actualDecoderLabel(d.audioOnly, d.formats) + " / " + renderBackendName(d.backend));
    row("编码 / 像素格式", (d.formats.video.empty() ? "—" : d.formats.video) + std::string(" / ") +
        (d.formats.pixel.empty() ? "—" : d.formats.pixel));
    row("丢帧：解码 / 输出", number(d.decoderDrops) + " / " + number(d.outputDrops));
    row("音画差 / 最长换帧", (d.avSync ? decimal(*d.avSync * 1000., 2) + " ms" : "—") + std::string(" / ") +
        (d.pictures ? std::to_string(d.pictures->longestGap / 1000) + " ms" : "—"));
    group("音频");
    row("编码 / 采样率", (d.formats.audio.empty() ? "—" : d.formats.audio) + std::string(" / ") +
        (d.audioHz > 0 ? decimal(d.audioHz / 1000.) + " kHz" : "—"));
    if (d.failure) row("播放错误", explain(d.failure));
    text(vg, Profile.x + Profile.w - 12, Profile.bottom() - 14, 12, lightGray, "− / B  关闭", 108, NVG_ALIGN_RIGHT);
    nvgRestore(vg);
}

void drawSettings(NVGcontext* vg, const View& v, ThemeMode theme, const Colors& c,
                  std::uint64_t timeMs, float anim, float focusY) {
    const float ease = easeOutCubic(anim);
    if (ease <= 0.01f) return;
    fill(vg, Stage, 0, withAlpha(c.backdrop, ease));

    const float slideX = RightSheet.w * (1.f - ease);
    nvgSave(vg);
    nvgTranslate(vg, slideX, 0.f);
    drawWiliShadow(vg, RightSheet.x, RightSheet.y, RightSheet.w, RightSheet.h, 0.f, ease, 24.f, 16.f, 0.42f);
    fill(vg, RightSheet, 0, c.bg);
    fillF(vg, RightSheet.x, 0.f, 1.f, static_cast<float>(RightSheet.h), 0.f, c.separator);
    fillF(vg, RightSheet.x + 20.f, 62.f, RightSheet.w - 40.f, 1.f, 0.f, c.separator);
    text(vg, RightSheet.x + 24, 33, 24, c.text, "播放设置");
    mark(vg, Close, c.text, 'x');

    // Wiliwili / Borealis section headers with left accent bar.
    drawWiliSectionBar(vg, 850.f, 80.f, 20.f, c.accent, ease);
    text(vg, 864, 90, 17, c.dim, "字幕和音轨");
    drawWiliSectionBar(vg, 850.f, 224.f, 20.f, c.accent, ease);
    text(vg, 864, 234, 17, c.dim, "通用设置");

    // Gliding wiliwili highlight background + breathing focus border.
    const auto activeBox = settingRow(std::clamp(v.wili.settingsRow, 0, SettingsCount - 1));
    const float hlY = focusY >= 0.f ? focusY : static_cast<float>(activeBox.y);
    drawWiliHighlight(vg, static_cast<float>(activeBox.x), hlY + 2.f,
                      static_cast<float>(activeBox.w), static_cast<float>(activeBox.h - 4),
                      theme, 7.f, timeMs, ease, true, 3.2f);

    for (int i = 0; i < SettingsCount; ++i) {
        const auto b = settingRow(i);
        if (i != v.wili.settingsRow && i != 0 && i != Aspect)
            fillF(vg, b.x + 12.f, static_cast<float>(b.y), b.w - 24.f, 1.f, 0.f, withAlpha(c.separator, 0.65f));
        const bool later = i >= LowDecode && i <= Cache;
        const bool focused = i == v.wili.settingsRow;
        text(vg, b.x + 14, b.y + (later ? 20 : 28), 19, focused ? c.text : c.text, SettingsLabels[i], 190);
        if (later) text(vg, b.x + 14, b.y + 41, 12, c.dim, "下次播放生效", 150);

        const bool isToggle = (i == Mirror || i == LowDecode || i == Hardware || i == AutoHide);
        if (isToggle) {
            const bool on = i == Mirror ? v.mirror :
                            i == LowDecode ? v.tuning.lowQualityDecode :
                            i == Hardware ? v.tryHardware : !keepControls(v);
            drawWiliToggle(vg, b.right() - 56.f, b.y + (b.h - 24.f) * 0.5f, 44.f, 24.f, on,
                           c.accent, c.toggleOff, ease);
            text(vg, b.right() - 66, b.y + 28, 14, on ? c.accent : c.dim,
                 i == Hardware ? (on ? "优先硬解" : "软解") : (on ? "开启" : "关闭"), 110, NVG_ALIGN_RIGHT);
        } else {
            auto value = settingValue(v, i);
            text(vg, b.right() - 28, b.y + 28, 16, c.accent, value, 172, NVG_ALIGN_RIGHT, true);
            mark(vg, {b.right() - 26, b.y, 24, b.h}, focused ? c.accent : c.dim, '>');
        }
    }
    fillF(vg, RightSheet.x + 20.f, 656.f, RightSheet.w - 40.f, 1.f, 0.f, c.separator);
    text(vg, 1243, 686, 15, c.dim, "A  选择     B  返回", 220, NVG_ALIGN_RIGHT);
    nvgRestore(vg);
}

void drawDropdown(NVGcontext* vg, const View& v, ThemeMode theme, const Colors& c,
                  std::uint64_t timeMs, float anim, float focusY) {
    const float ease = easeOutCubic(anim);
    if (ease <= 0.01f) return;
    fill(vg, Stage, 0, withAlpha(c.backdrop, ease));
    const int y = dropdownTop(v), count = itemCount(v), checked = selected(v), start = firstVisibleItem(v);
    const int sheetH = Height - y;
    const float slideY = sheetH * (1.f - ease);

    nvgSave(vg);
    nvgTranslate(vg, 0.f, slideY);
    drawWiliShadow(vg, 0.f, static_cast<float>(y), static_cast<float>(Width), static_cast<float>(sheetH),
                   14.f, ease, 24.f, 16.f, 0.42f);
    // Top-rounded wiliwili bottom sheet.
    nvgBeginPath(vg);
    nvgRoundedRectVarying(vg, 0.f, static_cast<float>(y), static_cast<float>(Width), static_cast<float>(sheetH),
                          14.f, 14.f, 0.f, 0.f);
    nvgFillColor(vg, c.bg);
    nvgFill(vg);

    drawWiliSectionBar(vg, 64.f, y + 26.f, 24.f, c.accent, ease);
    text(vg, 80, y + 38, 24, c.text, panelTitle(v.modal));
    fill(vg, {45, y + 72, Width - 90, 1}, 0, c.separator);
    mark(vg, dropdownClose(v), c.text, 'x');

    // Gliding Borealis focus highlight for the active row.
    const int visibleFocus = v.wili.row - start;
    if (count > 0 && visibleFocus >= 0 && visibleFocus < DropdownMaxRows) {
        const auto fb = dropdownRow(v, visibleFocus);
        const float hlY = focusY >= 0.f ? focusY : static_cast<float>(fb.y);
        drawWiliHighlight(vg, static_cast<float>(fb.x), hlY + 3.f,
                          static_cast<float>(fb.w), static_cast<float>(fb.h - 6),
                          theme, 8.f, timeMs, ease, true, 3.2f);
    }

    for (int i = 0; i < DropdownMaxRows && start + i < count; ++i) {
        const int row = start + i;
        const auto b = dropdownRow(v, i);
        if (row != v.wili.row)
            fillF(vg, b.x + 14.f, static_cast<float>(b.y + b.h - 1), b.w - 28.f, 1.f, 0.f, withAlpha(c.separator, 0.65f));
        text(vg, b.x + 24, b.y + 30, 20, row == checked ? c.accent : c.text, itemText(v, row), b.w - 86,
             NVG_ALIGN_LEFT, true);
        if (row == checked) mark(vg, {b.right() - 57, b.y, 48, b.h}, c.accent, 'v');
    }
    if (count > DropdownMaxRows) {
        constexpr int tracked = DropdownRowH * DropdownMaxRows;
        const int thumb = std::max(28, tracked * DropdownMaxRows / count);
        const int offset = (tracked - thumb) * start / (count - DropdownMaxRows);
        fill(vg, {1062, y + 110, 4, tracked}, 2, c.separator);
        fill(vg, {1062, y + 110 + offset, 4, thumb}, 2, c.accent);
    }
#if defined(QDNX_CLOUD_QUALITY_UI)
    if (v.modal == Modal::WiliQuality) {
        if (v.cloudChecking || count == 1 || v.cloudIssue.problem)
            text(vg, 232, Height - 22, 15, c.dim,
                 v.cloudChecking ? "正在获取可用画质…" : hlsLookupText(v.cloudIssue), 797);
        if (canRetryQuality(v)) {
            fill(vg, QualityRetry, 7, c.focusBack);
            shape(vg, QualityRetry, 7);
            stroke(vg, withAlpha(c.focus, 0.8f), 1.5f);
            text(vg, QualityRetry.middle(), QualityRetry.y + QualityRetry.h / 2, 16, c.accent,
                 "X  重新查询", QualityRetry.w - 12, NVG_ALIGN_CENTER);
        }
    }
#endif
    nvgRestore(vg);
}

} // namespace

void Overlay::icon(NVGcontext* vg, int id, float x, float y, float size, float alpha) {
    if (alpha <= 0.004f) return;
    auto& image = images_[id];
    if (!image) {
        const auto& bytes = icons[id];
        image = nvgCreateImageMem(vg, 0, const_cast<unsigned char*>(bytes.data), bytes.length);
        if (image <= 0) image = -1; // Do not retry a failed texture allocation every UI frame.
    }
    if (image <= 0) return;
    shapeF(vg, x - size * 0.5f, y - size * 0.5f, size, size, 0.f);
    nvgFillPaint(vg, nvgImagePattern(vg, x - size * 0.5f, y - size * 0.5f, size, size, 0.f, image, clamp01(alpha)));
    nvgFill(vg);
}
void Overlay::release(NVGcontext* vg) {
    if (vg) for (int image : images_) if (image > 0) nvgDeleteImage(vg, image);
    images_.fill(0);
}
void Overlay::resetAnimations() {
    clock_.reset();
    headerAnim_ = footerAnim_ = 1.f;
    lockAnim_ = loadingAnim_ = settingsAnim_ = dropdownAnim_ = volumeAnim_ = diagAnim_ = fallbackAnim_ = 0.f;
    settingsRowY_ = dropdownRowY_ = -1.f;
    lastDropdown_ = Modal::None;
    focusInit_ = false;
    seekScale_ = 1.f;
    cachedSpeed_ = 0;
}

void Overlay::draw(NVGcontext* vg, const View& v, ThemeMode theme, std::uint64_t timeMs) {
    const float dt = clock_.tick(timeMs);
    const auto c = colors(theme);
    const auto white = nvgRGB(255, 255, 255);
    const auto* p = v.playback;
    const bool loading = busy(v);
    const bool loadingNow = loading || (p && playbackNotice(*p, v.cancelling).text == "加载中");

    // Advance smooth wiliwili / Borealis transitions.
    const bool showHeader = !v.wili.locked && (v.controls || loading || (p && p->error));
    const bool showFooter = !loading && p && v.controls && !v.wili.locked;
    const bool showLock = visible(v, Control::Lock);
    const bool showSettings = v.modal == Modal::WiliSettings;
    const bool showDropdown = dropdown(v.modal);
    const bool showVolume = v.modal == Modal::WiliVolume;
    const bool showDiag = v.modal == Modal::PlaybackDiag;

    headerAnim_ = stepLinear(headerAnim_, showHeader ? 1.f : 0.f, dt, 180.f);
    footerAnim_ = stepLinear(footerAnim_, showFooter ? 1.f : 0.f, dt, 180.f);
    lockAnim_ = stepLinear(lockAnim_, showLock ? 1.f : 0.f, dt, 160.f);
    loadingAnim_ = stepLinear(loadingAnim_, loadingNow ? 1.f : 0.f, dt, 140.f);
    settingsAnim_ = stepLinear(settingsAnim_, showSettings ? 1.f : 0.f, dt, 200.f);
    volumeAnim_ = stepLinear(volumeAnim_, showVolume ? 1.f : 0.f, dt, 150.f);
    diagAnim_ = stepLinear(diagAnim_, showDiag ? 1.f : 0.f, dt, 160.f);
    volumeDisplay_ = approach(volumeDisplay_, static_cast<float>(v.wili.volume), dt, 45.f);

    if (showDropdown) {
        if (lastDropdown_ != v.modal) {
            lastDropdown_ = v.modal;
            dropdownAnim_ = 0.f;
            dropdownRowY_ = -1.f;
        }
        dropdownAnim_ = stepLinear(dropdownAnim_, 1.f, dt, 200.f);
        const int vis = v.wili.row - firstVisibleItem(v);
        if (itemCount(v) > 0 && vis >= 0 && vis < DropdownMaxRows) {
            const float targetY = static_cast<float>(dropdownRow(v, vis).y);
            dropdownRowY_ = dropdownRowY_ < 0.f ? targetY : approach(dropdownRowY_, targetY, dt, 42.f);
        }
    } else {
        lastDropdown_ = Modal::None;
        dropdownAnim_ = 0.f;
        dropdownRowY_ = -1.f;
    }

    if (showSettings) {
        const float targetY = static_cast<float>(settingRow(std::clamp(v.wili.settingsRow, 0, SettingsCount - 1)).y);
        settingsRowY_ = settingsRowY_ < 0.f ? targetY : approach(settingsRowY_, targetY, dt, 42.f);
    } else if (settingsAnim_ <= 0.01f) {
        settingsRowY_ = -1.f;
    }

    const bool seekActive = v.scrubFraction.has_value() ||
        (v.modal == Modal::None && v.wili.focusVisible && v.wili.focus == Control::Seek);
    seekScale_ = approach(seekScale_, seekActive ? 1.24f : 1.f, dt, 55.f);

#if defined(QDNX_CLOUD_QUALITY_UI)
    const bool showFallback = v.cloudFallbackNotice && p && p->ready() && !p->error && !loading;
    fallbackAnim_ = stepLinear(fallbackAnim_, showFallback ? 1.f : 0.f, dt, 180.f);
#endif

    // Audio-only playback stage with gentle breathing ambient pulse.
    if (p && p->audioOnly && !loading) {
        const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(timeMs % 3200ULL) / 3200.f * 6.2831853f);
        const NVGpaint glow = nvgRadialGradient(
            vg, 640.f, 258.f, 18.f, 92.f + 16.f * pulse,
            withAlpha(c.accent, 0.24f + 0.08f * pulse), nvgRGBAf(c.accent.r, c.accent.g, c.accent.b, 0.f));
        nvgBeginPath(vg);
        nvgCircle(vg, 640.f, 258.f, 110.f);
        nvgFillPaint(vg, glow);
        nvgFill(vg);
        text(vg, 640, 258, 78, nvgRGB(235, 240, 245), "♪", 160, NVG_ALIGN_CENTER);
        text(vg, 640, 341, 28, white, p->title.empty() ? v.mediaTitle : p->title, 1100, NVG_ALIGN_CENTER);
        text(vg, 640, 385, 18, nvgRGB(198, 198, 198), p->artist, 840, NVG_ALIGN_CENTER);
    }

    const auto controlIcon = [&](Control ctrl, int id, float size, float alpha = 1.f) {
        const auto b = controlBox(ctrl);
        icon(vg, id, static_cast<float>(b.middle()), b.y + b.h * 0.5f, size, alpha);
    };
    const auto controlText = [&](Control ctrl, std::string word, float alpha) {
        const auto b = controlBox(ctrl);
        text(vg, b.middle(), b.y + b.h / 2, 17, withAlpha(white, alpha), word, b.w, NVG_ALIGN_CENTER);
    };

    // Animated wiliwili Top OSD Header (smooth fade + vertical slide).
    if (headerAnim_ > 0.01f) {
        const float hEase = easeOutCubic(headerAnim_);
        nvgSave(vg);
        nvgTranslate(vg, 0.f, -18.f * (1.f - hEase));
        shade(vg, Header, 212, 0, hEase);
        mark(vg, controlBox(Control::Back), withAlpha(white, hEase), '<');
        text(vg, 20, 41, 20, withAlpha(white, hEase), v.mediaTitle, 1120, NVG_ALIGN_LEFT, true);
        if (visible(v, Control::Settings)) controlIcon(Control::Settings, SettingsIcon, 30.f, hEase);
        nvgRestore(vg);
    }

    // Animated wiliwili Bottom OSD Footer (smooth fade + vertical slide).
    if (footerAnim_ > 0.01f && p) {
        const float fEase = easeOutCubic(footerAnim_);
        nvgSave(vg);
        nvgTranslate(vg, 0.f, 22.f * (1.f - fEase));
        shade(vg, Footer, 0, 245, fEase);
        controlIcon(Control::Play, (p->ended || p->eof) ? ReplayIcon : p->paused || !p->loaded ? PlayIcon : PauseIcon,
                    100.f, (enabled(v, Control::Play) ? 1.f : .45f) * fEase);
        const auto pos = [&](double t) {
            const double portion = progress(t, p->duration);
            return static_cast<int>(std::lround(portion * SeekRail.w));
        };
        fill(vg, SeekRail, 3.5f, withAlpha(c.rail, 0.72f * fEase));
        for (std::size_t i = 0; i < p->cached.count; ++i) {
            const auto& cache = p->cached.items[i];
            const int x = pos(cache.start), end = pos(cache.end);
            fill(vg, {SeekRail.x + x, SeekRail.y, end - x, SeekRail.h}, 3.5f, withAlpha(nvgRGB(205, 205, 205), 0.85f * fEase));
        }
        const auto preview = v.scrubFraction ? *v.scrubFraction * p->duration : p->seekTarget.value_or(p->position);
        const int played = pos(preview);
        fill(vg, {SeekRail.x, SeekRail.y, played, SeekRail.h}, 3.5f, withAlpha(c.accent, fEase));
        if (p->seekable)
            icon(vg, ThumbIcon, static_cast<float>(SeekRail.x + played), SeekRail.y + SeekRail.h * 0.5f,
                 44.f * seekScale_, fEase);
        text(vg, 220, 685, 18, withAlpha(white, fEase), timeText(preview), 100, NVG_ALIGN_RIGHT);
        text(vg, 230, 685, 18, withAlpha(white, 0.7f * fEase), "/");
        text(vg, 245, 685, 18, withAlpha(white, 0.85f * fEase), timeText(p->duration), 100);
        if (v.scrubFraction) {
            const int x = std::clamp(SeekRail.x + played, SeekRail.x + 46, SeekRail.right() - 46);
            drawWiliShadow(vg, x - 44.f, 567.f, 88.f, 30.f, 6.f, fEase, 10.f, 6.f, 0.35f);
            fill(vg, {x - 44, 567, 88, 30}, 6, withAlpha(nvgRGBA(48, 48, 48, 196), fEase));
            text(vg, x, 582, 16, withAlpha(white, fEase), timeText(preview), 84, NVG_ALIGN_CENTER);
            if (v.wili.controllerScrub)
                text(vg, 380, 685, 15, withAlpha(white, 0.9f * fEase), "← →  调整    A  跳转    B  取消", 490);
        }
        controlIcon(Control::Volume, v.wili.volume ? VolumeIcon : MuteIcon, 30.f, fEase);
        if (visible(v, Control::Quality)) controlText(Control::Quality, hlsLabel(v.cloudSource), fEase);
        controlText(Control::Speed, std::abs(p->speed - 1.) < .001 ? "倍速" : speedText(p->speed), fEase);
        if (visible(v, Control::Playlist)) controlText(Control::Playlist, p->audioOnly ? "列表" : "选集", fEase);
        if (visible(v, Control::Fullscreen))
            controlIcon(Control::Fullscreen, v.fullscreen ? WindowIcon : FullscreenIcon, 30.f, fEase);
        nvgRestore(vg);
    }

    // Animated Lock button.
    if (lockAnim_ > 0.01f) {
        const float lEase = easeOutCubic(lockAnim_);
        const auto lb = controlBox(Control::Lock);
        fill(vg, lb, 10, withAlpha(nvgRGBA(48, 48, 48, 172), lEase));
        controlIcon(Control::Lock, v.wili.locked ? LockIcon : UnlockIcon, 24.f, lEase);
    }

    // Gliding Borealis breathing focus outline across active OSD controls.
    if (v.modal == Modal::None && v.wili.focusVisible && enabled(v, v.wili.focus)) {
        auto b = controlBox(v.wili.focus);
        const bool small = v.wili.focus == Control::Speed || v.wili.focus == Control::Playlist || v.wili.focus == Control::Quality;
        if (v.wili.focus == Control::Seek && p) {
            const double fraction = v.scrubFraction.value_or(progress(p->position, p->duration));
            const int x = SeekRail.x + static_cast<int>(std::lround(std::clamp(fraction, 0., 1.) * SeekRail.w));
            b = {x - 29, 601, 58, 58};
        } else if (small) { b.x += 2; b.y += 11; b.w -= 4; b.h -= 22; }
        else if (v.wili.focus != Control::Play && v.wili.focus != Control::Lock) { b.x += 6; b.y += 6; b.w -= 12; b.h -= 12; }
        const float targetR = small || v.wili.focus == Control::Lock ? 8.f : b.h * 0.5f;
        if (!focusInit_) {
            focusX_ = static_cast<float>(b.x);
            focusY_ = static_cast<float>(b.y);
            focusW_ = static_cast<float>(b.w);
            focusH_ = static_cast<float>(b.h);
            focusR_ = targetR;
            focusInit_ = true;
        } else {
            focusX_ = approach(focusX_, static_cast<float>(b.x), dt, 42.f);
            focusY_ = approach(focusY_, static_cast<float>(b.y), dt, 42.f);
            focusW_ = approach(focusW_, static_cast<float>(b.w), dt, 42.f);
            focusH_ = approach(focusH_, static_cast<float>(b.h), dt, 42.f);
            focusR_ = approach(focusR_, targetR, dt, 42.f);
        }
        const float focusAlpha = v.wili.focus == Control::Lock ? easeOutCubic(lockAnim_) :
                                 (v.wili.focus == Control::Back || v.wili.focus == Control::Settings) ?
                                     easeOutCubic(headerAnim_) : easeOutCubic(footerAnim_);
        drawWiliHighlight(vg, focusX_, focusY_, focusW_, focusH_, theme, focusR_, timeMs, focusAlpha, false, 3.2f);
    } else {
        focusInit_ = false;
    }

    // Wiliwili centered ProgressSpinner + Live Network Speed pill (osd/center/box).
    if (loadingNow) {
        const auto bps = effectiveLiveSpeed(v);
        cachedSpeed_ = bps;
        if (v.cancelling) cachedLoadingPrefix_ = "正在返回网盘…";
        else if (p && p->loaded && p->buffering) cachedLoadingPrefix_ = "正在缓冲";
        else if (p && (p->seeking || p->seekTarget)) cachedLoadingPrefix_ = "正在跳转";
        else cachedLoadingPrefix_ = "加载中";
    }
    if (loadingAnim_ > 0.01f) {
        const float lEase = easeOutCubic(loadingAnim_);
        const bool showSpinner = !v.cancelling;
        if (showSpinner) {
            // Subtle dark radial halo behind spinner for high contrast on bright video frames.
            const NVGpaint halo = nvgRadialGradient(
                vg, 640.f, 342.f, 10.f, 66.f,
                nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(118 * lEase))),
                nvgRGBA(0, 0, 0, 0));
            nvgBeginPath(vg);
            nvgCircle(vg, 640.f, 342.f, 66.f);
            nvgFillPaint(vg, halo);
            nvgFill(vg);
            drawWiliSpinner(vg, 640.f, 342.f, 88.f, timeMs, white, lEase, true);
        }
        const std::string pillText = v.cancelling ? cachedLoadingPrefix_ :
            (cachedLoadingPrefix_ + "  ·  " + formatNetSpeed(cachedSpeed_));
        const float textW = measureText(vg, 16.f, pillText);
        const float pillW = std::clamp(textW + 34.f, 136.f, 360.f);
        const float pillH = 34.f;
        const float pillX = 640.f - pillW * 0.5f;
        const float pillY = showSpinner ? 400.f : 344.f;
        drawWiliShadow(vg, pillX, pillY, pillW, pillH, 6.f, lEase, 12.f, 8.f, 0.32f);
        fillF(vg, pillX, pillY, pillW, pillH, 6.f,
              nvgRGBA(48, 48, 48, static_cast<unsigned char>(std::lround(176 * lEase))));
        shapeF(vg, pillX, pillY, pillW, pillH, 6.f);
        stroke(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(std::lround(32 * lEase))), 1.f);
        text(vg, 640.f, pillY + pillH * 0.5f, 16.f, withAlpha(white, lEase), pillText,
             static_cast<int>(pillW - 12.f), NVG_ALIGN_CENTER);
    } else if (p && (p->error || p->ended || p->eof)) {
        const Box box{375, 314, 530, p->error ? 88 : 63};
        drawWiliShadow(vg, box.x, box.y, box.w, box.h, 8.f, 1.f, 16.f, 10.f, 0.38f);
        fill(vg, box, 8.f, nvgRGBA(40, 42, 46, 212));
        shape(vg, box, 8.f);
        stroke(vg, nvgRGBA(255, 255, 255, 28), 1.f);
        text(vg, 640, 344, 21, white, p->error ? "播放中断" : "播放结束", 495, NVG_ALIGN_CENTER);
        if (p->error) text(vg, 640, 374, 15, nvgRGB(220, 224, 232), explain(p->error), 500, NVG_ALIGN_CENTER);
    }

#if defined(QDNX_CLOUD_QUALITY_UI)
    if (fallbackAnim_ > 0.01f) {
        const float fb = easeOutCubic(fallbackAnim_);
        nvgSave(vg);
        nvgTranslate(vg, 0.f, -10.f * (1.f - fb));
        fill(vg, {483, 86, 314, 34}, 6, withAlpha(nvgRGBA(48, 48, 48, 176), fb));
        text(vg, 640, 103, 16, withAlpha(white, fb), "转码流不可用，已回到原画", 290, NVG_ALIGN_CENTER);
        nvgRestore(vg);
    }
#endif

    // Modals with smooth wiliwili slide & fade animations.
    if (settingsAnim_ > 0.01f) drawSettings(vg, v, theme, c, timeMs, settingsAnim_, settingsRowY_);
    if (showDropdown && dropdownAnim_ > 0.01f) drawDropdown(vg, v, theme, c, timeMs, dropdownAnim_, dropdownRowY_);
    if (diagAnim_ > 0.01f) profile(vg, v, c, diagAnim_);
    if (volumeAnim_ > 0.01f) {
        const float vEase = easeOutCubic(volumeAnim_);
        nvgSave(vg);
        nvgTranslate(vg, 0.f, 12.f * (1.f - vEase));
        drawWiliShadow(vg, VolumePanel.x, VolumePanel.y, VolumePanel.w, VolumePanel.h, 10.f, vEase, 14.f, 8.f, 0.35f);
        fill(vg, VolumePanel, 10, withAlpha(nvgRGBA(42, 44, 48, 228), vEase));
        shape(vg, VolumePanel, 10);
        stroke(vg, withAlpha(nvgRGBA(255, 255, 255, 36), vEase), 1.f);
        fill(vg, VolumeRail, 3.5f, withAlpha(c.rail, 0.75f * vEase));
        const float fillW = VolumeRail.w * std::clamp(volumeDisplay_, 0.f, 100.f) / 100.f;
        fillF(vg, static_cast<float>(VolumeRail.x), static_cast<float>(VolumeRail.y), fillW,
              static_cast<float>(VolumeRail.h), 3.5f, withAlpha(c.accent, vEase));
        icon(vg, ThumbIcon, VolumeRail.x + fillW, VolumeRail.y + 3.5f, 35.f, vEase);
        text(vg, 1177, VolumePanel.y + 30, 17, withAlpha(white, vEase),
             std::to_string(v.wili.volume) + "%", 47, NVG_ALIGN_RIGHT);
        nvgRestore(vg);
    }
}

} // namespace qdnx::wiliui
#endif
