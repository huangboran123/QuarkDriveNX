#pragma once

#include <atomic>
#include <array>
#include <cstddef>
#include <utility>

#include "qdnx_wire.hpp"
#include "qdnx_netdiag.hpp"
#include "qdnx_preview_load.hpp"
#if defined(QDNX_HLS)
#include "qdnx_hls.hpp"
#endif

namespace qdnx {

namespace rangediag { struct Report; }

struct HttpRequest {
    Route route;
    std::string url;
    std::string body;
    std::string range;
    std::string ifRange;
    long timeoutMs = 0;
    bool measure = false;
};

struct HttpResponse {
    HttpHeaders headers;
    std::string body;
    Problem error;
    TransferTiming timing{};
};

struct BodySink {
    virtual ~BodySink() = default;
    virtual bool prepare(const HttpHeaders& headers) = 0;
    virtual bool write(const char* data, std::size_t bytes) = 0;
};

// Only used by the standalone download diagnostic. Handles carry no media
// bytes on return; each validated callback counts and discards them.
struct RangeLeg {
    HttpRequest request{};
    BodySink* sink = nullptr;
    HttpResponse reply{};
};
using RangeBatch = std::array<RangeLeg,2>;

struct Output {
    virtual ~Output() = default;
    virtual Problem open(std::uint64_t size) = 0;
    virtual Problem write(const char* data, std::size_t bytes) = 0;
    virtual bool supportsRandomWrite() const { return false; }
    virtual Problem writeAt(std::uint64_t, const char*, std::size_t) { return {Error::Write}; }
    virtual ResultOf<std::string> finish() = 0;
};

struct Progress {
    std::atomic<std::uint64_t> done{0}, total{0};
};

struct ParallelDownloadSpec {
    std::string url, etag;
    std::uint64_t totalSize = 0;
    std::size_t chunkBytes = 4 * 1024 * 1024;
    std::size_t connections = 4;
};

struct Http {
    virtual ~Http() = default;
    virtual HttpResponse send(const HttpRequest& request, const std::atomic_bool& cancel,
                              BodySink* sink = nullptr) = 0;
    virtual bool supportsParallelDownload() const { return false; }
    virtual Problem downloadParallel(const ParallelDownloadSpec&, Output&, Progress&, const std::atomic_bool&,
                                     Tick* = nullptr, Tick (*)() = nullptr) {
        return {Error::HttpStartup};
    }
    virtual void measureRanges(RangeBatch& legs, std::size_t count, const std::atomic_bool&) {
        for (std::size_t i = 0; i < count && i < legs.size(); ++i) legs[i].reply.error = {Error::HttpStartup};
    }
    virtual void clear() = 0;
    virtual std::string snapshot() { return {}; }
    virtual bool restore(std::string_view) { return false; }
};

inline constexpr std::size_t MaxRead = 12 * 1024 * 1024;

// Short-lived address and validators never leave the native network layer.
class RemoteFile {
public:
    RemoteFile() = default;
    ~RemoteFile() { forget(address_); }
    RemoteFile(const RemoteFile&) = delete;
    RemoteFile& operator=(const RemoteFile&) = delete;
    RemoteFile(RemoteFile&& other) noexcept { *this = std::move(other); }
    RemoteFile& operator=(RemoteFile&& other) noexcept {
        if (this != &other) {
            forget(address_);
            address_ = std::move(other.address_);
            id_ = std::move(other.id_);
            etag_ = std::move(other.etag_);
            size_ = other.size_;
            statsBase_ = other.statsBase_;
            hlsPart_ = other.hlsPart_;
            read_ = other.read_;
            renewed_ = other.renewed_;
            other.size_ = 0;
        }
        return *this;
    }
    std::uint64_t size() const { return size_; }

private:
    friend class Client;
    friend struct AuthorizedMediaAccess;
    std::string address_, id_, etag_;
    std::uint64_t size_ = 0;
    std::uint64_t statsBase_ = 0;
    bool hlsPart_ = false;
    bool read_ = false, renewed_ = false;
};

#if defined(QDNX_HLS)
enum class HlsSegmentAccess { Ranged, Sequential, ReadWhole };
struct HlsSegmentInput {
    HlsSegmentAccess access = HlsSegmentAccess::ReadWhole;
    RemoteFile file;
};
#endif

class Client {
public:
    using RequestId = std::string (*)();
    Client(Http& transport, RequestId requestId) : transport_(transport), requestId_(requestId) {}
    ResultOf<QrChallenge> begin(const std::atomic_bool& cancel);
    ResultOf<Poll> poll(std::string_view token, const std::atomic_bool& cancel);
    Problem authorize(std::string_view ticket, const std::atomic_bool& cancel);
    ResultOf<Page> list(std::string_view folder, unsigned page, const std::atomic_bool& cancel,
                        FileSort sort = {});
    ResultOf<Profile> profile(const std::atomic_bool& cancel);
    ResultOf<std::vector<std::uint8_t>> fetchAvatar(std::string_view url, const std::atomic_bool& cancel,
                                                    std::size_t maxBytes = 2 * 1024 * 1024);
    ResultOf<std::vector<RecentVideoItem>> recentVideos(std::uint64_t nowMs, const std::atomic_bool& cancel,
                                                        unsigned size = 15);
    ResultOf<std::vector<RecentOpenItem>> recentOpened(const std::atomic_bool& cancel, unsigned itemSize = 30);
    Problem clearRecentVideos(std::uint64_t nowMs, const std::atomic_bool& cancel);
    Problem removeRecentRecord(std::string_view recordId, const std::atomic_bool& cancel);
    ResultOf<std::vector<FileRefreshInfo>> refreshFileInfos(const std::vector<std::string>& fids,
                                                            const std::atomic_bool& cancel);
    Problem reportBehavior(const BehaviorReport& report, const std::atomic_bool& cancel);
    std::string sessionSnapshot() { return transport_.snapshot(); }
    bool restoreSession(std::string_view records) { return transport_.restore(records); }
    ResultOf<Page> verifySavedSession(std::string& records, const std::atomic_bool& cancel, FileSort sort = {});
    ResultOf<RemoteFile> openRemote(const Entry& entry, const std::atomic_bool& cancel);
    ResultOf<std::vector<std::uint8_t>> readRemote(RemoteFile& file, std::uint64_t offset,
                                                  std::size_t count, const std::atomic_bool& cancel,
                                                  PlaybackIo* diagnostics = nullptr, PreviewLoad* progress = nullptr);
    ResultOf<std::string> download(const Entry& entry, Output& out, Progress& progress,
                                   const std::atomic_bool& cancel, netdiag::SaveTiming* timing = nullptr,
                                   Tick (*now)() = clockUs);
    ResultOf<rangediag::Report> compareDownload(const Entry& entry, Progress& progress, std::atomic<Tick>& started,
                                              const std::atomic_bool& cancel, Tick (*now)() = clockUs);
#if defined(QDNX_HLS)
    ResultOf<HlsCatalog> discoverHls(std::string_view fid, const std::atomic_bool& cancel,
                                    HlsLookupIssue* issue = nullptr);
    ResultOf<std::unique_ptr<HlsPlaylist>> openHls(std::string_view fid, HlsQuality quality,
                                double position, const std::atomic_bool& cancel, bool probe = true);
    ResultOf<HlsSegmentInput> openHlsSegment(const HlsPlaylist& playlist, std::size_t segment,
                                const std::atomic_bool& cancel, PlaybackIo* diagnostics = nullptr);
    ResultOf<std::vector<std::uint8_t>> readHlsSegment(const HlsPlaylist& playlist, std::size_t segment,
                                const std::atomic_bool& cancel, PlaybackIo* diagnostics = nullptr);
#endif
    void clear() { transport_.clear(); }

private:
    friend struct AuthorizedMediaAccess;
    Http& transport_;
    RequestId requestId_;
    HttpResponse json(Route route, std::string url, const std::atomic_bool& cancel, std::string body = {},
                      long timeoutMs = 0);
#if defined(QDNX_HLS)
    enum class HlsPayload { Manifest, TransportStream, Mp4Init, Mp4Fragment };
    struct HlsPartProbe {
        std::optional<std::uint64_t> size;
        bool ranged = false;
    };
    ResultOf<std::vector<HlsOffer>> hlsOffers(std::string_view fid, const std::atomic_bool& cancel, long timeoutMs);
    ResultOf<std::unique_ptr<HlsPlaylist>> hlsPlaylist(const HlsOffer& offer, const std::atomic_bool& cancel,
                                                     long timeoutMs);
    Problem hlsInitialization(HlsPlaylist& playlist, const std::atomic_bool& cancel, long timeoutMs);
    Problem probeHlsSegment(const HlsPlaylist& playlist, std::size_t index, const std::atomic_bool& cancel,
                            long timeoutMs);
    ResultOf<std::vector<std::uint8_t>> hlsFetch(HlsAddress& address, const std::atomic_bool& cancel,
                            HlsPayload payload, bool probe, long timeoutMs, PlaybackIo* io = nullptr,
                            std::uint64_t offset = 0, HlsPartProbe* part = nullptr);
#endif
};

}
