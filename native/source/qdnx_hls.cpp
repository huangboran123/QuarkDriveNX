#include "qdnx_client.hpp"
#include "qdnx_hls_iso.hpp"

#include <algorithm>
#include <cmath>

#include "util.hpp"

namespace qdnx {
namespace {

constexpr std::size_t MaxSegments = 4096, MaxAddressBytes = 3 * 1024 * 1024;
constexpr std::uint64_t Second = 1'000'000, MaxDuration = 12 * 60 * 60 * Second;
constexpr long LookupMs = 6000, OpenMs = 8500, PartMs = 22000;
constexpr auto LookupBudget = 18 * Second;
constexpr Tick OpenBudget = 3 * static_cast<Tick>(OpenMs) * 1000;
constexpr char PlayUrl[] = "https://drive.quark.cn/1/clouddrive/file/v2/play?pr=ucpro&fr=pc";

bool starts(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; }

bool beginsI(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && std::equal(p.begin(), p.end(), s.begin(),
        [](char a, char b) { return a == lower(b); });
}

std::string relativeMedia(std::string_view base, std::string_view url) {
    if (url.empty() || url.size() > 8192) return {};
    HlsAddress candidate;
    if (starts(url, "https://") || url.front() == '/') {
        candidate.value = redirectTo(Route::Media, base, url);
    } else {
        const auto path = url.substr(0, url.find('?'));
        if (path.empty() || path.find(':') != std::string_view::npos) return {};
        const auto origin = base.find('/', 8);
        const auto clean = base.substr(0, base.find('?'));
        candidate.value = origin < clean.size() ? std::string(clean.substr(0, clean.rfind('/') + 1)) :
            "https://" + hostOf(base) + "/";
        candidate.value += url;
    }
    if (!hlsMediaUrl(candidate.value)) return {};
    return std::move(candidate.value);
}

#if defined(QDNX_HLS_FMP4)
std::string_view mapUri(std::string_view attrs) {
    // First edition: exactly a quoted URI, no byte range or attribute expansion.
    attrs = trim(attrs);
    if (!starts(attrs, "URI=\"")) return {};
    attrs.remove_prefix(5);
    const auto end = attrs.find('"');
    if (end == std::string_view::npos || !trim(attrs.substr(end + 1)).empty()) return {};
    return attrs.substr(0, end);
}
#endif

std::optional<std::uint64_t> micros(std::string_view token) {
    token = trim(token);
    const auto dot = token.find('.');
    const auto whole = number(token.substr(0, dot));
    if (!whole || *whole > 600) return {};
    auto result = *whole * Second;
    if (dot != std::string_view::npos) {
        auto decimals = token.substr(dot + 1);
        if (decimals.empty() || decimals.size() > 12) return {};
        int shift = 100000;
        for (char c : decimals) {
            if (c < '0' || c > '9') return {};
            result += static_cast<unsigned>(c - '0') * shift;
            shift /= 10;
        }
    }
    if (!result || result > 600 * Second) return {};
    return result;
}

std::string decimalSeconds(std::uint64_t us) {
    const auto part = std::to_string(Second + us % Second);
    return std::to_string(us / Second) + "." + part.substr(1);
}

struct ZeroRange { std::uint64_t end, total; };
std::optional<ZeroRange> readZeroRange(const HttpHeaders& h) {
    if (!starts(h.range, "bytes 0-")) return {};
    const auto slash = h.range.find('/');
    if (slash == std::string::npos || slash <= 8) return {};
    const auto last = number(std::string_view(h.range).substr(8, slash - 8));
    const auto total = number(std::string_view(h.range).substr(slash + 1));
    if (!last || !total || *last >= *total ||
        (h.length && *h.length != *last + 1)) return {};
    return ZeroRange{*last, *total};
}

std::optional<std::uint64_t> prefixSize(const HttpHeaders& h, std::size_t cap) {
    if (h.status == 200 && h.range.empty()) {
        if (h.length && *h.length > HlsSegmentLimit) return {};
        return h.length ? std::min<std::uint64_t>(*h.length, cap) : cap;
    }
    if (h.status != 206) return {};
    const auto r = readZeroRange(h);
    if (!r || r->total > HlsSegmentLimit || r->end != std::min<std::uint64_t>(r->total, cap) - 1) return {};
    return r->end + 1;
}

class HlsSink final : public BodySink {
public:
    HlsSink(const std::atomic_bool& cancel, std::size_t limit, std::size_t minimum, bool probe, PlaybackIo* io)
        : cancel_(cancel), limit_(limit), minimum_(minimum), probe_(probe), io_(io) {}

    bool prepare(const HttpHeaders& h) override {
        if (prepared_) return !error;
        prepared_ = true;
        http_ = h.status;
        const auto type = trim(h.type);
        if (h.invalid || (!h.encoding.empty() && (h.encoding.size() != 8 || !beginsI(h.encoding, "identity"))) ||
            beginsI(type, "text/html") || beginsI(type, "application/json") || beginsI(type, "application/xml") ||
            beginsI(type, "text/xml") || beginsI(type, "application/xhtml")) {
            error = {Error::VideoFormat, h.status};
        } else if (probe_) {
            expected_ = prefixSize(h, limit_);
            if (!expected_ || *expected_ < minimum_) error = {Error::VideoFormat, h.status};
            else if (h.status == 200 && !h.length) expected_.reset();
        } else if (h.status == 206) {
            const auto r = readZeroRange(h);
            if (!r || r->end + 1 != r->total) error = {Error::Changed, h.status};
            else if (r->total > limit_) error = {Error::PreviewLimit, h.status};
            else expected_ = r->total;
        } else if (h.status != 200 || !h.range.empty()) {
            error = {Error::Changed, h.status};
        } else if (h.length && *h.length > limit_) {
            error = {Error::PreviewLimit, h.status};
        } else {
            expected_ = h.length;
        }
        if (!error && expected_) bytes.reserve(static_cast<std::size_t>(*expected_));
        return !error;
    }

    bool write(const char* data, std::size_t length) override {
        if (cancel_.load()) { error = {Error::Cancelled}; return false; }
        if (!prepared_ || error) return false;
        const auto remaining = limit_ - bytes.size();
        if ((!probe_ || http_ == 206) && (length > remaining ||
            (expected_ && length > *expected_ - bytes.size()))) {
            error = {length > remaining ? Error::PreviewLimit : Error::Changed, http_};
            return false;
        }
        const auto take = std::min(length, remaining);
        if (bytes.capacity() < bytes.size() + take)
            bytes.reserve(std::min(limit_, std::max(bytes.capacity() * 2, bytes.size() + take)));
        const auto* begin = reinterpret_cast<const std::uint8_t*>(data);
        bytes.insert(bytes.end(), begin, begin + take);
        if (io_) io_->receive(take);
        // A CDN may ignore the prefix Range. Don't keep reading a 200 response
        // after the exact probe window; libcurl reports our intentional stop.
        stopped = probe_ && http_ == 200 && bytes.size() == limit_;
        return !stopped;
    }

    bool complete() const { return !error && bytes.size() >= minimum_ && (!expected_ || bytes.size() == *expected_); }

    std::vector<std::uint8_t> bytes;
    Problem error;
    bool stopped = false;

private:
    const std::atomic_bool& cancel_;
    std::size_t limit_, minimum_;
    bool probe_;
    PlaybackIo* io_;
    long http_ = 0;
    bool prepared_ = false;
    std::optional<std::uint64_t> expected_;
};

}

int HlsCatalog::indexOf(HlsGrade grade) const {
    for (int i = 0; i < count; ++i) if (qualities[i].grade == grade) return i + 1;
    return 0;
}

void HlsCatalog::add(HlsQuality q) {
    if (q.grade == HlsGrade::Original || count >= static_cast<int>(qualities.size()) || indexOf(q.grade)) return;
    for (int i = 0; i < count; ++i) if (qualities[i].height == q.height) return;
    qualities[count++] = q;
    if (count == 2 && qualities[0].height > qualities[1].height) std::swap(qualities[0], qualities[1]);
}

void HlsCatalog::remove(HlsGrade grade) {
    const int i = indexOf(grade);
    if (!i) return;
    for (int j = i; j < count; ++j) qualities[j - 1] = qualities[j];
    qualities[--count] = {};
}

std::string hlsLabel(HlsQuality q) {
    return q.grade == HlsGrade::Original || q.height < 1 ? "原画" : std::to_string(q.height) + "P";
}

std::string hlsLookupText(const HlsLookupIssue& issue) {
    if (!issue.problem) return "未找到可用的云端转码";
    if (issue.step == HlsLookupStep::Timeline) return "可用转码时长不足，已保留原画";
    const auto* stage = issue.step == HlsLookupStep::Offers ? "查询转码档位" :
        issue.step == HlsLookupStep::Playlist ? "读取转码清单" :
        issue.step == HlsLookupStep::Segment ? "验证转码分片" :
        issue.step == HlsLookupStep::Switch ? "切换画质" : "画质查询";
    std::string text = std::string(stage) + "失败：";
    if (issue.problem.http == 429) return text + "请求过于频繁，请稍后重查";
    if (issue.problem.kind == Error::Expired) return text + "网盘登录已失效";
    if (issue.problem.kind == Error::Restricted) return text + "服务器未授权";
    if (issue.problem.kind == Error::VideoFormat) return text + "转码格式不受支持";
    return text + explain(issue.problem);
}

bool hlsFullLength(double originalSeconds, std::uint64_t candidateUs) {
    if (!std::isfinite(originalSeconds) || originalSeconds <= 0. || !candidateUs) return true;
    return static_cast<double>(candidateUs) / Second + std::max(2., originalSeconds * .015) >= originalSeconds;
}

bool hlsMediaUrl(std::string_view url) {
    if (!routeAllows(Route::Media, url)) return false;
    const auto host = hostOf(url);
    return host != "drive.quark.cn" && host != "drive-pc.quark.cn" &&
           host != "pan.quark.cn" && host != "uop.quark.cn" && host != "su.quark.cn";
}

std::string hlsMediaRedirect(std::string_view from, std::string_view location) {
    return relativeMedia(from, location);
}

bool hlsTransportStream(const std::vector<std::uint8_t>& bytes) {
    return hlsTransportStream(bytes.data(), bytes.size());
}

std::size_t HlsPlaylist::atTime(double seconds) const {
    if (segments.empty() || !(seconds > 0.) || !std::isfinite(seconds)) return 0;
    const auto goal = static_cast<std::uint64_t>(std::min(seconds * Second, static_cast<double>(durationUs)));
    std::uint64_t end = 0;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        end += segments[i].durationUs;
        if (goal < end) return i;
    }
    return segments.size() - 1;
}

std::uint64_t HlsPlaylist::timeBefore(std::size_t segment) const {
    std::uint64_t time = 0;
    for (std::size_t i = 0; i < segment && i < segments.size(); ++i) time += segments[i].durationUs;
    return time;
}

bool HlsPlaylist::sameTimeline(const HlsPlaylist& other) const {
    if (!(quality == other.quality) || fid != other.fid || sequence != other.sequence ||
        fmp4() != other.fmp4() || segments.size() != other.segments.size()) return false;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (segments[i].durationUs != other.segments[i].durationUs ||
            segments[i].discontinuity != other.segments[i].discontinuity) return false;
    }
    return true;
}

ResultOf<std::unique_ptr<HlsPlaylist>> readHlsPlaylist(std::string_view body, std::string_view base) {
    if (!hlsMediaUrl(base)) return {{}, {Error::Link}};
    if (body.size() > HlsPlaylistLimit) return {{}, {Error::PreviewLimit}};
    auto plan = std::make_unique<HlsPlaylist>();
    std::uint64_t pending = 0;
    bool header = false, end = false, discontinuity = false, gotSequence = false;
    std::size_t addressBytes = 0;
    while (!body.empty()) {
        const auto newline = body.find('\n');
        auto line = trim(body.substr(0, newline));
        body.remove_prefix(newline == std::string_view::npos ? body.size() : newline + 1);
        if (!header) {
            if (line != "#EXTM3U") return {{}, {Error::VideoFormat}};
            header = true;
            continue;
        }
        if (line.empty()) continue;
        if (line.size() > 8192 || end || line.find('\0') != std::string_view::npos)
            return {{}, {Error::VideoFormat}};
        constexpr std::string_view target = "#EXT-X-TARGETDURATION:", seq = "#EXT-X-MEDIA-SEQUENCE:",
                                   inf = "#EXTINF:", vod = "#EXT-X-PLAYLIST-TYPE:", key = "#EXT-X-KEY:";
        if (line.front() != '#') {
            if (!pending || plan->segments.size() >= MaxSegments || plan->durationUs + pending > MaxDuration)
                return {{}, {Error::VideoFormat}};
            HlsAddress address(relativeMedia(base, line));
            if (address.value.empty()) return {{}, {Error::Link}};
            addressBytes += address.value.size();
            if (addressBytes > MaxAddressBytes) return {{}, {Error::PreviewLimit}};
            plan->segments.push_back({std::move(address), pending, discontinuity});
            plan->durationUs += pending;
            pending = 0;
            discontinuity = false;
        } else if (starts(line, inf)) {
            const auto fields = line.substr(inf.size());
            const auto comma = fields.find(',');
            const auto length = micros(fields.substr(0, comma));
            if (pending || !length || comma == std::string_view::npos) return {{}, {Error::VideoFormat}};
            pending = *length;
        } else if (starts(line, target)) {
            const auto seconds = number(trim(line.substr(target.size())));
            if (plan->targetSeconds || !seconds || *seconds == 0 || *seconds > 600)
                return {{}, {Error::VideoFormat}};
            plan->targetSeconds = static_cast<unsigned>(*seconds);
        } else if (starts(line, seq)) {
            const auto n = number(trim(line.substr(seq.size())));
            if (gotSequence || !plan->segments.empty() || !n || *n > 2'000'000'000)
                return {{}, {Error::VideoFormat}};
            plan->sequence = static_cast<unsigned>(*n);
            gotSequence = true;
        } else if (line == "#EXT-X-ENDLIST") {
            if (pending || discontinuity) return {{}, {Error::VideoFormat}};
            end = true;
        } else if (line == "#EXT-X-DISCONTINUITY") {
            if (discontinuity) return {{}, {Error::VideoFormat}};
            discontinuity = true;
        } else if (starts(line, vod)) {
            if (line != "#EXT-X-PLAYLIST-TYPE:VOD") return {{}, {Error::VideoFormat}};
        } else if (starts(line, key)) {
            if (line != "#EXT-X-KEY:METHOD=NONE") return {{}, {Error::VideoFormat}};
#if defined(QDNX_HLS_FMP4)
        } else if (starts(line, "#EXT-X-MAP:")) {
            const auto uri = mapUri(line.substr(std::string_view("#EXT-X-MAP:").size()));
            if (uri.empty() || (!plan->fmp4() && !plan->segments.empty())) return {{}, {Error::VideoFormat}};
            HlsAddress init(relativeMedia(base, uri));
            if (init.value.empty()) return {{}, {Error::Link}};
            if (plan->fmp4()) {
                if (plan->initAddress.value != init.value) return {{}, {Error::VideoFormat}};
            } else {
                addressBytes += init.value.size();
                if (addressBytes > MaxAddressBytes) return {{}, {Error::PreviewLimit}};
                plan->initAddress = std::move(init);
            }
#endif
        } else {
            const auto tag = line.substr(0, line.find(':'));
            for (const auto blocked : {"#EXTM3U", "#EXT-X-MAP", "#EXT-X-KEY", "#EXT-X-SESSION-KEY", "#EXT-X-BYTERANGE",
                    "#EXT-X-MEDIA", "#EXT-X-STREAM-INF", "#EXT-X-I-FRAME-STREAM-INF", "#EXT-X-I-FRAMES-ONLY",
                    "#EXT-X-GAP", "#EXT-X-SKIP", "#EXT-X-PART", "#EXT-X-PRELOAD-HINT", "#EXT-X-DEFINE",
                    "#EXT-X-CONTENT-STEERING"}) {
                if (tag == blocked) return {{}, {Error::VideoFormat}};
            }
            // Non-stream comments and presentation hints are not copied to libavformat.
        }
    }
    if (!end || !plan->targetSeconds || plan->segments.empty()) return {{}, {Error::VideoFormat}};
    for (const auto& part : plan->segments)
        if ((part.durationUs + Second / 2) / Second > plan->targetSeconds) return {{}, {Error::VideoFormat}};
    return {std::move(plan), {}};
}

std::string hlsMemoryManifest(const HlsPlaylist& plan, std::string_view prefix, std::size_t firstSegment) {
    if (firstSegment >= plan.segments.size()) return {};
    std::string out = plan.fmp4() ? "#EXTM3U\n#EXT-X-VERSION:7\n" : "#EXTM3U\n#EXT-X-VERSION:3\n";
    out += "#EXT-X-PLAYLIST-TYPE:VOD\n#EXT-X-TARGETDURATION:" + std::to_string(plan.targetSeconds) +
        "\n#EXT-X-MEDIA-SEQUENCE:" + std::to_string(plan.sequence + firstSegment) + "\n";
    if (plan.fmp4()) {
        out += "#EXT-X-MAP:URI=\"";
        out += prefix;
        out += "init.mp4\"\n";
    }
    for (std::size_t i = firstSegment; i < plan.segments.size(); ++i) {
        const auto& segment = plan.segments[i];
        if (segment.discontinuity) out += "#EXT-X-DISCONTINUITY\n";
        out += "#EXTINF:" + decimalSeconds(segment.durationUs) + ",\n";
        out += prefix;
        out += std::to_string(i);
        out += plan.fmp4() ? ".mp4\n" : ".ts\n";
    }
    return out + "#EXT-X-ENDLIST\n";
}

std::optional<HlsMemoryPart> hlsMemoryPart(const HlsPlaylist& plan, std::string_view name) {
    if (plan.fmp4() && name == "init.mp4") return HlsMemoryPart{0, true};
    const std::string_view ext = plan.fmp4() ? ".mp4" : ".ts";
    if (name.size() <= ext.size() || name.substr(name.size() - ext.size()) != ext) return {};
    name.remove_suffix(ext.size());
    if (name.size() > 1 && name.front() == '0') return {};
    const auto index = number(name);
    if (!index || *index >= plan.segments.size()) return {};
    return HlsMemoryPart{static_cast<std::size_t>(*index), false};
}

ResultOf<std::vector<HlsOffer>> Client::hlsOffers(std::string_view fid, const std::atomic_bool& cancel, long timeoutMs) {
    if (!cloud::validId(fid)) return {{}, {Error::Format}};
    auto request = "{\"fid\":\"" + std::string(fid) +
        "\",\"resolutions\":\"normal,low,high,super,2k,4k\",\"supports\":\"fmp4\"}";
    auto reply = json(Route::Drive, PlayUrl, cancel, std::move(request), timeoutMs);
    if (reply.error) return {{}, reply.error};
    auto result = readHlsOffers(reply.body, fid);
    forget(reply.body);
    if (cancel.load()) return {{}, {Error::Cancelled}};
    return result;
}

ResultOf<std::vector<std::uint8_t>> Client::hlsFetch(HlsAddress& address, const std::atomic_bool& cancel,
                      HlsPayload payload, bool probe, long timeoutMs, PlaybackIo* io, std::uint64_t offset,
                      HlsPartProbe* part) {
    const auto limit = payload == HlsPayload::Manifest ? HlsPlaylistLimit :
                       payload == HlsPayload::Mp4Init ? HlsInitLimit : !probe ? HlsSegmentLimit :
                       payload == HlsPayload::Mp4Fragment ? HlsFmp4ProbeBytes : HlsProbeBytes;
    const auto minimum = payload == HlsPayload::TransportStream ? HlsProbeBytes :
                         payload == HlsPayload::Mp4Fragment ? hlsiso::MediaMin : 1;
    const auto deadline = clockUs() + static_cast<Tick>(timeoutMs) * 1000;
    struct Active {
        PlaybackIo* io;
        explicit Active(PlaybackIo* p) : io(p) { if (io) io->readActive(true); }
        ~Active() { if (io) io->readActive(false); }
    } active(io);
    const auto range = probe ? "0-" + std::to_string(limit - 1) : std::string{};
    for (unsigned redirects = 0; redirects <= 3; ++redirects) {
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (!hlsMediaUrl(address.value)) return {{}, {Error::Link}};
        const auto started = clockUs();
        if (started >= deadline) return {{}, {Error::Timeout}};
        HttpRequest request{Route::Media, address.value, {}, range, {},
            static_cast<long>((deadline - started + 999) / 1000), io != nullptr};
        HlsSink sink(cancel, limit, minimum, probe, io);
        auto reply = transport_.send(request, cancel, &sink);
        forget(request.url);
        HlsAddress location(std::move(reply.headers.location));
        if (io && !reply.timing.measured) {
            reply.timing.elapsed = clockUs() - started;
            reply.timing.received = sink.bytes.size();
        }
        const auto record = [&](RangeResult result) {
            if (io) io->range(offset, sink.bytes.size(), result, reply.headers.status, reply.timing);
        };
        const auto fail = [&](Problem p) -> ResultOf<std::vector<std::uint8_t>> {
            record(RangeResult::Failed);
            return {{}, p};
        };
        if (cancel.load()) return fail({Error::Cancelled});
        if (sink.error) return fail(sink.error);
        if (reply.error && !(sink.stopped && reply.error.kind == Error::Network)) return fail(reply.error);
        if (isRedirect(reply.headers.status)) {
            HlsAddress next(relativeMedia(address.value, location.value));
            if (reply.headers.invalid || next.value.empty() || redirects == 3) return fail({Error::Link});
            record(RangeResult::Redirected);
            address = std::move(next);
            continue;
        }
        if (auto error = httpProblem(Route::Media, reply.headers.status)) return fail(error);
        if (!sink.prepare(reply.headers)) return fail(sink.error);
        if (!sink.complete()) return fail({Error::Changed, reply.headers.status});
        if (payload == HlsPayload::TransportStream && !hlsTransportStream(sink.bytes))
            return fail({Error::VideoFormat, reply.headers.status});
        if (payload == HlsPayload::Mp4Init && !hlsiso::initialization(sink.bytes.data(), sink.bytes.size()))
            return fail({Error::VideoFormat, reply.headers.status});
        if (payload == HlsPayload::Mp4Fragment) {
            auto total = reply.headers.length;
            if (reply.headers.status == 206) {
                const auto range = readZeroRange(reply.headers);
                if (!range) return fail({Error::Changed, reply.headers.status});
                total = range->total;
            } else if (!total && !sink.stopped) total = sink.bytes.size();
            if (hlsiso::fragment(sink.bytes.data(), sink.bytes.size(), total) != hlsiso::Prefix::Valid)
                return fail({Error::VideoFormat, reply.headers.status});
        }
        if (part) {
            if (reply.headers.status == 206) {
                const auto range = readZeroRange(reply.headers);
                if (!range || range->total > HlsSegmentLimit) return fail({Error::Changed, reply.headers.status});
                *part = {range->total, true};
            } else if (reply.headers.status == 200 && reply.headers.range.empty()) {
                // Some authorized CDN segments ignore Range. A complete
                // representation is valid from byte zero, not random-access.
                *part = {reply.headers.length, false};
            } else return fail({Error::Changed, reply.headers.status});
        }
        record(RangeResult::Accepted);
        return {std::move(sink.bytes), {}};
    }
    return {{}, {Error::Link}};
}

ResultOf<std::unique_ptr<HlsPlaylist>> Client::hlsPlaylist(const HlsOffer& offer,
                                    const std::atomic_bool& cancel, long timeoutMs) {
    HlsAddress address(offer.playlist.value);
    auto payload = hlsFetch(address, cancel, HlsPayload::Manifest, false, timeoutMs);
    if (!payload) return {{}, payload.error};
    auto plan = readHlsPlaylist({reinterpret_cast<const char*>(payload.value.data()), payload.value.size()},
                               address.value);
    auto* secret = static_cast<volatile std::uint8_t*>(payload.value.data());
    for (std::size_t i = 0; i < payload.value.size(); ++i) secret[i] = 0;
    if (plan) plan.value->quality = offer.quality;
    return plan;
}

Problem Client::hlsInitialization(HlsPlaylist& plan, const std::atomic_bool& cancel, long timeoutMs) {
    if (!plan.fmp4()) return {};
    HlsAddress init(plan.initAddress.value);
    auto bytes = hlsFetch(init, cancel, HlsPayload::Mp4Init, false, timeoutMs);
    if (bytes) plan.initBytes = std::move(bytes.value);
    return bytes.error;
}

Problem Client::probeHlsSegment(const HlsPlaylist& plan, std::size_t index, const std::atomic_bool& cancel,
                                long timeoutMs) {
    HlsAddress part(plan.segments[index].address.value);
    return hlsFetch(part, cancel, plan.fmp4() ? HlsPayload::Mp4Fragment : HlsPayload::TransportStream,
                    true, timeoutMs).error;
}

ResultOf<HlsCatalog> Client::discoverHls(std::string_view fid, const std::atomic_bool& cancel, HlsLookupIssue* issue) {
    const auto deadline = clockUs() + LookupBudget;
    const auto budget = [&] {
        const auto now = clockUs();
        return now < deadline ? std::min(LookupMs, static_cast<long>((deadline - now + 999) / 1000)) : 0L;
    };
    if (issue) *issue = {};
    const auto record = [&](HlsLookupStep step, Problem error) {
        if (issue) *issue = {step, error};
    };
    auto offers = hlsOffers(fid, cancel, LookupMs);
    if (!offers) {
        record(HlsLookupStep::Offers, offers.error);
        return {{}, offers.error};
    }
    HlsCatalog catalog;
    for (const auto& offer : offers.value) {
        if (cancel.load()) break;
        const auto left = budget();
        if (!left) { record(HlsLookupStep::Playlist, {Error::Timeout}); break; }
        auto plan = hlsPlaylist(offer, cancel, left);
        if (!plan) {
            record(HlsLookupStep::Playlist, plan.error);
            if (plan.error.http == 429) break;
            continue;
        }
        if (plan.value->fmp4()) {
            const auto initTime = budget();
            if (!initTime) { record(HlsLookupStep::Segment, {Error::Timeout}); break; }
            if (const auto error = hlsInitialization(*plan.value, cancel, initTime)) {
                record(HlsLookupStep::Segment, error);
                if (error.http == 429) break;
                continue;
            }
        }
        const auto more = budget();
        if (!more) { record(HlsLookupStep::Segment, {Error::Timeout}); break; }
        const auto problem = probeHlsSegment(*plan.value, 0, cancel, more);
        if (!problem) {
            auto quality = offer.quality;
            quality.durationUs = plan.value->durationUs;
            catalog.add(quality);
        }
        else {
            record(HlsLookupStep::Segment, problem);
            if (problem.http == 429) break;
        }
    }
    if (catalog.count && issue) *issue = {};
    return cancel.load() ? ResultOf<HlsCatalog>{{}, {Error::Cancelled}} : ResultOf<HlsCatalog>{catalog, {}};
}

ResultOf<std::unique_ptr<HlsPlaylist>> Client::openHls(std::string_view fid, HlsQuality quality, double position,
                                                     const std::atomic_bool& cancel, bool probe) {
    const auto deadline = clockUs() + OpenBudget;
    const auto remaining = [&] {
        const auto now = clockUs();
        return now < deadline ? std::min(OpenMs, static_cast<long>((deadline - now + 999) / 1000)) : 0L;
    };
    auto offers = hlsOffers(fid, cancel, OpenMs);
    if (!offers) return {{}, offers.error};
    for (const auto& offer : offers.value) {
        if (!(offer.quality == quality)) continue;
        const auto listTime = remaining();
        if (!listTime) return {{}, {Error::Timeout}};
        auto plan = hlsPlaylist(offer, cancel, listTime);
        if (!plan) return plan;
        plan.value->fid = fid;
        // Never silently use a truncated playlist at the saved position.
        if (probe && position > static_cast<double>(plan.value->durationUs) / Second + 2.)
            return {{}, {Error::Changed}};
        if (plan.value->fmp4()) {
            const auto initTime = remaining();
            if (!initTime) return {{}, {Error::Timeout}};
            if (const auto error = hlsInitialization(*plan.value, cancel, initTime)) return {{}, error};
        }
        if (probe) {
            const auto probeTime = remaining();
            if (!probeTime) return {{}, {Error::Timeout}};
            if (const auto error = probeHlsSegment(*plan.value, plan.value->atTime(position), cancel, probeTime))
                return {{}, error};
        }
        if (cancel.load()) return {{}, {Error::Cancelled}};
        return plan;
    }
    return {{}, {Error::Restricted}};
}

ResultOf<HlsSegmentInput> Client::openHlsSegment(const HlsPlaylist& plan, std::size_t segment,
                                               const std::atomic_bool& cancel, PlaybackIo* io) {
    if (segment >= plan.segments.size()) return {{}, {Error::Format}};
    HlsAddress address(plan.segments[segment].address.value);
    const auto offset = static_cast<std::uint64_t>(segment) * HlsSegmentLimit;
    HlsPartProbe info;
    const auto probe = hlsFetch(address, cancel,
        plan.fmp4() ? HlsPayload::Mp4Fragment : HlsPayload::TransportStream, true, PartMs, io, offset, &info);
    if (!probe) return {{}, probe.error};
    // A chunked 200 cannot supply a safe seekable size. The HLS demuxer can
    // instead open one fully validated, size-bounded, in-memory segment.
    if (!info.size) return {};
    RemoteFile file;
    file.size_ = *info.size;
    file.address_ = std::move(address.value);
    file.statsBase_ = offset;
    file.hlsPart_ = true;
    return {{info.ranged ? HlsSegmentAccess::Ranged : HlsSegmentAccess::Sequential, std::move(file)}, {}};
}

ResultOf<std::vector<std::uint8_t>> Client::readHlsSegment(const HlsPlaylist& plan, std::size_t segment,
                                                   const std::atomic_bool& cancel, PlaybackIo* io) {
    if (segment >= plan.segments.size()) return {{}, {Error::Format}};
    HlsAddress address(plan.segments[segment].address.value);
    return hlsFetch(address, cancel,
                    plan.fmp4() ? HlsPayload::Mp4Fragment : HlsPayload::TransportStream, false, PartMs, io,
                    static_cast<std::uint64_t>(segment) * HlsSegmentLimit);
}

}
