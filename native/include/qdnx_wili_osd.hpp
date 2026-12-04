#pragma once

#if defined(QDNX_WILI_OSD)
#include <algorithm>
#include <cmath>
#include <iterator>

#include "qdnx_input.hpp"
#include "qdnx_layout.hpp"

namespace qdnx::wiliui {

// Based on wiliwili v1.6.0's video_view, player_setting and grid_dropdown.
// Renderer and input share these logical 1280×720 coordinates.
inline constexpr std::uint64_t AutoHideMs = 5000;
inline constexpr Box Stage{0, 0, Width, Height}, Header{0, 0, Width, 80}, Footer{0, 600, Width, 120};
inline constexpr Box SeekRail{150, 627, 1100, 7};
inline constexpr Box RightSheet{820, 0, 460, Height}, Close{1220, 10, 50, 50};
inline constexpr Box Profile{20, 90, 576, 310}, ProfileClose{548, 94, 44, 44};
inline constexpr Box VolumePanel{865, 533, 332, 60}, VolumeRail{884, 558, 260, 7};
inline constexpr Box QualityRetry{1054, 677, 194, 38};
inline constexpr int DropdownRowH = 60, DropdownMaxRows = 6;

enum Setting { Subtitle, Audio, Aspect, Mirror, LowDecode, Hardware, Cache, AutoHide, Diagnostics, SettingsCount };
inline constexpr const char* AspectLabels[]{"自动适配", "拉伸", "裁切填满", "4:3", "16:9"};
inline constexpr const char* SettingsLabels[]{"字幕轨道", "音频轨道", "画面比例", "水平镜像", "低画质解码",
    "硬件解码", "解码缓存", "控制条自动隐藏", "播放诊断"};

inline bool busy(const View& v) {
    return !v.playback || v.working || v.cancelling
#if defined(QDNX_CLOUD_QUALITY_UI)
        || v.cloudSwitching
#endif
        ;
}
inline bool playingVideo(const View& v) { return v.mediaKind != PreviewKind::Audio; }
#if defined(QDNX_CLOUD_QUALITY_UI)
inline bool canRetryQuality(const View& v) {
    return v.modal == Modal::WiliQuality && !busy(v) && v.cloudCanRetry && !v.cloudChecking;
}
#endif

constexpr Box controlBox(Control c) {
    switch (c) {
        case Control::Play: return {20, 600, 100, 100};
        case Control::Seek: return {121, 600, 1159, 56};
        case Control::Volume: return {970, 655, 60, 60};
        case Control::Quality: return {1030, 655, 64, 60};
        case Control::Speed: return {1094, 655, 56, 60};
        case Control::Playlist: return {1150, 655, 50, 60};
        case Control::Fullscreen: return {1200, 655, 60, 60};
        case Control::Lock: return {1210, 324, 50, 50};
        case Control::Settings: return {1210, 10, 60, 60};
        // The account provider has no casting API. Keep the original title
        // alignment and use the adjacent header slot for touch Back instead.
        case Control::Back: return {1150, 10, 60, 60};
        case Control::Count: return {};
    }
    return {};
}
inline bool canSeek(const View& v) {
    return !busy(v) && v.playback->seekable && !v.playback->ended && !v.playback->error &&
        std::isfinite(v.playback->duration) && v.playback->duration > 0.;
}
inline bool visible(const View& v, Control c) {
    if (v.wili.locked) return c == Control::Lock;
    if (c == Control::Back) return v.controls || busy(v) || (v.playback && v.playback->error);
    if (busy(v) || !v.controls) return false;
    if (c == Control::Quality || c == Control::Fullscreen) return playingVideo(v);
    if (c == Control::Playlist) return v.wili.playlist.size() > 1;
    return c != Control::Count;
}
inline bool enabled(const View& v, Control c) {
    if (!visible(v, c)) return false;
    if (c == Control::Seek) return canSeek(v);
    if (c == Control::Play || c == Control::Volume)
        return v.playback && !v.playback->error && (c == Control::Play || !v.playback->ended);
    return true;
}
inline bool dropdown(Modal m) {
    return m == Modal::WiliQuality || m == Modal::WiliSpeed || m == Modal::WiliPlaylist ||
        m == Modal::WiliAudio || m == Modal::WiliSubtitle || m == Modal::WiliAspect || m == Modal::WiliCache;
}
inline bool nested(Modal m) {
    return m == Modal::WiliAudio || m == Modal::WiliSubtitle || m == Modal::WiliAspect || m == Modal::WiliCache;
}
inline int itemCount(const View& v) {
    switch (v.modal) {
#if defined(QDNX_CLOUD_QUALITY_UI)
        case Modal::WiliQuality: return v.cloudQualities.options();
#else
        case Modal::WiliQuality: return 1;
#endif
        case Modal::WiliSpeed: return static_cast<int>(PlaybackSpeeds.size());
        case Modal::WiliPlaylist: return static_cast<int>(v.wili.playlist.size());
        case Modal::WiliAudio: return v.playback ? static_cast<int>(v.playback->audioCount) : 0;
        case Modal::WiliSubtitle: return v.playback ? static_cast<int>(v.playback->subtitleCount) + 1 : 1;
        case Modal::WiliAspect: return static_cast<int>(std::size(AspectLabels));
        case Modal::WiliCache: return cacheChoices(v.nextMode);
        default: return 0;
    }
}
inline int selected(const View& v) {
    switch (v.modal) {
#if defined(QDNX_CLOUD_QUALITY_UI)
        case Modal::WiliQuality: return v.cloudQualities.indexOf(v.cloudSource.grade);
#endif
        case Modal::WiliSpeed: return v.speedChoice;
        case Modal::WiliAspect: return static_cast<int>(v.aspect);
        case Modal::WiliCache: return v.tuning.cacheChoice;
        case Modal::WiliPlaylist:
            for (int i = 0, n = itemCount(v); i < n; ++i) if (v.wili.playlist[i] == v.cursor) return i;
            return 0;
        case Modal::WiliAudio: case Modal::WiliSubtitle: {
            if (!v.playback) return 0;
            const bool sub = v.modal == Modal::WiliSubtitle;
            const auto& ids = sub ? v.playback->subtitleTracks : v.playback->audioTracks;
            for (int i = 0, count = itemCount(v) - int(sub); i < count; ++i)
                if (ids[i].id == (sub ? v.playback->subtitleId : v.playback->audioId)) return i + int(sub);
            return sub ? 0 : -1;
        }
        default: return 0;
    }
}
inline int dropdownTop(const View& v) {
    return Height - std::min(525, 150 + DropdownRowH * std::max(1, itemCount(v)));
}
inline Box dropdownClose(const View& v) { return {Close.x, dropdownTop(v) + 10, Close.w, Close.h}; }
inline Box dropdownRow(const View& v, int visibleRow) {
    return {232, dropdownTop(v) + 110 + visibleRow * DropdownRowH, 816, DropdownRowH};
}
inline Box settingRow(int i) {
    return {850, (i <= Audio ? 104 : 252) + (i <= Audio ? i : i - Aspect) * 56, 394, 56};
}
inline int firstVisibleItem(const View& v) {
    return std::clamp(v.wili.top, 0, std::max(0, itemCount(v) - DropdownMaxRows));
}
inline void focusRow(View& v, int i) {
    v.wili.row = std::clamp(i, 0, std::max(0, itemCount(v) - 1));
    const int top = firstVisibleItem(v);
    v.wili.top = v.wili.row < top ? v.wili.row : v.wili.row >= top + DropdownMaxRows ?
        v.wili.row - DropdownMaxRows + 1 : top;
}
inline void enter(View& v) {
    v.screen = Screen::Video;
    v.modal = Modal::MediaOpening;
    v.fullscreen = v.controls = true;
    const int volume = v.wili.volume;
    v.wili = {};
    v.wili.volume = volume;
    v.playback = nullptr;
    v.video = {};
    v.scrubFraction.reset();
    v.speedChoice = DefaultSpeedChoice;
}
inline void returnToFiles(View& v, Screen target = Screen::Files) {
    v.screen = target;
    v.fullscreen = false;
    v.controls = true;
    v.playback = nullptr;
    v.video = {};
    v.scrubFraction.reset();
    v.modal = Modal::None;
    v.wili.playlist.clear();
}
inline bool keepControls(const View& v) {
#if defined(QDNX_WILI_SETTINGS)
    return v.keepVideoControls;
#else
    return false;
#endif
}
inline double fraction(Box rail, int x) { return std::clamp((x - rail.x) / double(rail.w), 0., 1.); }
inline double progress(double position, double duration) {
    return std::isfinite(position) && std::isfinite(duration) && duration > 0. ?
        std::clamp(position / duration, 0., 1.) : 0.;
}
inline bool shouldAutoHide(const View& v, std::uint64_t now, std::uint64_t deadline) {
    if (!v.controls || !v.fullscreen || v.modal != Modal::None || busy(v) || v.wili.locked ||
        now < deadline || v.scrubFraction || keepControls(v)) return false;
    const auto& p = *v.playback;
    return p.ready() && !p.paused && !p.ended && !p.eof && !p.error;
}

} // namespace qdnx::wiliui
#endif
