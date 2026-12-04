#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qdnx {

inline constexpr unsigned PageSize = 50;
inline constexpr int QrLifetime = 180;
inline constexpr std::uint64_t ChunkSize = 16 * 1024 * 1024;

enum class Error {
    None, Cancelled, Network, Timeout, Tls, Http, Format, Service, Restricted, Expired,
    Link, Changed, TooLarge, NoSpace, Write, Startup, QrImage,
    NoRange, PreviewLimit, PreviewFormat, TextEncoding, Player, Vault, VaultPassword, VaultSession,
    SocketStartup, HttpStartup, ThreadCreate, ThreadStart, VideoFormat, VideoCodec, VideoPixels, NoVideoTrack, VideoOutput,
    PdfFormat, PdfPassword, PdfLimit, OfficeFormat, OfficeProtected, OfficeLimit, PlaybackLoading, VideoFirstFrame
};

struct Problem {
    Error kind = Error::None;
    long http = 0;
    std::int64_t service = 0;
    explicit operator bool() const { return kind != Error::None; }
};

template<class T> struct ResultOf {
    T value{};
    Problem error{};
    explicit operator bool() const { return !error; }
};

enum class SortField { UpdatedAt, Name, Size, Type };
enum class SortOrder { Desc, Asc };

struct FileSort {
    SortField field = SortField::UpdatedAt;
    SortOrder order = SortOrder::Desc;
    bool operator==(const FileSort& o) const { return field == o.field && order == o.order; }
    bool operator!=(const FileSort& o) const { return !(*this == o); }
};

constexpr SortOrder defaultSortOrder(SortField field) {
    return (field == SortField::UpdatedAt || field == SortField::Size) ? SortOrder::Desc : SortOrder::Asc;
}

constexpr const char* sortFieldLabel(SortField field) {
    switch (field) {
    case SortField::UpdatedAt: return "修改时间";
    case SortField::Name: return "文件名";
    case SortField::Size: return "大小";
    case SortField::Type: return "文件类型";
    }
    return "修改时间";
}

struct Entry {
    std::string id{}, name{};
    std::optional<std::uint64_t> size{};
    bool folder = false;
    std::optional<std::uint64_t> updatedAt{};
    std::string thumbnail{};
};

struct Page {
    std::vector<Entry> entries;
    unsigned number = 1;
    std::optional<std::uint64_t> total;
    bool hasNext = false;
};

struct QrChallenge {
    std::string token, address;
};

struct Poll {
    enum class State { Waiting, Confirmed };
    State state = State::Waiting;
    std::string ticket;
};

struct Download {
    std::string url;
    std::optional<std::uint64_t> size;
};

enum class MemberTier { Unknown, Normal, Vip, SuperVip, SuperVipPlus };

struct AvatarImage {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    std::uint64_t generation = 0;
};

struct Profile {
    std::string nickname, accountTag, membership;
    MemberTier memberTier = MemberTier::Unknown;
    std::string memberTitle, memberBadge, memberExpiry;
    unsigned memberLevel = 0;
    bool vip88 = false;
    std::string avatarUrl;
    AvatarImage avatar;
    std::optional<std::uint64_t> used, capacity;
};

struct AccountInfo {
    std::string nickname, accountTag, avatarUrl;
};

struct RecentVideoItem {
    Entry entry;
    std::string pdirFid, pdirName, seriesName;
    std::uint64_t durationSec = 0;
    std::uint64_t playProgressSec = 0;
    std::uint64_t viewAt = 0;
    bool isSeries = false;
    bool isOpen = false;
    bool portrait = false;
    bool deleted = false;
    bool localOnly = false;

    int watchPercent() const {
        if (durationSec > 0 && playProgressSec > 0) {
            const auto pct = (playProgressSec * 100ULL) / durationSec;
            if (pct == 0) return 1;
            return pct > 100 ? 100 : static_cast<int>(pct);
        }
        return isOpen ? 1 : 0;
    }
};

struct RecentOpenItem {
    std::string recordId;
    Entry entry;
    std::string pdirFid, pdirName, seriesName, sourceLabel;
    int category = 0; // 1=VIDEO, 2=AUDIO, 3=IMAGE, 4=DOCUMENT
    std::uint64_t durationSec = 0;
    std::uint64_t playProgressSec = 0;
    unsigned docProgress = 0;
    std::uint64_t eventTime = 0;
    bool isOpen = false;
    bool deleted = false;
    bool localOnly = false;

    std::string progressLabel() const {
        if (deleted) return "文件已失效";
        if (category == 1) {
            if (durationSec > 0 && playProgressSec > 0) {
                const auto pct = (playProgressSec * 100ULL) / durationSec;
                const auto shown = pct == 0 ? 1ULL : (pct > 100ULL ? 100ULL : pct);
                return "已观看" + std::to_string(shown) + "%";
            }
            return isOpen ? "已观看1%" : "";
        }
        if (category == 2) {
            if (durationSec > 0 && playProgressSec > 0) {
                const auto pct = (playProgressSec * 100ULL) / durationSec;
                const auto shown = pct == 0 ? 1ULL : (pct > 100ULL ? 100ULL : pct);
                return "已收听" + std::to_string(shown) + "%";
            }
            return isOpen ? "已收听" : "";
        }
        if (category == 4) {
            if (docProgress > 0) return "已读第 " + std::to_string(docProgress) + " 页";
            return isOpen ? "已阅读" : "";
        }
        return "";
    }
};

struct RecentCoverImage {
    std::string fid;
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    std::uint64_t generation = 0;
    bool failed = false;
};

struct RecentFeed {
    std::vector<RecentVideoItem> videos;
    std::vector<RecentOpenItem> opened;
    std::vector<RecentCoverImage> covers;
    std::uint64_t fetchedAtMs = 0;
    std::uint64_t generation = 0;
    bool cloudSynced = false;
    std::string syncNotice;
};

struct FileRefreshInfo {
    std::string fid, name, pdirFid, pdirName, thumbnail;
    std::optional<std::uint64_t> size, updatedAt;
    std::uint64_t durationSec = 0, playProgressSec = 0;
    unsigned docProgress = 0;
    bool isOpen = false;
};

enum class BehaviorEvent { OpenFile, ViewPic, ViewFile, PlayVideo, PlayAudio };

struct BehaviorReport {
    BehaviorEvent kind = BehaviorEvent::OpenFile;
    std::string fid;
    std::optional<std::uint64_t> playProgressSec;
    std::optional<unsigned> docProgress;
};

enum class Route { Cas, Account, Drive, Media, Avatar };

std::string escape(std::string_view value);
std::string jsonEntry(std::string_view id);
std::string fileDownloadApiUrl();
std::string driveApiBaseUrl();
std::string hostOf(std::string_view url);
std::string normalizeAvatarUrl(std::string_view raw);
std::string sortQueryValue(FileSort sort);
std::string formatModifiedTime(std::uint64_t rawTs);
std::string formatDurationHms(std::uint64_t seconds);
std::string buildMixListBody(std::uint64_t viewAtFromMs, unsigned size = 15);
std::string buildRecentListBody(unsigned itemSize = 30);
std::string buildClearRecentVideosBody(std::uint64_t nowMs);
std::string buildRemoveRecentGroupsBody(std::string_view recordId);
std::string buildBehaviorReportBody(const BehaviorReport& report);
bool routeAllows(Route route, std::string_view url);
bool mediaCookies(std::string_view url);
std::string redirectTo(Route route, std::string_view prior, std::string_view target);
bool isRedirect(long status);
std::optional<std::uint64_t> number(std::string_view value);

ResultOf<QrChallenge> readQr(std::string_view body);
ResultOf<Poll> readPoll(std::string_view body);
Problem readAccount(std::string_view body);
Problem readDriveStatus(std::string_view body);
ResultOf<Profile> readMember(std::string_view body);
AccountInfo readAccountInfo(std::string_view body);
std::string readNickname(std::string_view body);
ResultOf<Page> readPage(std::string_view body, unsigned page);
ResultOf<Download> readDownload(std::string_view body, std::string_view entryId);
ResultOf<std::uint64_t> readRecentClearTime(std::string_view body, std::uint64_t* serverNowMs = nullptr);
ResultOf<std::vector<RecentVideoItem>> readRecentVideos(std::string_view body);
ResultOf<std::vector<RecentOpenItem>> readRecentOpened(std::string_view body);
ResultOf<std::vector<FileRefreshInfo>> readFileInfoList(std::string_view body);

struct HttpHeaders {
    long status = 0;
    std::string location, range, type, encoding, disposition, etag;
    std::optional<std::uint64_t> length;
    bool invalid = false;
};

struct Slice {
    std::uint64_t length = 0;
    std::string etag;
};

ResultOf<Slice> checkSlice(const HttpHeaders& headers, std::uint64_t total,
                           std::uint64_t offset, std::uint64_t through,
                           std::string_view previousEtag);
Problem httpProblem(Route route, long status);
std::string explain(Problem problem);
void forget(std::string& secret);

}
