#pragma once

#include <cstdint>
#include <memory>

#include <borealis/core/audio.hpp>

#include "qdnx_input.hpp"
#include "qdnx_view.hpp"

namespace qdnx {

// Conflict-free Nintendo Switch UI sound engine (uses audout:u so it never
// collides with libmpv's ao=hos / audren:u renderer).
// Primary source: authentic Horizon OS qlaunch.bfsar (same 12 cues as Borealis/wiliwili).
// Automatic fallback: refined Switch-style 48 kHz procedural PCM when qlaunch is unavailable.
class UiSoundEngine {
public:
    UiSoundEngine();
    ~UiSoundEngine();
    UiSoundEngine(const UiSoundEngine&) = delete;
    UiSoundEngine& operator=(const UiSoundEngine&) = delete;

    void setEnabled(bool enabled);
    bool enabled() const;
    void play(brls::Sound sound, float pitch = 1.f);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct UiAudioSnapshot {
    Screen screen = Screen::Welcome;
    Modal modal = Modal::None;
    BrowserFocus browserFocus = BrowserFocus::Content;
    std::size_t depth = 0, cursor = 0;
    RecentArea recentArea = RecentArea::Videos;
    std::size_t recentVideoCursor = 0, recentOpenCursor = 0;
    int pageNumber = 0;
    bool working = false, cancelling = false;
    bool controls = true, fullscreen = false;
    bool scrubbing = false;
    int scrubBucket = -1;
    int configFocus = 0;
    int sortFocus = 0;
    FileSort fileSort{};
    int optionRow = 0, optionIndex = 0;
    int speedChoice = DefaultSpeedChoice;
    VideoAspect aspect = VideoAspect::Fit;
    bool mirror = false, tryHardware = true;
    bool lowQualityDecode = false;
    int cacheChoice = 0;
#if defined(QDNX_WILI_SETTINGS)
    SettingsTab settingsTab = SettingsTab::Playback;
    ThemeChoice themeChoice = ThemeChoice::System;
    bool settingsRail = false, keepVideoControls = false;
#endif
    bool uiSound = true;
#if defined(QDNX_WILI_OSD)
    wiliui::Control wiliFocus = wiliui::Control::Play;
    bool wiliFocusVisible = false, wiliLocked = false;
    int wiliRow = 0, wiliSettingsRow = 0, wiliVolume = 100;
#endif
#if defined(QDNX_CLOUD_QUALITY_UI)
    HlsGrade cloudGrade = HlsGrade::Original;
#endif
    bool hasPlayback = false, paused = false, playbackError = false;
    int audioId = 0, subtitleId = 0;
    int pdfPage = 0, pdfZoom = 0;
    std::size_t textTop = 0;

    static UiAudioSnapshot capture(const View& v);
};

// Maps state transitions and inputs to authentic Borealis / wiliwili brls::Sound cues.
void dispatchUiSound(UiSoundEngine& engine, const UiAudioSnapshot& before, const UiAudioSnapshot& after,
                     std::uint64_t down, std::uint64_t held, TouchAction touch, bool changed,
                     std::uint64_t nowMs, bool nameScrolled = false);

} // namespace qdnx
