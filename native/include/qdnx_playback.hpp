#pragma once

#include <array>
#include <memory>
#include <string_view>

#include "qdnx_media.hpp"

namespace qdnx {

inline constexpr int VideoWidth = 960, VideoHeight = 540;
inline constexpr int FullVideoWidth = 1280, FullVideoHeight = 720;
#if defined(QDNX_WILI_OSD)
inline constexpr std::array<double, 10> PlaybackSpeeds{4., 3., 2., 1.75, 1.5, 1.25, 1., .75, .5, .25};
inline constexpr int DefaultSpeedChoice = 6;
#else
inline constexpr std::array<double, 6> PlaybackSpeeds{.5, .75, 1., 1.25, 1.5, 2.};
inline constexpr int DefaultSpeedChoice = 2;
#endif
enum class DisplayQuality { Automatic, Sharp, Economy };
enum class VideoAspect { Fit, Stretch, Crop, Ratio4x3, Ratio16x9 };
enum class VideoDecoder { Software, PreferHardware, LargeHardware, SafeSoftware, ClassicOutput };
inline constexpr int SoftwarePixels = 4194304, HardwarePixels = 8847360;
inline constexpr std::array<int, 4> PlaybackCacheMiB{0, 8, 16, 24};
// wiliwili v1.6.0 Switch PLAYER_INMEMORY_CACHE choices (0 disables cache).
inline constexpr std::array<int, 5> WiliCacheMiB{0, 10, 20, 50, 100};
constexpr int cacheChoices(PlaybackMode mode) {
    return static_cast<int>(mode == PlaybackMode::Wiliwili ? WiliCacheMiB.size() : PlaybackCacheMiB.size());
}

struct PlaybackTuning {
    bool lowQualityDecode = false;
    int cacheChoice = 0;
    // Normally the Switch edition's fixed config directory; host tests use a private temporary directory.
    std::string_view wiliConfigDir{};
    constexpr int forwardMiB(PlaybackMode mode) const {
        if (mode == PlaybackMode::Wiliwili)
            return cacheChoice >= 0 && cacheChoice < cacheChoices(mode) ? WiliCacheMiB[cacheChoice] : 0;
        const int selected = cacheChoice > 0 && cacheChoice < static_cast<int>(PlaybackCacheMiB.size()) ?
            PlaybackCacheMiB[static_cast<std::size_t>(cacheChoice)] : 0;
        return selected ? selected : mode == PlaybackMode::Reference ? 8 : 12;
    }
    constexpr int backMiB(PlaybackMode mode = PlaybackMode::Optimized) const {
        if (mode == PlaybackMode::Wiliwili) return forwardMiB(mode) / 2;
        return cacheChoice >= 2 && cacheChoice < static_cast<int>(PlaybackCacheMiB.size()) ?
            PlaybackCacheMiB[static_cast<std::size_t>(cacheChoice)] / 4 : 2;
    }
};

constexpr PlaybackTuning defaultPlaybackTuning(PlaybackMode mode) {
    // Match wiliwili's fast-decode default. Our explicit cache-on default
    // remains the smallest nonzero Switch preset (10 MiB), as before.
    return {mode == PlaybackMode::Wiliwili, mode == PlaybackMode::Wiliwili ? 1 : 0};
}

inline bool shouldTryLargeVideo(VideoDecoder mode, bool ready, const PlaybackReport& report) {
    if (mode != VideoDecoder::PreferHardware || ready || report.gpuFallback || report.failure.kind != Error::VideoPixels ||
        report.width <= 0 || report.height <= 0 || report.width > 4096 || report.height > 4096) return false;
    const auto pixels = static_cast<long long>(report.width) * report.height;
    const std::string_view codec(report.formats.video);
    return pixels > SoftwarePixels && pixels <= HardwarePixels &&
           (codec.empty() || codec == "h264" || codec == "hevc" || codec == "vp9");
}

inline bool shouldRetrySoftware(VideoDecoder mode, bool ready, const PlaybackReport& report) {
    return (mode == VideoDecoder::PreferHardware || mode == VideoDecoder::Software) && !ready && report.gpuOutput &&
           (report.failure.kind == Error::VideoOutput || report.failure.kind == Error::VideoFirstFrame);
}

struct VideoExtent { int width = 0, height = 0; };
struct VideoFrame {
    const std::uint32_t* pixels = nullptr;
    int width = 0, height = 0, stride = 0; // stride in pixels
    // In MPVCore this counts new movie pictures, not paused redraws; width,
    // height and texture still reflect a resize. Legacy outputs track redraws.
    std::uint64_t serial = 0;
    unsigned texture = 0; // owned by the experimental OpenGL player
};

constexpr VideoExtent videoExtent(DisplayQuality quality, bool fullscreen) {
    if (quality == DisplayQuality::Economy) return {854, 480};
    if (quality == DisplayQuality::Sharp || fullscreen) return {FullVideoWidth, FullVideoHeight};
    return {VideoWidth, VideoHeight};
}

struct PlaybackStatus {
    bool loaded = false, paused = false, buffering = true, seeking = false, seekable = false;
    bool hasFrame = false, ended = false, audioOnly = false, audioReady = false;
    bool wiliPolicy = false, nativeLoading = true, eof = false;
    std::string title, artist;
    struct Track { int id = 0; std::string language; std::string title; };
    std::array<Track, 64> audioTracks{}, subtitleTracks{};
    std::size_t audioCount = 0, subtitleCount = 0;
    int audioId = 0, subtitleId = 0;
    bool ready() const { return audioOnly ? audioReady : hasFrame; }
    double position = 0., duration = 0., speed = 1.;
    int sourceWidth = 0, sourceHeight = 0;
    std::int64_t cacheSpeedBytes = 0;
    std::uint64_t liveSpeedBytes = 0;
    BufferedRanges cached;
    std::optional<double> cacheSeconds, seekTarget;
    Problem error;
};

struct PlaybackStart {
    double position = 0., speed = 1.;
    bool paused = false;
};

class Player {
public:
    explicit Player(Client& client, PlaybackLoadingLimits limits = {});
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    Problem start(PreparedVideo source, bool tryHardware = false);
    Problem start(PreparedVideo source, VideoDecoder decoder, PlaybackTuning tuning = {}, PlaybackStart initial = {});
    // All player and renderer methods run on the application's UI thread.
    bool pulse(bool showCacheDetails = true);
    void presented(Tick at, Tick compositionUs, Tick submissionUs);
#if defined(QDNX_DEKO3D)
    // Draw into Borealis' current swapchain image during its frame callback.
    bool drawDeko();
#elif defined(QDNX_WILI_OPENGL)
    bool drawWiliGl(bool fullscreen, float windowScale);
#endif
    PlaybackReport report() const;
#if defined(QDNX_SPEED_DIAG)
    std::optional<double> lastTransferMBps() const;
#endif
    bool togglePause();
    bool seekBy(double seconds);
    bool seekTo(double fraction);
#if defined(QDNX_HLS_FMP4)
    bool usesFmp4Window() const;
#endif
    bool setSpeed(double rate);
    bool setAspect(VideoAspect aspect);
    bool setMirror(bool mirror);
    bool stepTrack(bool subtitles, int direction);
#if defined(QDNX_WILI_OSD)
    bool selectTrack(bool subtitles, int id);
    bool setVolume(int volume);
#endif
    void setDisplay(DisplayQuality quality, bool fullscreen);
    void requestStop();
    const PlaybackStatus& status() const;
    VideoFrame frame() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
