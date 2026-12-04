#pragma once

#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include "qdnx_playback.hpp"
#include "qdnx_features.hpp"
#include "qdnx_theme.hpp"
#include "qrcodegen.h"
#if defined(QDNX_SPEED_DIAG)
#include "qdnx_netdiag.hpp"
#endif
#if defined(QDNX_RANGE_DIAG)
#include "qdnx_rangediag.hpp"
#endif

namespace qdnx {

inline constexpr int Width = 1280, Height = 720;
inline constexpr int Visible = 7;
inline constexpr int RecentVideoVisible = 4;
inline constexpr int RecentOpenVisible = 4;
inline constexpr char Version[] = "0.5.0";

struct QrImage {
    static constexpr int Max = 20;
    std::array<std::uint8_t, qrcodegen_BUFFER_LEN_FOR_VERSION(Max)> data{};
    bool make(std::string_view address);
    bool active() const { return data[0] != 0; }
};

enum class Screen { Welcome, Preparing, Scan, Verify, Files, Recent, Profile, Preview, Video };
enum class BrowserFocus { Content, FilesTab, RecentTab, ProfileTab, Diagnostics, Settings };
enum class RecentArea { Videos, Opened };
enum class SettingsTab { Playback, Interface };
enum class ThemeChoice { System, Light, Dark };
constexpr ThemeMode selectedTheme(ThemeChoice choice, ThemeMode system) {
    return choice == ThemeChoice::Light ? ThemeMode::Light : choice == ThemeChoice::Dark ? ThemeMode::Dark : system;
}
constexpr int settingRows(SettingsTab) { return 3; }
enum class Modal {
    None, Save, Logout, ExitConfirm, Sort, ClearRecentVideos, RemoveRecentItem,
    Downloading, FileActions, MediaOpening, Remember, DiscardSaved, VideoOptions, PlaybackDiag, PlayerConfig,
    WiliSettings, WiliQuality, WiliSpeed, WiliPlaylist, WiliAudio, WiliSubtitle, WiliAspect, WiliCache, WiliVolume,
    NetworkDiag
};

#if defined(QDNX_SPEED_DIAG)
struct NetworkView {
    netdiag::Sample test, lastSave;
#if defined(QDNX_SAVE_TIMING)
    std::optional<netdiag::SaveTiming> lastSaveTiming;
#endif
#if defined(QDNX_RANGE_DIAG)
    std::optional<rangediag::Report> comparison;
#endif
    std::optional<double> lastPlaybackMBps;
    std::uint64_t target = 0;
    std::string message;
};

inline const Entry* diagnosticFile(const Page* page, std::size_t cursor) {
#if defined(QDNX_RANGE_DIAG)
    return netdiag::sampleEntry(page, cursor, true);
#else
    return netdiag::sampleEntry(page, cursor);
#endif
}
#endif

#if defined(QDNX_WILI_OSD)
namespace wiliui {
enum class Control { Play, Seek, Volume, Quality, Speed, Playlist, Fullscreen, Lock, Settings, Back, Count };
}
struct WiliHudState {
    wiliui::Control focus = wiliui::Control::Play;
    bool focusVisible = false, locked = false, controllerScrub = false;
    bool firstFrameShown = false;
    int row = 0, top = 0, settingsRow = 0;
    int volume = 100;
    std::vector<std::size_t> playlist;
};
#endif

struct View {
    Screen screen = Screen::Welcome;
    Modal modal = Modal::None;
    bool working = false, cancelling = false, ready = true, success = false;
    bool vaultPresent = false;
    bool automaticLogin = false;
    bool nativeBrowser = false;
    BrowserFocus browserFocus = BrowserFocus::Content;
    QrImage qr;
    int seconds = QrLifetime;
    const Page* page = nullptr;
    const RecentFeed* recent = nullptr;
    const Profile* profile = nullptr;
    std::string breadcrumb, folder, notice, busyLabel;
    std::size_t depth = 0, cursor = 0, top = 0;
    RecentArea recentArea = RecentArea::Videos;
    std::size_t recentVideoCursor = 0, recentVideoTop = 0;
    std::size_t recentOpenCursor = 0, recentOpenTop = 0;
    bool recentLoadingCovers = false;
    std::uint64_t done = 0, total = 0, liveSpeedBytes = 0;
    std::string mediaTitle;
    PreviewKind mediaKind = PreviewKind::None;
    const PreviewData* preview = nullptr;
    std::size_t textTop = 0, textPage = 1;
    bool textPrev = false;
    std::string previewNotice;
    PreviewLoadView previewLoad;
    PdfCamera pdfCamera;
    std::uint64_t pdfRevision = 0;
    const PlaybackStatus* playback = nullptr;
    VideoFrame video;
    std::optional<double> scrubFraction;
#if defined(QDNX_CLOUD_QUALITY_UI)
    HlsCatalog cloudQualities;
    HlsQuality cloudSource;
    HlsLookupIssue cloudIssue;
    bool cloudSwitching = false, cloudFallbackNotice = false, cloudChecking = false;
    bool cloudCanRetry = false;
#endif
    PlaybackReport report;
#if defined(QDNX_SPEED_DIAG)
    NetworkView network;
#endif
    PlaybackMode nextMode =
#if defined(QDNX_WILI_EDITION)
        PlaybackMode::Wiliwili;
#else
        PlaybackMode::Optimized;
#endif
    bool reportAvailable = false;
#if defined(QDNX_PIPELINE_DIAG)
    bool nextClassicOutput = false;
    std::optional<PipelineWindow> diagnosticStall;
#endif
#if defined(QDNX_TRY_HW)
    bool tryHardware = true;
#else
    bool tryHardware = false;
#endif
    bool fullscreen = false, controls = true;
#if defined(QDNX_WILI_OSD)
    WiliHudState wili;
#endif
    DisplayQuality quality = DisplayQuality::Automatic;
    VideoAspect aspect = VideoAspect::Fit;
    bool mirror = false;
    int optionRow = 0, optionIndex = 0, speedChoice = DefaultSpeedChoice;
    PlaybackTuning tuning = defaultPlaybackTuning(nextMode);
    int configFocus = 0;
#if defined(QDNX_WILI_SETTINGS)
    SettingsTab settingsTab = SettingsTab::Playback;
    ThemeChoice themeChoice = ThemeChoice::System;
    bool settingsRail = false, keepVideoControls = false;
#endif
    bool uiSound = true;
    FileSort fileSort{};
    int sortFocus = 0;
    bool exitRequested = false;
};

inline bool showsFileNameDialog(const View& v) {
    return v.nativeBrowser && v.screen == Screen::Files && (v.modal == Modal::FileActions || v.modal == Modal::Save);
}

struct PlaybackNotice {
    std::string_view text;
    bool showError = false;
};

inline PlaybackNotice playbackNotice(const PlaybackStatus& status, bool cancelling) {
    if (cancelling) return {"正在返回网盘…"};
    if (status.error) return {"播放中断", true};
    if (status.ended || status.eof) return {"播放结束"};
    if (status.wiliPolicy) return status.nativeLoading ? PlaybackNotice{"加载中"} : PlaybackNotice{};
    if (status.seekTarget || status.seeking || !status.loaded || status.buffering || !status.ready())
        return {"加载中"};
    return {};
}

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    bool fonts(const void* standard, std::size_t standardLen, const void* simplified, std::size_t simplifiedLen);
    const std::vector<std::uint32_t>& draw(const View& view, ThemeMode theme = ThemeMode::Light);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
