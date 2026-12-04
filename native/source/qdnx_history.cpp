#include "qdnx_history.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

#define JSON_NOEXCEPTION
#include "nlohmann/json.hpp"
#include "util.hpp"

namespace qdnx {
namespace {

using Json = nlohmann::json;

std::string sanitizeAccountKey(std::string_view key) {
    std::string out;
    out.reserve(std::min<std::size_t>(key.size(), 64));
    for (const unsigned char ch : key) {
        if (out.size() >= 64) break;
        if (ch >= 33 && ch < 127) out.push_back(static_cast<char>(ch));
    }
    return out.empty() ? std::string("default") : out;
}

std::uint64_t jsonU64(const Json& obj, const char* k, std::uint64_t fallback = 0) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(k);
    if (it == obj.end()) return fallback;
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        return v >= 0 ? static_cast<std::uint64_t>(v) : fallback;
    }
    return fallback;
}

std::string jsonStr(const Json& obj, const char* k, std::size_t maxLen = 1024) {
    if (!obj.is_object()) return {};
    const auto it = obj.find(k);
    if (it == obj.end() || !it->is_string()) return {};
    const auto& s = it->get_ref<const std::string&>();
    return s.size() <= maxLen ? s : s.substr(0, maxLen);
}

bool jsonBool(const Json& obj, const char* k, bool fallback = false) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(k);
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
}

Json serializeVideo(const RecentVideoItem& v) {
    Json o = Json::object();
    o["fid"] = v.entry.id;
    o["name"] = v.entry.name;
    if (v.entry.size) o["size"] = *v.entry.size;
    if (v.entry.updatedAt) o["updated_at"] = *v.entry.updatedAt;
    if (!v.entry.thumbnail.empty()) o["thumbnail"] = v.entry.thumbnail;
    if (!v.pdirFid.empty()) o["pdir_fid"] = v.pdirFid;
    if (!v.pdirName.empty()) o["pdir_name"] = v.pdirName;
    if (!v.seriesName.empty()) o["series_name"] = v.seriesName;
    o["duration"] = v.durationSec;
    o["play_progress"] = v.playProgressSec;
    o["view_at"] = v.viewAt;
    o["is_series"] = v.isSeries;
    o["is_open"] = v.isOpen;
    o["portrait"] = v.portrait;
    return o;
}

bool parseVideo(const Json& o, RecentVideoItem& out) {
    if (!o.is_object()) return false;
    auto fid = jsonStr(o, "fid", 128);
    auto name = jsonStr(o, "name", 1024);
    if (!cloud::validId(fid) || name.empty()) return false;
    out = {};
    out.entry.id = std::move(fid);
    out.entry.name = std::move(name);
    if (o.contains("size")) out.entry.size = jsonU64(o, "size");
    if (o.contains("updated_at")) out.entry.updatedAt = jsonU64(o, "updated_at");
    out.entry.thumbnail = normalizeAvatarUrl(jsonStr(o, "thumbnail", 4096));
    out.pdirFid = jsonStr(o, "pdir_fid", 128);
    out.pdirName = jsonStr(o, "pdir_name", 256);
    out.seriesName = jsonStr(o, "series_name", 256);
    out.durationSec = jsonU64(o, "duration");
    out.playProgressSec = jsonU64(o, "play_progress");
    out.viewAt = jsonU64(o, "view_at");
    out.isSeries = jsonBool(o, "is_series") && !out.seriesName.empty();
    out.isOpen = jsonBool(o, "is_open") || out.playProgressSec > 0;
    out.portrait = jsonBool(o, "portrait");
    out.localOnly = true;
    return true;
}

Json serializeOpened(const RecentOpenItem& item) {
    Json o = Json::object();
    if (!item.recordId.empty()) o["record_id"] = item.recordId;
    o["fid"] = item.entry.id;
    o["name"] = item.entry.name;
    if (item.entry.size) o["size"] = *item.entry.size;
    if (item.entry.updatedAt) o["updated_at"] = *item.entry.updatedAt;
    if (!item.entry.thumbnail.empty()) o["thumbnail"] = item.entry.thumbnail;
    o["folder"] = item.entry.folder;
    if (!item.pdirFid.empty()) o["pdir_fid"] = item.pdirFid;
    if (!item.pdirName.empty()) o["pdir_name"] = item.pdirName;
    if (!item.seriesName.empty()) o["series_name"] = item.seriesName;
    o["category"] = item.category;
    o["duration"] = item.durationSec;
    o["play_progress"] = item.playProgressSec;
    o["doc_progress"] = item.docProgress;
    o["event_time"] = item.eventTime;
    o["is_open"] = item.isOpen;
    return o;
}

bool parseOpened(const Json& o, RecentOpenItem& out) {
    if (!o.is_object()) return false;
    auto fid = jsonStr(o, "fid", 128);
    auto name = jsonStr(o, "name", 1024);
    if (!cloud::validId(fid) || name.empty()) return false;
    out = {};
    out.recordId = jsonStr(o, "record_id", 160);
    out.entry.id = std::move(fid);
    out.entry.name = std::move(name);
    if (o.contains("size")) out.entry.size = jsonU64(o, "size");
    if (o.contains("updated_at")) out.entry.updatedAt = jsonU64(o, "updated_at");
    out.entry.thumbnail = normalizeAvatarUrl(jsonStr(o, "thumbnail", 4096));
    out.entry.folder = jsonBool(o, "folder");
    out.pdirFid = jsonStr(o, "pdir_fid", 128);
    out.pdirName = jsonStr(o, "pdir_name", 256);
    out.seriesName = jsonStr(o, "series_name", 256);
    out.category = static_cast<int>(jsonU64(o, "category"));
    out.durationSec = jsonU64(o, "duration");
    out.playProgressSec = jsonU64(o, "play_progress");
    out.docProgress = static_cast<unsigned>(std::min<std::uint64_t>(jsonU64(o, "doc_progress"), 100000ULL));
    out.eventTime = jsonU64(o, "event_time");
    out.isOpen = jsonBool(o, "is_open") || out.playProgressSec > 0 || out.docProgress > 0;
    out.localOnly = true;
    return true;
}

std::uint64_t absDiffU64(std::uint64_t a, std::uint64_t b) {
    return a >= b ? a - b : b - a;
}

} // namespace

std::uint64_t wallEpochMs() {
    const std::time_t now = std::time(nullptr);
    if (now <= 0) return 0;
    return static_cast<std::uint64_t>(now) * 1000ULL;
}

void LocalHistory::clearMemory() {
    videos_.clear();
    opened_.clear();
    clearVideosAtMs_ = 0;
}

bool LocalHistory::load(std::string_view filePath, std::string_view accountKey) {
    clearMemory();
    std::ifstream in(std::string(filePath), std::ios::binary);
    if (!in) return false;
    std::string raw(256 * 1024, '\0');
    in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    const auto n = static_cast<std::size_t>(in.gcount());
    if (!n || (n == raw.size() && in.peek() != std::ifstream::traits_type::eof())) return false;
    raw.resize(n);
    const auto root = Json::parse(raw, nullptr, false);
    if (!root.is_object()) return false;
    const auto accounts = root.find("accounts");
    if (accounts == root.end() || !accounts->is_object()) return false;
    const auto key = sanitizeAccountKey(accountKey);
    const auto it = accounts->find(key);
    if (it == accounts->end() || !it->is_object()) return false;

    const auto& acct = *it;
    clearVideosAtMs_ = jsonU64(acct, "clear_videos_at");
    if (const auto vit = acct.find("videos"); vit != acct.end() && vit->is_array()) {
        for (const auto& elem : *vit) {
            if (videos_.size() >= MaxLocalVideos) break;
            RecentVideoItem item;
            if (parseVideo(elem, item)) videos_.push_back(std::move(item));
        }
    }
    if (const auto oit = acct.find("opened"); oit != acct.end() && oit->is_array()) {
        for (const auto& elem : *oit) {
            if (opened_.size() >= MaxLocalOpened) break;
            RecentOpenItem item;
            if (parseOpened(elem, item)) opened_.push_back(std::move(item));
        }
    }
    return true;
}

bool LocalHistory::save(std::string_view filePath, std::string_view accountKey) const {
    const std::string path(filePath);
    const std::string tmpPath = path + ".tmp";
    Json root = Json::object();
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::string raw(256 * 1024, '\0');
            in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
            const auto n = static_cast<std::size_t>(in.gcount());
            if (n && !(n == raw.size() && in.peek() != std::ifstream::traits_type::eof())) {
                raw.resize(n);
                auto parsed = Json::parse(raw, nullptr, false);
                if (parsed.is_object()) root = std::move(parsed);
            }
        }
    }
    root["version"] = 1;
    if (!root.contains("accounts") || !root["accounts"].is_object()) root["accounts"] = Json::object();
    Json acct = Json::object();
    acct["clear_videos_at"] = clearVideosAtMs_;
    Json vids = Json::array();
    for (std::size_t i = 0; i < videos_.size() && i < MaxLocalVideos; ++i) vids.push_back(serializeVideo(videos_[i]));
    Json opens = Json::array();
    for (std::size_t i = 0; i < opened_.size() && i < MaxLocalOpened; ++i) opens.push_back(serializeOpened(opened_[i]));
    acct["videos"] = std::move(vids);
    acct["opened"] = std::move(opens);
    root["accounts"][sanitizeAccountKey(accountKey)] = std::move(acct);

    const std::string text = root.dump(2) + "\n";
    FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) return false;
    const bool wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) {
        std::remove(tmpPath.c_str());
        return false;
    }
    std::remove(path.c_str());
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        return false;
    }
    return true;
}

void LocalHistory::recordVideoProgress(const Entry& entry, std::string_view pdirFid, std::string_view pdirName,
                                       std::uint64_t durationSec, std::uint64_t progressSec,
                                       std::uint64_t nowMs, bool portrait, std::string_view seriesName) {
    if (!cloud::validId(entry.id) || entry.name.empty() || entry.folder) return;
    RecentVideoItem item;
    for (auto it = videos_.begin(); it != videos_.end(); ++it) {
        if (it->entry.id == entry.id) {
            item = std::move(*it);
            videos_.erase(it);
            break;
        }
    }
    item.entry.id = entry.id;
    item.entry.name = entry.name;
    if (entry.size) item.entry.size = entry.size;
    if (entry.updatedAt) item.entry.updatedAt = entry.updatedAt;
    if (!entry.thumbnail.empty()) item.entry.thumbnail = entry.thumbnail;
    if (!pdirFid.empty()) item.pdirFid.assign(pdirFid);
    if (!pdirName.empty()) item.pdirName.assign(pdirName);
    if (!seriesName.empty()) {
        item.seriesName.assign(seriesName);
        item.isSeries = true;
    }
    if (durationSec > 0) item.durationSec = durationSec;
    item.playProgressSec = progressSec;
    item.viewAt = nowMs;
    item.isOpen = true;
    item.portrait = portrait || item.portrait;
    item.deleted = false;
    item.localOnly = true;
    videos_.insert(videos_.begin(), std::move(item));
    if (videos_.size() > MaxLocalVideos) videos_.resize(MaxLocalVideos);

    recordOpenedFile(entry, pdirFid, pdirName, 1, durationSec, progressSec, 0, nowMs);
}

void LocalHistory::recordOpenedFile(const Entry& entry, std::string_view pdirFid, std::string_view pdirName,
                                    int category, std::uint64_t durationSec, std::uint64_t playProgressSec,
                                    unsigned docProgress, std::uint64_t nowMs) {
    if (!cloud::validId(entry.id) || entry.name.empty()) return;
    RecentOpenItem item;
    for (auto it = opened_.begin(); it != opened_.end(); ++it) {
        if (it->entry.id == entry.id) {
            item = std::move(*it);
            opened_.erase(it);
            break;
        }
    }
    item.entry.id = entry.id;
    item.entry.name = entry.name;
    item.entry.folder = entry.folder;
    if (entry.size) item.entry.size = entry.size;
    if (entry.updatedAt) item.entry.updatedAt = entry.updatedAt;
    if (!entry.thumbnail.empty()) item.entry.thumbnail = entry.thumbnail;
    if (!pdirFid.empty()) item.pdirFid.assign(pdirFid);
    if (!pdirName.empty()) item.pdirName.assign(pdirName);
    if (category > 0) item.category = category;
    if (durationSec > 0) item.durationSec = durationSec;
    if (playProgressSec > 0 || category == 1 || category == 2) item.playProgressSec = playProgressSec;
    if (docProgress > 0) item.docProgress = docProgress;
    item.eventTime = nowMs;
    item.isOpen = true;
    item.deleted = false;
    item.localOnly = true;
    opened_.insert(opened_.begin(), std::move(item));
    if (opened_.size() > MaxLocalOpened) opened_.resize(MaxLocalOpened);
}

void LocalHistory::clearVideos(std::uint64_t nowMs) {
    videos_.clear();
    clearVideosAtMs_ = nowMs;
}

void LocalHistory::removeOpened(std::string_view fid, std::string_view recordId) {
    opened_.erase(std::remove_if(opened_.begin(), opened_.end(), [&](const RecentOpenItem& item) {
        return (!fid.empty() && item.entry.id == fid) ||
               (!recordId.empty() && item.recordId == recordId);
    }), opened_.end());
}

double LocalHistory::resumeSecondsFor(std::string_view fid, std::uint64_t durationSec) const {
    if (fid.empty()) return 0.;
    std::uint64_t prog = 0;
    std::uint64_t dur = durationSec;
    for (const auto& v : videos_) {
        if (v.entry.id == fid) {
            prog = v.playProgressSec;
            if (!dur) dur = v.durationSec;
            break;
        }
    }
    if (!prog) {
        for (const auto& o : opened_) {
            if (o.entry.id == fid) {
                prog = o.playProgressSec;
                if (!dur) dur = o.durationSec;
                break;
            }
        }
    }
    if (prog < 5ULL) return 0.;
    if (dur > 0 && (prog * 100ULL >= dur * 95ULL || prog + 10ULL >= dur)) return 0.;
    return static_cast<double>(prog);
}

unsigned LocalHistory::resumePdfPageFor(std::string_view fid) const {
    for (const auto& o : opened_) {
        if (o.entry.id == fid) return o.docProgress;
    }
    return 0;
}

RecentFeed LocalHistory::mergeFeed(const std::vector<RecentVideoItem>* cloudVideos,
                                   const std::vector<RecentOpenItem>* cloudOpened,
                                   const std::vector<FileRefreshInfo>* refreshedInfos,
                                   const std::vector<std::string>& queriedFids,
                                   std::uint64_t nowMs, bool cloudSynced) const {
    RecentFeed feed;
    feed.fetchedAtMs = nowMs;
    feed.cloudSynced = cloudSynced;

    // 1. Merge recent videos by fid (cloud first, overlay newer local progress, append local-only recent items).
    std::unordered_map<std::string, std::size_t> videoIndex;
    if (cloudVideos) {
        for (const auto& cv : *cloudVideos) {
            if (clearVideosAtMs_ && cv.viewAt && cv.viewAt < clearVideosAtMs_) continue;
            if (videoIndex.count(cv.entry.id)) continue;
            videoIndex[cv.entry.id] = feed.videos.size();
            feed.videos.push_back(cv);
        }
    }
    for (const auto& lv : videos_) {
        if (clearVideosAtMs_ && lv.viewAt && lv.viewAt < clearVideosAtMs_) continue;
        const auto it = videoIndex.find(lv.entry.id);
        if (it != videoIndex.end()) {
            auto& dst = feed.videos[it->second];
            if (lv.viewAt > dst.viewAt) {
                if (lv.playProgressSec > 0) dst.playProgressSec = lv.playProgressSec;
                if (lv.durationSec > 0 && !dst.durationSec) dst.durationSec = lv.durationSec;
                dst.viewAt = lv.viewAt;
            }
            if (dst.pdirName.empty() && !lv.pdirName.empty()) dst.pdirName = lv.pdirName;
            if (dst.pdirFid.empty() && !lv.pdirFid.empty()) dst.pdirFid = lv.pdirFid;
            if (dst.entry.thumbnail.empty() && !lv.entry.thumbnail.empty()) dst.entry.thumbnail = lv.entry.thumbnail;
        } else if (feed.videos.size() < MaxLocalVideos) {
            videoIndex[lv.entry.id] = feed.videos.size();
            feed.videos.push_back(lv);
        }
    }
    std::stable_sort(feed.videos.begin(), feed.videos.end(), [](const RecentVideoItem& a, const RecentVideoItem& b) {
        if (a.viewAt != b.viewAt) return a.viewAt > b.viewAt;
        return !a.localOnly && b.localOnly;
    });
    if (feed.videos.size() > 15) feed.videos.resize(15);

    // 2. Merge recent opened files by fid.
    std::unordered_map<std::string, std::size_t> openIndex;
    if (cloudOpened) {
        for (const auto& co : *cloudOpened) {
            if (openIndex.count(co.entry.id)) continue;
            openIndex[co.entry.id] = feed.opened.size();
            feed.opened.push_back(co);
        }
    }
    for (const auto& lo : opened_) {
        const auto it = openIndex.find(lo.entry.id);
        if (it != openIndex.end()) {
            auto& dst = feed.opened[it->second];
            if (lo.eventTime > dst.eventTime) {
                if (lo.playProgressSec > 0) dst.playProgressSec = lo.playProgressSec;
                if (lo.docProgress > 0) dst.docProgress = lo.docProgress;
                dst.eventTime = lo.eventTime;
            }
            if (dst.pdirName.empty() && !lo.pdirName.empty()) dst.pdirName = lo.pdirName;
            if (dst.pdirFid.empty() && !lo.pdirFid.empty()) dst.pdirFid = lo.pdirFid;
            if (dst.entry.thumbnail.empty() && !lo.entry.thumbnail.empty()) dst.entry.thumbnail = lo.entry.thumbnail;
        } else if (feed.opened.size() < MaxLocalOpened) {
            openIndex[lo.entry.id] = feed.opened.size();
            feed.opened.push_back(lo);
        }
    }
    std::stable_sort(feed.opened.begin(), feed.opened.end(), [](const RecentOpenItem& a, const RecentOpenItem& b) {
        if (a.eventTime != b.eventTime) return a.eventTime > b.eventTime;
        return !a.localOnly && b.localOnly;
    });
    if (feed.opened.size() > MaxLocalOpened) feed.opened.resize(MaxLocalOpened);

    // 3. Auto-refresh covers & live file status from batch GET /1/clouddrive/file/info/list.
    if (refreshedInfos && !queriedFids.empty()) {
        std::unordered_set<std::string> queried(queriedFids.begin(), queriedFids.end());
        std::unordered_map<std::string, const FileRefreshInfo*> freshByFid;
        for (const auto& info : *refreshedInfos) freshByFid[info.fid] = &info;

        for (auto& v : feed.videos) {
            if (!queried.count(v.entry.id)) continue;
            const auto it = freshByFid.find(v.entry.id);
            if (it == freshByFid.end()) {
                v.deleted = true;
                continue;
            }
            const auto& info = *it->second;
            v.deleted = false;
            if (!info.name.empty()) v.entry.name = info.name;
            if (info.size) v.entry.size = info.size;
            if (info.updatedAt) v.entry.updatedAt = info.updatedAt;
            if (!info.thumbnail.empty()) v.entry.thumbnail = info.thumbnail;
            if (!info.pdirFid.empty()) v.pdirFid = info.pdirFid;
            if (!info.pdirName.empty()) v.pdirName = info.pdirName;
            if (info.durationSec > 0) v.durationSec = info.durationSec;
            if (info.playProgressSec > v.playProgressSec) v.playProgressSec = info.playProgressSec;
            if (info.isOpen) v.isOpen = true;
        }
        for (auto& o : feed.opened) {
            if (!queried.count(o.entry.id)) continue;
            const auto it = freshByFid.find(o.entry.id);
            if (it == freshByFid.end()) {
                o.deleted = true;
                continue;
            }
            const auto& info = *it->second;
            o.deleted = false;
            if (!info.name.empty()) o.entry.name = info.name;
            if (info.size) o.entry.size = info.size;
            if (info.updatedAt) o.entry.updatedAt = info.updatedAt;
            if (!info.thumbnail.empty()) o.entry.thumbnail = info.thumbnail;
            if (!info.pdirFid.empty()) o.pdirFid = info.pdirFid;
            if (!info.pdirName.empty()) o.pdirName = info.pdirName;
            if (info.durationSec > 0) o.durationSec = info.durationSec;
            if (info.playProgressSec > o.playProgressSec) o.playProgressSec = info.playProgressSec;
            if (info.docProgress > o.docProgress) o.docProgress = info.docProgress;
            if (info.isOpen) o.isOpen = true;
        }
    }

    return feed;
}

void PlaySyncPolicy::reset(std::string fid, bool audioOnly, std::uint64_t initialSec) {
    fid_ = std::move(fid);
    audioOnly_ = audioOnly;
    firstFrameSent_ = false;
    lastPaused_ = false;
    seekPending_ = false;
    lastReportedSec_ = initialSec;
    lastReportMs_ = 0;
    seekAtMs_ = 0;
    seekTargetSec_ = static_cast<double>(initialSec);
}

std::uint64_t PlaySyncPolicy::clampSec(double positionSec, double durationSec, bool eof) {
    const double dur = (std::isfinite(durationSec) && durationSec > 0.) ? durationSec : 0.;
    if (eof && dur > 0.) return static_cast<std::uint64_t>(std::llround(dur));
    double pos = std::isfinite(positionSec) && positionSec > 0. ? positionSec : 0.;
    if (dur > 0.) pos = std::min(pos, dur);
    return static_cast<std::uint64_t>(std::floor(pos));
}

BehaviorReport PlaySyncPolicy::makeReport(std::uint64_t sec, std::uint64_t monoMs) {
    lastReportedSec_ = sec;
    lastReportMs_ = monoMs;
    seekPending_ = false;
    return BehaviorReport{
        audioOnly_ ? BehaviorEvent::PlayAudio : BehaviorEvent::PlayVideo,
        fid_,
        sec,
        std::nullopt
    };
}

std::optional<BehaviorReport> PlaySyncPolicy::onFirstFrame(double positionSec, double durationSec, std::uint64_t monoMs) {
    if (fid_.empty() || firstFrameSent_) return std::nullopt;
    firstFrameSent_ = true;
    const auto sec = std::max<std::uint64_t>(1ULL, clampSec(positionSec, durationSec, false));
    return makeReport(sec, monoMs);
}

void PlaySyncPolicy::onSeek(double targetSec, std::uint64_t monoMs) {
    if (fid_.empty()) return;
    seekPending_ = true;
    seekAtMs_ = monoMs;
    seekTargetSec_ = std::isfinite(targetSec) && targetSec >= 0. ? targetSec : 0.;
}

std::optional<BehaviorReport> PlaySyncPolicy::onHeartbeat(double positionSec, double durationSec, bool paused, std::uint64_t monoMs) {
    if (fid_.empty() || !firstFrameSent_) return std::nullopt;
    const auto sec = clampSec(positionSec, durationSec, false);

    // 1. Immediate sync on pause transition (when moved >= 2s).
    const bool justPaused = paused && !lastPaused_;
    lastPaused_ = paused;
    if (justPaused && absDiffU64(sec, lastReportedSec_) >= 2ULL) {
        return makeReport(sec, monoMs);
    }

    // 2. 2-second debounced sync after seek release.
    if (seekPending_ && monoMs >= seekAtMs_ && monoMs - seekAtMs_ >= PlaySeekDebounceMs) {
        const auto target = clampSec(positionSec > 0. ? positionSec : seekTargetSec_, durationSec, false);
        seekPending_ = false;
        if (absDiffU64(target, lastReportedSec_) >= 2ULL) {
            return makeReport(target, monoMs);
        }
    }

    // 3. 30-second throttled periodic heartbeat during active playback when delta >= 5s.
    if (!paused && monoMs >= lastReportMs_ && monoMs - lastReportMs_ >= PlayHeartbeatIntervalMs &&
        absDiffU64(sec, lastReportedSec_) >= PlayHeartbeatMinDeltaSec) {
        return makeReport(sec, monoMs);
    }

    return std::nullopt;
}

std::optional<BehaviorReport> PlaySyncPolicy::onFinish(double positionSec, double durationSec, bool eof, std::uint64_t monoMs) {
    if (fid_.empty()) return std::nullopt;
    const auto sec = clampSec(positionSec, durationSec, eof);
    const bool meaningful = eof || absDiffU64(sec, lastReportedSec_) >= 2ULL || (!firstFrameSent_ && sec >= 3ULL);
    if (!meaningful) {
        fid_.clear();
        return std::nullopt;
    }
    auto report = makeReport(sec, monoMs);
    fid_.clear();
    return report;
}

} // namespace qdnx
