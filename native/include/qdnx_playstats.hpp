#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "qdnx_wire.hpp"
#include "qdnx_pipeline.hpp"

namespace qdnx {

using Tick = std::uint64_t; // Monotonic microseconds.
Tick clockUs();

enum class PlaybackMode { Optimized, Reference, Trial512, TrialGate, TrialResume1500, Wiliwili };
inline constexpr std::size_t StreamBlock = 1024 * 1024;
constexpr std::size_t firstReadBytes(PlaybackMode mode) {
    return mode == PlaybackMode::Wiliwili ? 0 : mode == PlaybackMode::Reference ? StreamBlock :
        mode == PlaybackMode::Trial512 ? 512 * 1024 : 256 * 1024;
}

struct TransferTiming {
    Tick dns = 0, tcp = 0, tls = 0, firstByte = 0, elapsed = 0;
    std::uint64_t received = 0;
    unsigned newConnections = 0;
    bool measured = false, connected = false;
};

enum class RangeResult { Accepted, Redirected, Failed };

enum class PlaybackStage { None, Authorize, Read, Container, Decode, Output, Playing };
const char* playbackStageName(PlaybackStage stage);

inline constexpr Tick PreparationLimitUs = 32'000'000;

struct PlaybackLoadingLimits {
    Tick startupUs = 32'000'000, outputIdleUs = 12'000'000, resyncUs = 32'000'000;
};

struct PlaybackLoadingSample {
    bool loaded = false, ready = false, gpu = false, reading = false;
    bool buffering = false, seeking = false, paused = false;
    double position = 0.;
};

struct PlaybackStall {
    Problem problem;
    PlaybackStage stage = PlaybackStage::None;
};

// Separate first-picture, output-idle and resync timers. A normal pause never
// becomes a buffering timeout. Only numeric state is used.
class PlaybackLoadingWatchdog {
public:
    explicit PlaybackLoadingWatchdog(PlaybackLoadingLimits limits = {}) : limits_(limits) {}
    void begin(Tick now);
    PlaybackStall sample(Tick now, const PlaybackLoadingSample& state);
private:
    PlaybackLoadingLimits limits_;
    Tick began_ = 0;
    std::optional<Tick> outputIdle_, resync_;
    double lastPosition_ = 0.;
};

struct PlaybackIoReport {
    PlaybackStage stage = PlaybackStage::None;
    std::optional<Tick> authorizationUs, prefixUs;
    std::size_t prefixBytes = 0;
    unsigned requests = 0, accepted = 0, failed = 0, redirected = 0, reused = 0, connected = 0, misses = 0;
    std::uint64_t verifiedBytes = 0, duplicateBytes = 0, wireBytes = 0;
    Tick acceptTime = 0, missTime = 0;
    long lastStatus = 0;
    TransferTiming firstData, last;
    // HTTP media payload accepted by the range sink, not a line-rate test.
    std::optional<double> liveMBps;
    bool reading = false;
    std::optional<double> liveMbps() const {
        return liveMBps ? std::optional<double>(*liveMBps * 8.) : std::nullopt;
    }
};

// One writer at a time (prepare worker, then demuxer); UI only copies numeric snapshots.
class PlaybackIo {
public:
    void stage(PlaybackStage phase);
    void authorization(Tick elapsed);
    void prefix(Tick elapsed, std::size_t bytes);
    void miss(Tick elapsed);
    void readActive(bool active, Tick now = clockUs());
    void receive(std::size_t bytes, Tick now = clockUs());
    void range(std::uint64_t offset, std::size_t size, RangeResult result, long status, TransferTiming timing);
    PlaybackIoReport snapshot(Tick now = clockUs()) const;
    // The most recent non-empty window, even after the player has stopped
    // reading. Useful for a home-screen snapshot, never a line-capacity claim.
    std::optional<double> lastTransferMBps() const;
private:
    struct Interval { std::uint64_t begin = 0, end = 0; };
    struct RateBucket { Tick slot = 0; std::uint64_t bytes = 0; };
    static constexpr Tick RateStep = 250'000;
    static constexpr std::size_t RateSlots = 8;
    mutable std::mutex mutex_;
    PlaybackIoReport data_;
    // Only estimate repeat bytes against the last 24 verified requests. Never store URLs or IDs.
    std::array<Interval, 24> recent_{};
    std::size_t next_ = 0;
    std::optional<Tick> firstRead_;
    std::array<RateBucket, RateSlots> rate_{};
};

struct PlaybackRequest {
    PlaybackMode mode = PlaybackMode::Optimized;
    Tick started = 0;
    std::shared_ptr<PlaybackIo> io{};
};

struct TimeSpan { double start = 0., end = 0.; };
struct BufferedRanges {
    std::array<TimeSpan, 12> items{};
    std::size_t count = 0;
    void add(double start, double end);
    bool contains(double seconds) const;
};

struct SeekTarget {
    double seconds = 0.;
    Tick requested = 0;
    unsigned presses = 0;
    bool exact = true, relative = false;
};

// First tap starts a fixed window: repeated taps keep their total displacement without
// extending the window indefinitely. Absolute touch release replaces any queued target.
class SeekQueue {
public:
    void relative(double step, double base, double duration, Tick now);
    void absolute(double seconds, double duration, Tick now);
    std::optional<SeekTarget> take(Tick now, double position, const BufferedRanges& cached);
    const std::optional<SeekTarget>& pending() const { return target_; }
    void clear() { target_.reset(); }
private:
    std::optional<SeekTarget> target_;
    Tick due_ = 0;
};

struct FrameTiming {
    Tick last = 0, peak = 0, total = 0;
    unsigned count = 0;
    void add(Tick us);
};

struct FrameWindow {
    double fps = 0;
    Tick longestGap = 0;
};

// Timestamps of distinct submitted video pictures, not ticks of the GUI.
class FrameCadence {
public:
    void active(bool playing, Tick now);
    void shown(Tick now);
    std::optional<FrameWindow> sample(Tick now) const;
private:
    std::optional<Tick> start_;
    std::array<Tick, 192> times_{};
    std::size_t write_ = 0, count_ = 0;
};

struct PlaybackFormats {
    // Only allowlisted container names and codec tokens, never a title, URL or path.
    std::string container, video, audio, hardware, pixel;
};

enum class RenderBackend { Unknown, Cpu, OpenGL, Deko3D, AudioOnly };
const char* renderBackendName(RenderBackend backend);
std::string actualDecoderLabel(bool audioOnly, const PlaybackFormats& formats);

// Observations since playback resumed, limited to the last three seconds.
// A cache pause is not proof of ISP throttling; drops are not a decoder benchmark.
struct PlaybackEvidence {
    bool active = false, cacheWait = false, decoderDrop = false, outputDrop = false, dropsKnown = false;
};
std::string recentPlaybackLabel(const PlaybackEvidence& evidence);

struct PlaybackReport {
    PlaybackMode mode = PlaybackMode::Optimized;
    PlaybackIoReport io;
    std::optional<Tick> loadedUs, firstRenderedUs, firstFrameUs, latestSeekUs, exitUs;
    Tick playingUs = 0, rebufferUs = 0;
    unsigned rebufferCount = 0, manualPauses = 0, seekInputs = 0, seekCommands = 0, seekFrames = 0;
    std::optional<double> cacheSeconds, avSync, lastSeekPosition;
    std::optional<double> sourceAverageMbps;
    std::optional<double> sourceFps;
    std::optional<FrameWindow> pictures;
    std::optional<std::uint64_t> decoderDrops, outputDrops, fileCacheBytes;
    FrameTiming render, compose, present;
    PipelineReport pipeline;
    CodecCounts sessionCodec;
    bool classicOutput = false, requestedHardware = false;
    PlaybackEvidence recent;
    PlaybackFormats formats;
    PlaybackStage stage = PlaybackStage::None;
    Problem failure;
    int width = 0, height = 0, audioHz = 0, channels = 0, audioKbps = 0, cacheMiB = 0;
    RenderBackend backend = RenderBackend::Unknown;
    int decoderMaxPixels = 0;
    bool strictHardware = false;
    bool lowQualityDecode = false;
    bool lastSeekExact = true, audioOnly = false, gpuOutput = false, gpuFallback = false;
    bool threadedGl = false;
};

// Used on the UI thread and by the offline player harness. Never counts startup or
// user-commanded pauses/seeks as network rebuffer time.
class PlaybackTrace {
public:
    void begin(PlaybackMode mode, Tick started);
    Tick elapsed(Tick now) const { return now >= started_ ? now - started_ : 0; }
    void activity(Tick now, bool eligible, bool buffering);
    PlaybackReport snapshot(Tick now) const;
    PlaybackReport data;
private:
    enum class State { Idle, Playing, Buffering };
    State state_ = State::Idle;
    Tick started_ = 0, since_ = 0;
    bool hadPlayback_ = false;
    std::optional<Tick> lastWait_, lastDecoderDrop_, lastOutputDrop_;
    std::optional<std::uint64_t> previousDecoder_, previousOutput_;
};

}
