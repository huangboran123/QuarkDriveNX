#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "qdnx_wire.hpp"

namespace qdnx {

inline constexpr std::size_t MaxLocalVideos = 24;
inline constexpr std::size_t MaxLocalOpened = 40;
inline constexpr std::uint64_t PlayHeartbeatIntervalMs = 30'000ULL;
inline constexpr std::uint64_t PlaySeekDebounceMs = 2'000ULL;
inline constexpr std::uint64_t PlayHeartbeatMinDeltaSec = 5ULL;

std::uint64_t wallEpochMs();

class LocalHistory {
public:
    void clearMemory();
    bool load(std::string_view filePath, std::string_view accountKey);
    bool save(std::string_view filePath, std::string_view accountKey) const;

    void recordVideoProgress(const Entry& entry, std::string_view pdirFid, std::string_view pdirName,
                             std::uint64_t durationSec, std::uint64_t progressSec,
                             std::uint64_t nowMs, bool portrait = false,
                             std::string_view seriesName = {});
    void recordOpenedFile(const Entry& entry, std::string_view pdirFid, std::string_view pdirName,
                          int category, std::uint64_t durationSec, std::uint64_t playProgressSec,
                          unsigned docProgress, std::uint64_t nowMs);
    void clearVideos(std::uint64_t nowMs);
    void removeOpened(std::string_view fid, std::string_view recordId = {});

    // Returns resume position in seconds (>= 5s and not finished >= 95% / last 10s), else 0.
    double resumeSecondsFor(std::string_view fid, std::uint64_t durationSec = 0) const;
    unsigned resumePdfPageFor(std::string_view fid) const;

    RecentFeed mergeFeed(const std::vector<RecentVideoItem>* cloudVideos,
                         const std::vector<RecentOpenItem>* cloudOpened,
                         const std::vector<FileRefreshInfo>* refreshedInfos,
                         const std::vector<std::string>& queriedFids,
                         std::uint64_t nowMs, bool cloudSynced) const;

    const std::vector<RecentVideoItem>& videos() const { return videos_; }
    const std::vector<RecentOpenItem>& opened() const { return opened_; }
    std::uint64_t clearVideosAtMs() const { return clearVideosAtMs_; }

private:
    std::vector<RecentVideoItem> videos_;
    std::vector<RecentOpenItem> opened_;
    std::uint64_t clearVideosAtMs_ = 0;
};

// Pure deterministic throttling policy for cloud play_progress synchronization:
// - 1x immediate report on first frame (pins video to top of "最近播放")
// - Periodic 30s heartbeat while playing (only when delta >= 5s)
// - Immediate report on pause transition (delta >= 2s)
// - 2s debounced report after seek release
// - Immediate final report on exit / quality switch / EOF
class PlaySyncPolicy {
public:
    void reset(std::string fid, bool audioOnly, std::uint64_t initialSec = 0);
    bool active() const { return !fid_.empty(); }
    const std::string& fid() const { return fid_; }
    bool audioOnly() const { return audioOnly_; }

    std::optional<BehaviorReport> onFirstFrame(double positionSec, double durationSec, std::uint64_t monoMs);
    void onSeek(double targetSec, std::uint64_t monoMs);
    std::optional<BehaviorReport> onHeartbeat(double positionSec, double durationSec, bool paused, std::uint64_t monoMs);
    std::optional<BehaviorReport> onFinish(double positionSec, double durationSec, bool eof, std::uint64_t monoMs);

private:
    static std::uint64_t clampSec(double positionSec, double durationSec, bool eof);
    BehaviorReport makeReport(std::uint64_t sec, std::uint64_t monoMs);

    std::string fid_;
    bool audioOnly_ = false;
    bool firstFrameSent_ = false;
    bool lastPaused_ = false;
    bool seekPending_ = false;
    std::uint64_t lastReportedSec_ = 0;
    std::uint64_t lastReportMs_ = 0;
    std::uint64_t seekAtMs_ = 0;
    double seekTargetSec_ = 0.;
};

} // namespace qdnx
