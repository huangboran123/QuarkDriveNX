#include "qdnx_client.hpp"
#include "qdnx_rangediag.hpp"

#include <cstdlib>
#include <iostream>
#include <utility>

#define REQUIRE(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)
using namespace qdnx;
using namespace qdnx::rangediag;

namespace {
constexpr std::uint64_t FileSize = 96u * 1024u * 1024u;
constexpr std::string_view Origin = "https://download-pc.quark.cn/x?s=mock", Cdn = "https://data.oss-cn-hangzhou.aliyuncs.com/f?s=mock";
constexpr std::string_view Etag = "\"test-instance\"";
const Entry File{"file-1", "合成样本.mp4", FileSize, false};
Tick clock = 100;
Tick now() { return clock; }
std::string nonce() { return "test-request"; }

enum class Case {
    Gain, Slow, Disagree, NoOverlap, TooQuick, Http200, BadBounds, WrongTotal, BadLength, Encoding,
    WeakTag, ChangedTag, ShortBody, Reused, Denied, Cancel, Deadline, Redirect, BlockedRedirect, ChangedRoute
};

struct SampledRequest { std::size_t count; std::array<std::string,2> ranges; };

class Fixture final : public Http {
public:
    Fixture(Case kind, std::atomic_bool& cancel) : kind_(kind), cancel_(cancel) {}

    HttpResponse send(const HttpRequest& req, const std::atomic_bool&, BodySink* sink) override {
        REQUIRE(req.url == "https://drive-pc.quark.cn/1/clouddrive/file/download?pr=ucpro&fr=pc" && req.route == Route::Drive);
        REQUIRE(req.body == R"({"fids":["file-1"]})" && !sink && !authorizations);
        ++authorizations;
        HttpResponse reply;
        reply.headers.status = 200;
        reply.body = R"({"status":200,"code":0,"data":[{"fid":"file-1","size":)" + std::to_string(FileSize) +
                     R"(,"download_url":")" + std::string(Origin) + R"("}]})";
        clock += 50'000;
        return reply;
    }

    void measureRanges(RangeBatch& legs, std::size_t count, const std::atomic_bool& cancel) override {
        REQUIRE(!cancel.load() && count && count <= 2 && authorizations == 1);
        const bool pilot = legs[0].request.range == "0-0";
        const bool redirect = kind_ == Case::Redirect && !seen.empty();
        SampledRequest call{count, {}};
        for (std::size_t i = 0; i < count; ++i) {
            const auto& r = legs[i].request;
            REQUIRE(r.route == Route::Media && r.url == (redirect ? Cdn : Origin));
            REQUIRE(r.body.empty() && r.timeoutMs > 0 && r.timeoutMs <= StageUs / 1000 && r.measure && legs[i].sink);
            REQUIRE(r.ifRange == (pilot ? std::string_view{} : Etag));
            call.ranges[i] = r.range;
        }
        seen.push_back(std::move(call));
        clock += 100'000;
        if (kind_ == Case::Deadline) clock += BudgetUs;
        if (seen.size() == 1 && (kind_ == Case::Redirect || kind_ == Case::BlockedRedirect)) {
            legs[0].reply.headers.status = 302;
            legs[0].reply.headers.location = kind_ == Case::Redirect ? std::string(Cdn) : "https://untrusted.invalid/";
            return;
        }
        if (kind_ == Case::ChangedRoute && !pilot) {
            legs[0].reply.headers.status = 302;
            legs[0].reply.headers.location = Cdn;
            return;
        }
        if (kind_ == Case::Denied) { legs[0].reply.headers.status = 429; return; }
        std::array<std::uint64_t,2> remaining{};
        static std::array<char,Window/2> body{};
        const auto write = [&](std::size_t i, std::uint64_t n) {
            REQUIRE(n <= body.size() && legs[i].sink->write(body.data(), static_cast<std::size_t>(n)));
            remaining[i] -= n;
            legs[i].reply.timing.received += n;
        };
        for (std::size_t i = 0; i < count; ++i) {
            const auto& req = legs[i].request;
            const auto dash = req.range.find('-');
            const auto first = *number(std::string_view(req.range).substr(0,dash));
            const auto last = *number(std::string_view(req.range).substr(dash+1));
            remaining[i] = last - first + 1;
            auto& h = legs[i].reply.headers;
            h.status = kind_ == Case::Http200 ? 200 : 206;
            h.length = remaining[i] + (kind_ == Case::BadLength ? 1 : 0);
            h.range = "bytes " + std::to_string(first + (kind_ == Case::BadBounds ? 1 : 0)) + "-" +
                      std::to_string(last) + "/" + std::to_string(FileSize + (kind_ == Case::WrongTotal ? 1 : 0));
            h.encoding = kind_ == Case::Encoding ? "gzip" : "identity";
            h.etag = kind_ == Case::WeakTag ? "W/\"possible\"" :
                kind_ == Case::ChangedTag && seen.size() == 3 && i == 1 ? "\"changed\"" : std::string(Etag);
            if (!legs[i].sink->prepare(h)) { legs[i].reply.error = {Error::Network}; return; }
            legs[i].reply.timing.measured = legs[i].reply.timing.connected = true;
            legs[i].reply.timing.newConnections = kind_ == Case::Reused && i ? 0 : 1;
        }
        if (pilot) { write(0,1); return; }
        if (kind_ == Case::Cancel) { cancel_.store(true); return; }
        if (kind_ == Case::ShortBody) { write(0,Window/2); return; }
        const bool quick = kind_ == Case::TooQuick;
        const bool slow = kind_ == Case::Slow || (kind_ == Case::Disagree && seen.size() == 4);
        write(0,remaining[0]/2);
        if (count == 2 && kind_ != Case::NoOverlap) {
            clock += 10'000;
            write(1,remaining[1]/2);
            clock += slow ? 1'920'000 : 900'000;
        } else clock += quick ? 100'000 : 2'000'000;
        write(0,remaining[0]);
        if (count == 2) {
            clock += 10'000;
            if (kind_ == Case::NoOverlap) { write(1,remaining[1]/2); clock += 90'000; }
            write(1,remaining[1]);
        }
    }

    void clear() override {}
    unsigned authorizations = 0;
    std::vector<SampledRequest> seen;
private:
    Case kind_;
    std::atomic_bool& cancel_;
};

void run(Case kind, Verdict expect, Error error = Error::None, long status = 206) {
    clock = 100;
    std::atomic_bool stop{false};
    std::atomic<Tick> began{0};
    Progress progress;
    Fixture http(kind, stop);
    Client client(http, nonce);
    const auto got = client.compareDownload(File, progress, began, stop, now);
    if (got.error.kind != error || got.value.probeStatus != status || got.value.verdict != expect)
        std::cerr << "Case " << int(kind) << ": error=" << int(got.error.kind) << " probe=" << got.value.probeStatus
                  << " verdict=" << int(got.value.verdict) << '\n';
    REQUIRE(got.error.kind == error && got.value.probeStatus == status && got.value.verdict == expect);
    REQUIRE(http.authorizations == 1 && began && progress.done <= PayloadBudget && progress.total == PayloadBudget);
    if (got) {
        const auto i = kind == Case::Redirect ? 1u : 0u;
        REQUIRE(got.value.rangeVerified && got.value.pairs == 2 && http.seen.size() == i+5 && progress.done == PayloadBudget);
        REQUIRE(http.seen[i].count == 1 && http.seen[i].ranges[0] == "0-0");
        REQUIRE(http.seen[i+1].count == 1 && http.seen[i+2].count == 2 && http.seen[i+3].count == 2 && http.seen[i+4].count == 1);
        const auto exact = [](std::uint64_t a, std::uint64_t b) { return std::to_string(a) + "-" + std::to_string(b); };
        REQUIRE(http.seen[i+1].ranges[0] == exact(0,Window-1));
        REQUIRE(http.seen[i+2].ranges[0] == exact(0,Window/2-1) && http.seen[i+2].ranges[1] == exact(Window/2,Window-1));
        REQUIRE(http.seen[i+3].ranges[0] == exact(Window,Window+Window/2-1) && http.seen[i+3].ranges[1] == exact(Window+Window/2,2*Window-1));
        REQUIRE(http.seen[i+4].ranges[0] == exact(Window,2*Window-1));
        REQUIRE(got.value.singleMBps() && got.value.dualMBps());
        if (expect == Verdict::Gain) REQUIRE(*got.value.dualMBps() > *got.value.singleMBps() * 1.2);
    } else {
        REQUIRE(!got.value.singleMBps() && !got.value.dualMBps());
        if (kind == Case::Http200 || kind == Case::BadBounds || kind == Case::WrongTotal || kind == Case::BadLength ||
            kind == Case::Encoding || kind == Case::WeakTag || kind == Case::Denied || kind == Case::BlockedRedirect || kind == Case::Deadline)
            REQUIRE(http.seen.size() == 1 && !got.value.rangeVerified);
    }
}
} // namespace

int main() {
    run(Case::Gain,Verdict::Gain);
    run(Case::Slow,Verdict::NoGain);
    run(Case::Disagree,Verdict::NoGain);
    run(Case::NoOverlap,Verdict::Unclear);
    run(Case::TooQuick,Verdict::Unclear);
    run(Case::Http200,Verdict::None,Error::NoRange,200);
    run(Case::BadBounds,Verdict::None,Error::Changed);
    run(Case::WrongTotal,Verdict::None,Error::Changed);
    run(Case::BadLength,Verdict::None,Error::Changed);
    run(Case::Encoding,Verdict::None,Error::Changed);
    run(Case::WeakTag,Verdict::None,Error::Changed);
    run(Case::ChangedTag,Verdict::None,Error::Changed);
    run(Case::ShortBody,Verdict::None,Error::Changed);
    run(Case::Reused,Verdict::None,Error::Network);
    run(Case::Denied,Verdict::None,Error::Restricted,429);
    run(Case::Cancel,Verdict::None,Error::Cancelled);
    run(Case::Deadline,Verdict::None,Error::Timeout);
    run(Case::Redirect,Verdict::Gain);
    run(Case::BlockedRedirect,Verdict::None,Error::Link,302);
    run(Case::ChangedRoute,Verdict::None,Error::Changed);

    std::atomic_bool stop{false};
    Progress progress;
    std::atomic<Tick> began{0};
    Fixture http(Case::Gain,stop);
    Client client(http,nonce);
    const auto small = client.compareDownload({"file-1","小文件.txt",Window,false},progress,began,stop,now);
    REQUIRE(small && small.value.verdict == Verdict::TooSmall && !http.authorizations && http.seen.empty());
    std::cout << "Range comparison: authorized once, 206/ETag strict, AB/BA matched, overlap and connection counts verified, no storage.\n";
}
