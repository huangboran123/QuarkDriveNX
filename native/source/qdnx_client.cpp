#include "qdnx_client.hpp"

#include <algorithm>
#include <limits>

#include "util.hpp"

namespace qdnx {
namespace {

// QuarkDrive MIT upstream auth.rs / client.rs at 561ff6d.
constexpr char Cas[] = "https://uop.quark.cn/cas/ajax/";
constexpr char Drive[] = "https://drive.quark.cn/1/clouddrive/file/";
constexpr char Flavor[] = "?pr=ucpro&fr=pc";
constexpr char Account[] = "https://pan.quark.cn/account/info";
constexpr char CasParams[] = "?client_id=532&v=1.2&request_id=";
#if defined(QDNX_STREAM_SAVE)
constexpr bool StreamSave = true;
#else
constexpr bool StreamSave = false;
#endif
constexpr std::uint64_t ParallelMinSize = 8ULL * 1024 * 1024;
constexpr std::size_t ParallelChunkBytes = 4 * 1024 * 1024;
constexpr std::size_t ParallelConnections = 4;

bool strongTag(std::string_view tag) {
    return tag.size() >= 2 && tag.front() == '"' && tag.back() == '"' &&
           std::all_of(tag.begin() + 1, tag.end() - 1, [](unsigned char c) {
               return c > 32 && c < 127 && c != '"';
           });
}

class ProbeSink final : public BodySink {
public:
    ProbeSink(std::uint64_t total, const std::atomic_bool& cancel) : total_(total), cancel_(cancel) {}

    bool prepare(const HttpHeaders& h) override {
        if (prepared_) return !error && ranged;
        prepared_ = true;
        if (h.status == 206) {
            const auto checked = checkSlice(h, total_, 0, 0, "");
            if (checked && checked.value.length == 1 && strongTag(checked.value.etag)) {
                ranged = true;
                etag = checked.value.etag;
                return true;
            }
            error = checked ? Problem{Error::NoRange, 206} : checked.error;
            return false;
        }
        ranged = false;
        return false;
    }

    bool write(const char*, std::size_t n) override {
        if (cancel_.load()) { error = {Error::Cancelled}; return false; }
        if (!prepared_ || !ranged || n > 1 - got) return false;
        got += n;
        return true;
    }

    bool ranged = false;
    std::size_t got = 0;
    std::string etag;
    Problem error{};

private:
    std::uint64_t total_;
    const std::atomic_bool& cancel_;
    bool prepared_ = false;
};

class SaveMeter {
public:
    explicit SaveMeter(Tick (*now)()) : now_(now) {}
    Tick stamp() const { return now_ ? now_() : 0; }

    template<class Work>
    auto time(Tick& target, Work work) const {
        if (!now_) return work();
        const auto start = now_();
        auto result = work();
        target += now_() - start;
        return result;
    }

    netdiag::SaveTiming sample;

private:
    Tick (*now_)();
};

class SliceSink final : public BodySink {
public:
    SliceSink(Output& out, Progress& progress, std::uint64_t wanted, std::uint64_t first,
              std::uint64_t last, std::string_view etag, const std::atomic_bool& cancel, SaveMeter& meter)
        : out_(out), progress_(progress), total_(wanted), offset_(first), last_(last),
          previousEtag_(etag), cancel_(cancel), meter_(meter) {}

    bool prepare(const HttpHeaders& headers) override {
        if (prepared_) return !error;
        prepared_ = true;
        const auto value = checkSlice(headers, total_, offset_, last_, previousEtag_);
        error = value.error;
        slice = value.value;
        return !error;
    }

    bool write(const char* data, std::size_t n) override {
        if (cancel_.load()) error = {Error::Cancelled};
        else if (!prepared_ || n > slice.length - written) error = {Error::Changed};
        else if (!error) error = meter_.time(meter_.sample.writeUs, [&] { return out_.write(data, n); });
        if (error) return false;
        written += n;
        progress_.done.store(offset_ + written);
        return true;
    }

    Problem error;
    Slice slice;
    std::uint64_t written = 0;

private:
    Output& out_;
    Progress& progress_;
    std::uint64_t total_, offset_, last_;
    std::string_view previousEtag_;
    const std::atomic_bool& cancel_;
    SaveMeter& meter_;
    bool prepared_ = false;
};

class MemorySink final : public BodySink {
public:
    MemorySink(std::uint64_t total, std::uint64_t offset, std::size_t count, std::string_view etag,
               const std::atomic_bool& cancel, PreviewLoad* progress, PlaybackIo* diagnostics)
        : total_(total), offset_(offset), count_(count), etag_(etag), cancel_(cancel), progress_(progress),
          diagnostics_(diagnostics) {}

    bool prepare(const HttpHeaders& headers) override {
        if (prepared_) return !error;
        prepared_ = true;
        if (headers.status == 200 && (offset_ != 0 || count_ != total_)) {
            error = {!etag_.empty() && headers.etag != etag_ ? Error::Changed : Error::NoRange, 200};
            return false;
        }
        const auto chunk = checkSlice(headers, total_, offset_, offset_ + count_ - 1, etag_);
        error = chunk.error;
        if (!error && chunk.value.length != count_) error = {Error::Changed};
        if (!error) {
            version = chunk.value.etag;
            bytes.reserve(count_);
        }
        return !error;
    }

    bool write(const char* data, std::size_t length) override {
        if (cancel_.load()) error = {Error::Cancelled};
        else if (!prepared_ || length > count_ - bytes.size()) error = {Error::Changed};
        if (error) return false;
        if (!length) return true;
        const auto* p = reinterpret_cast<const std::uint8_t*>(data);
        bytes.insert(bytes.end(), p, p + length);
        if (progress_) progress_->receive(length);
        if (diagnostics_) diagnostics_->receive(length);
        return true;
    }

    Problem error;
    std::string version;
    std::vector<std::uint8_t> bytes;

private:
    std::uint64_t total_, offset_;
    std::size_t count_;
    std::string_view etag_;
    const std::atomic_bool& cancel_;
    PreviewLoad* progress_;
    PlaybackIo* diagnostics_;
    bool prepared_ = false;
};

}

HttpResponse Client::json(Route route, std::string address, const std::atomic_bool& cancel, std::string body,
                          long timeoutMs) {
    HttpRequest request{route, std::move(address), std::move(body), {}, {}, timeoutMs};
    HttpResponse response;
    if (cancel.load()) response.error = {Error::Cancelled};
    else if (!routeAllows(route, request.url)) response.error = {Error::Link};
    else {
        response = transport_.send(request, cancel);
        if (!response.error) response.error = response.headers.invalid ?
            Problem{Error::Format} : httpProblem(route, response.headers.status);
    }
    forget(request.url);
    if (response.error) forget(response.body);
    return response;
}

ResultOf<QrChallenge> Client::begin(const std::atomic_bool& cancel) {
    transport_.clear();
    auto reply = json(Route::Cas, std::string(Cas) + "getTokenForQrcodeLogin" + CasParams +
                      escape(requestId_()), cancel);
    if (reply.error) return {{}, reply.error};
    auto result = readQr(reply.body);
    forget(reply.body);
    return result;
}

ResultOf<Poll> Client::poll(std::string_view token, const std::atomic_bool& cancel) {
    auto reply = json(Route::Cas, std::string(Cas) + "getServiceTicketByQrcodeToken" + CasParams +
                      escape(requestId_()) + "&token=" + escape(token), cancel);
    if (reply.error) return {{}, reply.error};
    auto result = readPoll(reply.body);
    forget(reply.body);
    return result;
}

Problem Client::authorize(std::string_view ticket, const std::atomic_bool& cancel) {
    auto reply = json(Route::Account, std::string(Account) + "?st=" + escape(ticket) + "&lw=scan", cancel);
    auto problem = reply.error ? reply.error : readAccount(reply.body);
    forget(reply.body);
    return problem;
}

ResultOf<Page> Client::list(std::string_view folder, unsigned page, const std::atomic_bool& cancel,
                            FileSort sort) {
    if (!cloud::validId(folder) || page == 0) return {{}, {Error::Format}};
    auto reply = json(Route::Drive, std::string(Drive) + "sort" + Flavor + "&pdir_fid=" + escape(folder) +
                      "&_page=" + std::to_string(page) + "&_size=" + std::to_string(PageSize) +
                      "&_fetch_total=1&_fetch_sub_dirs=0&_sort=" + escape(sortQueryValue(sort)), cancel);
    if (reply.error) return {{}, reply.error};
    return readPage(reply.body, page);
}

ResultOf<Page> Client::verifySavedSession(std::string& records, const std::atomic_bool& cancel, FileSort sort) {
    const bool restored = !cancel.load() && restoreSession(records);
    forget(records);
    if (restored) {
        auto root = list("0", 1, cancel, sort);
        if (root && !cancel.load()) return root;
        clear();
        return cancel.load() ? ResultOf<Page>{{}, {Error::Cancelled}} : std::move(root);
    }
    clear();
    return {{}, {cancel.load() ? Error::Cancelled : Error::VaultSession}};
}

ResultOf<Profile> Client::profile(const std::atomic_bool& cancel) {
    auto reply = json(Route::Drive, std::string("https://drive.quark.cn/1/clouddrive/member") + Flavor +
                      "&fetch_subscribe=true&_ch=home&fetch_identity=true", cancel);
    if (reply.error) return {{}, reply.error};
    auto data = readMember(reply.body);
    forget(reply.body);
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (!data) return data;
    if (data.value.nickname.empty() || data.value.accountTag.empty() || data.value.avatarUrl.empty()) {
        auto account = json(Route::Account, std::string(Account) + "?fr=pc&platform=pc", cancel);
        if (!account.error) {
            auto info = readAccountInfo(account.body);
            if (data.value.nickname.empty() && !info.nickname.empty()) data.value.nickname = std::move(info.nickname);
            if (data.value.accountTag.empty() && !info.accountTag.empty()) data.value.accountTag = std::move(info.accountTag);
            if (data.value.avatarUrl.empty() && !info.avatarUrl.empty()) data.value.avatarUrl = std::move(info.avatarUrl);
        }
        forget(account.body);
    }
    if (cancel.load()) return {{}, {Error::Cancelled}};
    return data;
}

ResultOf<std::vector<std::uint8_t>> Client::fetchAvatar(std::string_view url, const std::atomic_bool& cancel,
                                                        std::size_t maxBytes) {
    if (cancel.load()) return {{}, {Error::Cancelled}};
    std::string current = normalizeAvatarUrl(url);
    if (current.empty()) return {{}, {Error::Link}};
    const std::size_t maxImageBytes = std::clamp<std::size_t>(maxBytes, 64 * 1024, 12 * 1024 * 1024);
    struct AvatarSink final : BodySink {
        const std::atomic_bool& cancel;
        std::size_t limit;
        std::vector<std::uint8_t> bytes;
        Problem error;
        bool ready = false;
        AvatarSink(const std::atomic_bool& stop, std::size_t cap) : cancel(stop), limit(cap) {}
        bool prepare(const HttpHeaders& h) override {
            if (ready) return true;
            if (cancel.load()) { error = {Error::Cancelled}; return false; }
            if (h.status < 200 || h.status >= 300) { error = httpProblem(Route::Avatar, h.status); return false; }
            if (h.length && *h.length > limit) { error = {Error::PreviewLimit}; return false; }
            if (!h.type.empty()) {
                std::string t = h.type;
                std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) {
                    return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c);
                });
                if (t.rfind("text/", 0) == 0 || t.rfind("application/json", 0) == 0) {
                    error = {Error::PreviewFormat};
                    return false;
                }
            }
            if (h.length && *h.length > 0) bytes.reserve(static_cast<std::size_t>(*h.length));
            ready = true;
            return true;
        }
        bool write(const char* data, std::size_t n) override {
            if (cancel.load()) { error = {Error::Cancelled}; return false; }
            if (!ready) { error = {Error::Format}; return false; }
            if (n > limit - bytes.size()) { error = {Error::PreviewLimit}; return false; }
            const auto* p = reinterpret_cast<const std::uint8_t*>(data);
            bytes.insert(bytes.end(), p, p + n);
            return true;
        }
    };
    unsigned redirects = 0;
    for (;;) {
        if (cancel.load()) return {{}, {Error::Cancelled}};
        HttpRequest req{Route::Avatar, current, {}, {}, {}, maxImageBytes > 2 * 1024 * 1024 ? 15000L : 10000L, false};
        AvatarSink sink(cancel, maxImageBytes);
        auto reply = transport_.send(req, cancel, &sink);
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (isRedirect(reply.headers.status)) {
            auto next = redirectTo(Route::Avatar, current, reply.headers.location);
            if (++redirects > 3 || next.empty()) return {{}, {Error::Link}};
            current = std::move(next);
            continue;
        }
        if (sink.error) return {{}, sink.error};
        if (reply.error) return {{}, reply.error};
        if (auto error = httpProblem(Route::Avatar, reply.headers.status)) return {{}, error};
        if (sink.bytes.empty()) return {{}, {Error::PreviewFormat}};
        return {std::move(sink.bytes), {}};
    }
}

ResultOf<std::vector<RecentVideoItem>> Client::recentVideos(std::uint64_t nowMs, const std::atomic_bool& cancel,
                                                            unsigned size) {
    if (cancel.load()) return {{}, {Error::Cancelled}};
    const std::string base = driveApiBaseUrl();
    std::uint64_t serverNowMs = nowMs;
    std::uint64_t lastClearMs = 0;
    {
        auto clearReply = json(Route::Drive,
                               base + "/1/clouddrive/customize_setting" + Flavor + "&_fetch_module=recent_view",
                               cancel, {}, 8000L);
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (!clearReply.error) {
            const auto parsed = readRecentClearTime(clearReply.body, &serverNowMs);
            if (parsed) lastClearMs = parsed.value;
        }
        forget(clearReply.body);
    }
    constexpr std::uint64_t ThirtyDaysMs = 2'592'000'000ULL;
    const std::uint64_t effectiveNow = serverNowMs > 0 ? serverNowMs : nowMs;
    const std::uint64_t windowStart = effectiveNow > ThirtyDaysMs ? effectiveNow - ThirtyDaysMs : 0ULL;
    const std::uint64_t viewAtFrom = std::max(lastClearMs, windowStart);

    auto body = buildMixListBody(viewAtFrom, size);
    auto reply = json(Route::Drive, base + "/1/clouddrive/file/mix_list" + Flavor + "&kkkk=1",
                      cancel, std::move(body), 12000L);
    if (reply.error) return {{}, reply.error};
    auto parsed = readRecentVideos(reply.body);
    forget(reply.body);
    return parsed;
}

ResultOf<std::vector<RecentOpenItem>> Client::recentOpened(const std::atomic_bool& cancel, unsigned itemSize) {
    if (cancel.load()) return {{}, {Error::Cancelled}};
    const std::string base = driveApiBaseUrl();
    auto body = buildRecentListBody(itemSize);
    auto reply = json(Route::Drive, base + "/1/clouddrive/behavior/recent/list" + Flavor + "&kkkk=1",
                      cancel, std::move(body), 12000L);
    if (reply.error) return {{}, reply.error};
    auto parsed = readRecentOpened(reply.body);
    forget(reply.body);
    return parsed;
}

Problem Client::clearRecentVideos(std::uint64_t nowMs, const std::atomic_bool& cancel) {
    if (cancel.load()) return {Error::Cancelled};
    const std::string base = driveApiBaseUrl();
    auto body = buildClearRecentVideosBody(nowMs);
    auto reply = json(Route::Drive, base + "/1/clouddrive/customize_setting/change" + Flavor,
                      cancel, std::move(body), 10000L);
    if (reply.error) return reply.error;
    const auto status = readDriveStatus(reply.body);
    forget(reply.body);
    return status;
}

Problem Client::removeRecentRecord(std::string_view recordId, const std::atomic_bool& cancel) {
    if (cancel.load()) return {Error::Cancelled};
    auto body = buildRemoveRecentGroupsBody(recordId);
    if (body.empty()) return {Error::Format};
    const std::string base = driveApiBaseUrl();
    auto reply = json(Route::Drive, base + "/1/clouddrive/behavior/recent/remove_groups" + Flavor,
                      cancel, std::move(body), 10000L);
    if (reply.error) return reply.error;
    const auto status = readDriveStatus(reply.body);
    forget(reply.body);
    return status;
}

ResultOf<std::vector<FileRefreshInfo>> Client::refreshFileInfos(const std::vector<std::string>& fids,
                                                                const std::atomic_bool& cancel) {
    if (cancel.load()) return {{}, {Error::Cancelled}};
    std::vector<std::string> clean;
    clean.reserve(std::min<std::size_t>(fids.size(), 40));
    for (const auto& fid : fids) {
        if (!cloud::validId(fid)) continue;
        if (std::find(clean.begin(), clean.end(), fid) != clean.end()) continue;
        clean.push_back(fid);
        if (clean.size() >= 40) break;
    }
    if (clean.empty()) return {};
    const std::string base = driveApiBaseUrl();
    std::vector<FileRefreshInfo> all;
    constexpr std::size_t BatchSize = 20;
    for (std::size_t off = 0; off < clean.size(); off += BatchSize) {
        if (cancel.load()) return {{}, {Error::Cancelled}};
        const std::size_t end = std::min(clean.size(), off + BatchSize);
        std::string joined;
        for (std::size_t i = off; i < end; ++i) {
            if (i > off) joined += ',';
            joined += escape(clean[i]);
        }
        auto reply = json(Route::Drive,
                          base + "/1/clouddrive/file/info/list" + Flavor + "&fids=" + joined,
                          cancel, {}, 10000L);
        if (reply.error) return {{}, reply.error};
        auto batch = readFileInfoList(reply.body);
        forget(reply.body);
        if (!batch) return {{}, batch.error};
        for (auto& item : batch.value) all.push_back(std::move(item));
    }
    return {std::move(all), {}};
}

Problem Client::reportBehavior(const BehaviorReport& report, const std::atomic_bool& cancel) {
    if (cancel.load()) return {Error::Cancelled};
    auto body = buildBehaviorReportBody(report);
    if (body.empty()) return {Error::Format};
    const std::string base = driveApiBaseUrl();
    auto reply = json(Route::Drive, base + "/1/clouddrive/behavior/event/report" + Flavor,
                      cancel, std::move(body), 6000L);
    if (reply.error) return reply.error;
    const auto status = readDriveStatus(reply.body);
    forget(reply.body);
    return status;
}

ResultOf<RemoteFile> Client::openRemote(const Entry& entry, const std::atomic_bool& cancel) {
    if (entry.folder) return {{}, {Error::Format}};
    auto body = jsonEntry(entry.id);
    if (body.empty()) return {{}, {Error::Format}};
    auto reply = json(Route::Drive, fileDownloadApiUrl() + Flavor, cancel, std::move(body));
    auto link = reply.error ? ResultOf<Download>{{}, reply.error} : readDownload(reply.body, entry.id);
    forget(reply.body);
#if defined(QDNX_PC_DOWNLOAD)
    if (link.error.kind == Error::Expired) {
        // A rejection on the PC endpoint alone does not prove the shared login expired.
        const auto session = list("0", 1, cancel);
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (session.error.kind != Error::Expired) link.error.kind = Error::Restricted;
    }
#endif
    if (link.error) return {{}, link.error};
    const auto size = link.value.size ? link.value.size : entry.size;
    if (!size || (entry.size && *size != *entry.size)) {
        forget(link.value.url);
        return {{}, {Error::Changed}};
    }
    if (*size > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        forget(link.value.url);
        return {{}, {Error::Format}};
    }
    if (cancel.load()) {
        forget(link.value.url);
        return {{}, {Error::Cancelled}};
    }
    RemoteFile file;
    file.size_ = *size;
    file.id_ = entry.id;
    file.address_ = std::move(link.value.url);
    return {std::move(file), {}};
}

ResultOf<std::vector<std::uint8_t>> Client::readRemote(RemoteFile& file, std::uint64_t offset,
                                                     std::size_t count, const std::atomic_bool& cancel,
                                                     PlaybackIo* diagnostics, PreviewLoad* progress) {
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (file.address_.empty() || offset > file.size_) return {{}, {Error::Format}};
    if (count > MaxRead) return {{}, {Error::PreviewLimit}};
    count = static_cast<std::size_t>(std::min<std::uint64_t>(count, file.size_ - offset));
    if (!count) return {};
    struct Reading {
        PreviewLoad* load;
        PlaybackIo* io;
        Reading(PreviewLoad* p, PlaybackIo* diagnostics) : load(p), io(diagnostics) {
            if (load) load->read(true);
            if (io) io->readActive(true);
        }
        ~Reading() {
            if (load) load->read(false);
            if (io) io->readActive(false);
        }
    } reading(progress, diagnostics);
    const auto end = offset + count - 1;
    const auto range = std::to_string(offset) + "-" + std::to_string(end);
    unsigned redirects = 0;
    for (;;) {
        if (cancel.load()) return {{}, {Error::Cancelled}};
        HttpRequest request{Route::Media, file.address_, {}, range, file.etag_,
                            count > 1024 * 1024 ? 80000L : 22000L, diagnostics != nullptr};
        MemorySink sink(file.size_, offset, count, file.etag_, cancel, progress, diagnostics);
        const auto started = diagnostics ? clockUs() : 0;
        auto reply = transport_.send(request, cancel, &sink);
        forget(request.url);
        if (diagnostics && !reply.timing.measured) {
            reply.timing.elapsed = clockUs() - started;
            reply.timing.received = sink.bytes.size();
        }
        const auto mark = [&](RangeResult result) {
            if (diagnostics) diagnostics->range(file.statsBase_ + offset, count, result, reply.headers.status, reply.timing);
        };
        const auto fail = [&](Problem problem) -> ResultOf<std::vector<std::uint8_t>> {
            mark(RangeResult::Failed);
            return {{}, problem};
        };
        if (cancel.load()) return fail({Error::Cancelled});
        if (sink.error) return fail(sink.error);
        if (reply.error) return fail(reply.error);
        if (isRedirect(reply.headers.status)) {
            auto next = redirectTo(Route::Media, file.address_, reply.headers.location);
            forget(reply.headers.location);
            if (++redirects > 6 || reply.headers.invalid || next.empty()
#if defined(QDNX_HLS)
                || (file.hlsPart_ && !hlsMediaUrl(next))
#endif
               ) return fail({Error::Link});
            mark(RangeResult::Redirected);
            forget(file.address_);
            file.address_ = std::move(next);
            continue;
        }
        if (auto error = httpProblem(Route::Media, reply.headers.status)) {
            mark(RangeResult::Failed);
            // Renew a previously working URL once with the same logged-in account and file ID.
            // Do not retry initial authorization refusals or rate limits.
            if (!file.renewed_ && !file.id_.empty() && file.read_ && (error.http == 401 || error.http == 403)) {
                file.renewed_ = true;
                auto fresh = openRemote({file.id_, {}, file.size_, false, {}, {}}, cancel);
                if (!fresh) return {{}, fresh.error};
                forget(file.address_);
                file.address_ = std::move(fresh.value.address_);
                redirects = 0;
                continue;
            }
            return {{}, error};
        }
        if (!sink.prepare(reply.headers)) return fail(sink.error);
        if (sink.bytes.size() != count) return fail({Error::Changed});
        if (file.etag_.empty()) file.etag_ = std::move(sink.version);
        file.read_ = true;
        mark(RangeResult::Accepted);
        return {std::move(sink.bytes), {}};
    }
}

ResultOf<std::string> Client::download(const Entry& entry, Output& out, Progress& progress,
                                       const std::atomic_bool& cancel, netdiag::SaveTiming* timing, Tick (*now)()) {
    if (timing) *timing = {};
    SaveMeter meter(timing ? now : nullptr);
    const auto began = meter.stamp();
    progress.done.store(0);
    progress.total.store(0);
    if (entry.folder) return {{}, {Error::Format}};
    if (entry.size && *entry.size > cloud::MaxFile) return {{}, {Error::TooLarge}};
    auto remote = meter.time(meter.sample.authorizationUs, [&] { return openRemote(entry, cancel); });
    if (!remote) return {{}, remote.error};
    const auto size = remote.value.size();
    if (size > cloud::MaxFile) return {{}, {Error::TooLarge}};
    auto fail = meter.time(meter.sample.openUs, [&] { return out.open(size); });
    progress.total.store(size);
    auto& address = remote.value.address_;
    std::string etag;
    unsigned redirects = 0;
    std::uint64_t offset = 0;
    bool parallelDone = false;
    if (!fail && StreamSave && size >= ParallelMinSize &&
        out.supportsRandomWrite() && transport_.supportsParallelDownload()) {
        std::string probedEtag;
        for (;;) {
            if (cancel.load()) { fail = {Error::Cancelled}; break; }
            HttpRequest probeReq{Route::Media, address, {}, "0-0", ""};
            ProbeSink probeSink(size, cancel);
            auto reply = meter.time(meter.sample.transferUs, [&] {
                return transport_.send(probeReq, cancel, &probeSink);
            });
            forget(probeReq.url);
            if (cancel.load()) { fail = {Error::Cancelled}; break; }
            if (isRedirect(reply.headers.status)) {
                auto next = redirectTo(Route::Media, address, reply.headers.location);
                forget(reply.headers.location);
                if (reply.headers.invalid || next.empty() || ++redirects > 6) {
                    fail = {Error::Link};
                    break;
                }
                forget(address);
                address = std::move(next);
                continue;
            }
            if (probeSink.ranged && probeSink.got == 1 && !probeSink.error && !reply.error) {
                probedEtag = std::move(probeSink.etag);
                break;
            }
            if (reply.headers.status == 200 || reply.headers.status == 206) {
                // Server ignored Range or omitted a strong ETag; fall back cleanly to single-GET StreamSave.
                break;
            }
            if (auto error = httpProblem(Route::Media, reply.headers.status)) {
                fail = error;
                break;
            }
            if (reply.error) {
                fail = reply.error;
                break;
            }
            break;
        }
        if (!fail && !probedEtag.empty()) {
            ParallelDownloadSpec spec{address, probedEtag, size, ParallelChunkBytes, ParallelConnections};
            fail = meter.time(meter.sample.transferUs, [&] {
                return transport_.downloadParallel(spec, out, progress, cancel,
                                                   timing ? &meter.sample.writeUs : nullptr,
                                                   timing ? now : nullptr);
            });
            forget(spec.url);
            if (!fail) {
                etag = std::move(probedEtag);
                offset = size;
                parallelDone = true;
            } else if (fail.kind == Error::NoRange && progress.done.load() == 0) {
                fail = {};
            }
        }
    }
    while (!fail && !parallelDone) {
        if (cancel.load()) { fail = {Error::Cancelled}; break; }
        // A streaming save expects the entire file, not a sequence of requested ranges.
        const auto through = !size ? 0 : StreamSave ? size - 1 : std::min(size - 1, offset + ChunkSize - 1);
        const bool range = !StreamSave && size != 0;
        HttpRequest req{Route::Media, address, {}, range ?
                        std::to_string(offset) + "-" + std::to_string(through) : "", range ? etag : ""};
        SliceSink sink(out, progress, size, offset, through, etag, cancel, meter);
        auto response = meter.time(meter.sample.transferUs, [&] { return transport_.send(req, cancel, &sink); });
        forget(req.url);
        if (cancel.load()) fail = {Error::Cancelled};
        else if (sink.error) fail = sink.error;
        else if (response.error) fail = response.error;
        else if (isRedirect(response.headers.status)) {
            auto next = redirectTo(Route::Media, address, response.headers.location);
            forget(response.headers.location);
            if (response.headers.invalid || next.empty() || ++redirects > 6) fail = {Error::Link};
            else { forget(address); address = std::move(next); continue; }
        } else if (auto error = httpProblem(Route::Media, response.headers.status)) fail = error;
        else if (!sink.prepare(response.headers) || sink.written != sink.slice.length) {
            fail = sink.error ? sink.error : Problem{Error::Changed};
        } else {
            if (etag.empty()) etag = std::move(sink.slice.etag);
            offset += sink.written;
            if (offset == size) break;
            redirects = 0;
            continue;
        }
    }
    if (fail) return {{}, fail};
    if (cancel.load()) return {{}, {Error::Cancelled}};
    auto saved = meter.time(meter.sample.finishUs, [&] { return out.finish(); });
    if (timing && saved) {
        meter.sample.total = {offset, meter.stamp() - began};
        *timing = meter.sample;
    }
    return saved;
}

}
