#include "qdnx_rangediag.hpp"
#include "qdnx_client.hpp"

#include <algorithm>

namespace qdnx {
namespace {

struct Span { std::uint64_t first, last; };

bool strongTag(std::string_view tag) {
    return tag.size() >= 2 && tag.front() == '"' && tag.back() == '"' &&
           std::all_of(tag.begin() + 1, tag.end() - 1, [](unsigned char c) { return c > 32 && c < 127 && c != '"'; });
}

class CountedRange final : public BodySink {
public:
    CountedRange(Span span, std::uint64_t total, std::string_view version, Progress& progress, Tick (*now)())
        : span_(span), total_(total), version_(version), progress_(progress), now_(now) {}

    bool prepare(const HttpHeaders& h) override {
        if (prepared_) return !error;
        prepared_ = true;
        if (h.status == 200 && !h.invalid) error = {version_.empty() ? Error::NoRange : Error::Changed, 200};
        else if (isRedirect(h.status)) error = {Error::Changed, h.status};
        else if (h.status != 206) {
            error = httpProblem(Route::Media, h.status);
            if (!error) error = {Error::Changed, h.status};
        } else {
            const auto checked = checkSlice(h, total_, span_.first, span_.last, version_);
            error = checked.error;
            if (!error && (!strongTag(checked.value.etag) || checked.value.length != expected()))
                error = {Error::Changed, 206};
            if (!error) tag = checked.value.etag;
        }
        return !error;
    }

    bool write(const char*, std::size_t bytes) override {
        if (!prepared_ || error || bytes > expected() - got) { error = {Error::Changed}; return false; }
        if (bytes) {
            lastData = now_();
            if (!got) firstData = lastData;
            got += bytes;
            progress_.done.fetch_add(bytes, std::memory_order_relaxed);
        }
        return true;
    }

    std::uint64_t expected() const { return span_.last - span_.first + 1; }
    std::uint64_t got = 0;
    Tick firstData = 0, lastData = 0;
    Problem error;
    std::string tag;

private:
    Span span_;
    std::uint64_t total_;
    std::string_view version_;
    Progress& progress_;
    Tick (*now_)();
    bool prepared_ = false;
};

struct Run {
    Problem error;
    long status = 0;
    Tick wall = 0, data = 0;
    bool overlap = false;
    std::string tag, redirect;
};

Tick elapsed(Tick start, Tick now) { return now >= start ? now - start : 0; }

Run receiveOnly(Http& http, std::string_view url, std::uint64_t total, std::string_view version,
                Span left, Span right, std::size_t count, Progress& progress,
                const std::atomic_bool& cancel, Tick began, Tick (*now)()) {
    Run r;
    if (cancel.load()) { r.error = {Error::Cancelled}; return r; }
    const auto stamp = now();
    const auto used = elapsed(began, stamp);
    if (used >= rangediag::BudgetUs) { r.error = {Error::Timeout}; return r; }
    const auto allowance = std::min(rangediag::BudgetUs - used, rangediag::StageUs);
    const auto timeoutMs = static_cast<long>((allowance + 999) / 1000);
    RangeBatch legs{};
    std::array<CountedRange,2> sinks{{{left, total, version, progress, now}, {right, total, version, progress, now}}};
    const Span spans[]{left, right};
    for (std::size_t i = 0; i < count; ++i) {
        const auto s = spans[i];
        legs[i].request = {Route::Media, std::string(url), {}, std::to_string(s.first) + "-" + std::to_string(s.last),
                           std::string(version), timeoutMs, true};
        legs[i].sink = &sinks[i];
    }
    const auto t0 = now();
    http.measureRanges(legs, count, cancel);
    const auto t1 = now();
    r.wall = elapsed(t0, t1);
    r.status = legs[0].reply.headers.status;
    for (std::size_t i = 0; i < count; ++i) forget(legs[i].request.url);

    for (std::size_t i = 0; i < count; ++i) {
        auto& h = legs[i].reply.headers;
        // Resolve redirects only while verifying the original authorized link;
        // all timed samples use the exact same final URL and validator.
        if (!i && count == 1 && version.empty() && !h.invalid && !legs[i].reply.error && isRedirect(h.status))
            r.redirect = std::move(h.location);
        forget(h.location);
    }
    if (cancel.load()) { forget(r.redirect); r.error = {Error::Cancelled}; return r; }
    if (elapsed(began, t1) > rangediag::BudgetUs) { forget(r.redirect); r.error = {Error::Timeout}; return r; }
    if (!r.redirect.empty()) return r;

    Tick first = sinks[0].firstData, last = sinks[0].lastData;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& reply = legs[i].reply;
        auto& sink = sinks[i];
        if (!sink.got && reply.headers.status) sink.prepare(reply.headers); // No-body 200/4xx still matters.
        if (sink.error) r.error = sink.error;
        else if (reply.error) r.error = reply.error;
        else if (reply.headers.invalid || reply.headers.status != 206) r.error = {Error::Changed, reply.headers.status};
        else if (sink.got != sink.expected()) r.error = {Error::Changed, reply.headers.status};
        else if (!reply.timing.measured || !reply.timing.connected || reply.timing.newConnections != 1 ||
                 reply.timing.received != sink.got) r.error = {Error::Network, reply.headers.status};
        if (r.error) return r;
        first = std::min(first, sink.firstData);
        last = std::max(last, sink.lastData);
    }
    r.tag = std::move(sinks[0].tag);
    r.data = elapsed(first, last);
    r.overlap = count == 2 && std::max(sinks[0].firstData, sinks[1].firstData) < std::min(sinks[0].lastData, sinks[1].lastData);
    return r;
}

} // namespace

ResultOf<rangediag::Report> Client::compareDownload(const Entry& entry, Progress& progress, std::atomic<Tick>& started,
                                                   const std::atomic_bool& cancel, Tick (*now)()) {
    using namespace rangediag;
    Report report;
    if (cancel.load()) return {report, {Error::Cancelled}};
    if (entry.folder) return {report, {Error::Format}};
    if (entry.size && *entry.size < 2 * Window) { report.verdict = Verdict::TooSmall; return {report, {}}; }
    auto remote = openRemote(entry, cancel);
    if (!remote) return {report, remote.error};
    const auto size = remote.value.size();
    if (size < 2 * Window) { report.verdict = Verdict::TooSmall; return {report, {}}; }
    const auto began = now();
    started.store(began);
    progress.total.store(PayloadBudget);
    auto& url = remote.value.address_;
    std::string tag;
    for (unsigned redirects = 0;;) {
        auto probe = receiveOnly(transport_, url, size, {}, {0, 0}, {}, 1, progress, cancel, began, now);
        report.probeStatus = probe.status;
        if (probe.error) return {report, probe.error};
        if (probe.redirect.empty()) {
            if (probe.tag.empty()) return {report, {Error::Changed, probe.status}};
            tag = std::move(probe.tag);
            report.rangeVerified = true;
            break;
        }
        auto next = redirectTo(Route::Media, url, probe.redirect);
        forget(probe.redirect);
        if (next.empty() || ++redirects > 6) { forget(next); return {report, {Error::Link}}; }
        forget(url);
        url = std::move(next);
    }

    for (std::size_t i = 0; i < report.samples.size(); ++i) {
        const auto base = i * Window;
        auto& pair = report.samples[i];
        // Match bytes within each window and reverse the order in the next
        // window (AB/BA) so the same method is not always second on a warm CDN.
        for (unsigned arm = 0; arm < 2; ++arm) {
            const bool dual = arm != i;
            const auto middle = base + Window / 2, end = base + Window - 1;
            auto run = receiveOnly(transport_, url, size, tag, {base, dual ? middle - 1 : end}, {middle, end},
                                   dual ? 2 : 1, progress, cancel, began, now);
            if (run.error) return {report, run.error};
            if (dual) { pair.dualData = run.data; pair.dualWall = run.wall; pair.overlap = run.overlap; }
            else { pair.singleData = run.data; pair.singleWall = run.wall; }
        }
        ++report.pairs;
    }
    report.verdict = Verdict::Gain;
    for (const auto& p : report.samples) {
        if (p.singleData < MinSingleDataUs || !p.dualData || !p.singleWall || !p.dualWall || !p.overlap) {
            report.verdict = Verdict::Unclear;
            break;
        }
        if (p.dualData * 120 > p.singleData * 100 || p.dualWall * 110 > p.singleWall * 100)
            report.verdict = Verdict::NoGain;
    }
    return {report, {}};
}

} // namespace qdnx
