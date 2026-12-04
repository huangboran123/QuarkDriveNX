#include <array>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <utility>

#include "qdnx_client.hpp"
#include "qdnx_history.hpp"
#include "util.hpp"

using namespace qdnx;
namespace {

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

constexpr char WebDownloadApi[] = "https://drive.quark.cn/1/clouddrive/file/download";
constexpr char PcDownloadApi[] = "https://drive-pc.quark.cn/1/clouddrive/file/download";

const char* Directory = R"({"status":200,"code":0,"metadata":{"_total":"51","_count":2},"data":{"list":[
    {"fid":"folder-1","file_name":"资料","file":false,"dir":true},
    {"fid":"file-1","file_name":"阅读手册.pdf","file":true,"dir":false,"size":12}
]}})";
const char* Start = R"({"status":2000000,"data":{"members":{"token":"mock+a/?="}}})";
const char* Wait = R"({"status":50004001,"data":{"status":50004001}})";
const char* Ticket = R"({"status":2000000,"data":{"members":{"service_ticket":"mock/ticket"}}})";

std::string requestId() { return "test-request-id"; }

HttpResponse jsonResponse(std::string body, long status = 200) {
    HttpResponse r;
    r.headers.status = status;
    r.body = std::move(body);
    return r;
}

HttpResponse downloadReply(std::uint64_t size, std::string host = "download-pc.quark.cn") {
    return jsonResponse(R"({"status":200,"code":0,"data":[{"fid":"file-1","file_name":"资料.bin","size":)" +
                        std::to_string(size) + R"(,"download_url":"https://)" + host + R"(/x?s=mock"}]})");
}

HttpResponse dataReply(long status, std::optional<std::uint64_t> bytes, std::string range = {},
                      std::string type = "application/octet-stream", std::string etag = {}) {
    HttpResponse r;
    r.headers.status = status;
    r.headers.length = bytes;
    r.headers.range = std::move(range);
    r.headers.type = std::move(type);
    r.headers.etag = std::move(etag);
    return r;
}

HttpResponse redirectReply(std::string url) {
    auto r = dataReply(302, 0);
    r.headers.location = std::move(url);
    return r;
}

struct Exchange {
    Route route;
    HttpResponse response;
    std::uint64_t bytes = 0;
    std::atomic_bool* cancelAfterBlock = nullptr;
};

class MockHttp : public Http {
public:
    std::deque<Exchange> queue;
    std::vector<HttpRequest> seen;
    unsigned clears = 0;
    unsigned imports = 0;

    HttpResponse send(const HttpRequest& r, const std::atomic_bool& cancel, BodySink* sink) override {
        REQUIRE(!queue.empty() && !cancel.load());
        auto script = std::move(queue.front());
        queue.pop_front();
        REQUIRE(r.route == script.route && routeAllows(r.route, r.url));
        REQUIRE((r.route == Route::Media || r.route == Route::Avatar) == (sink != nullptr));
        seen.push_back(r);
        if (sink && script.bytes && sink->prepare(script.response.headers)) {
            std::array<char, 32768> bytes{};
            for (auto n = script.bytes; n;) {
                const auto block = static_cast<std::size_t>(std::min<std::uint64_t>(n, bytes.size()));
                if (!sink->write(bytes.data(), block)) break;
                n -= block;
                if (script.cancelAfterBlock) script.cancelAfterBlock->store(true);
            }
        }
        return std::move(script.response);
    }

    void clear() override { ++clears; }
    bool restore(std::string_view records) override {
        ++imports;
        return records == "fictional-cookie-list";
    }
};

class MockFile : public Output {
public:
    bool opened = false, saved = false;
    Problem openError, writeError;
    std::uint64_t expected = 0, written = 0;

    Problem open(std::uint64_t n) override {
        REQUIRE(!opened && !saved);
        expected = n;
        opened = !openError;
        return openError;
    }

    Problem write(const char*, std::size_t n) override {
        REQUIRE(opened && !saved && n <= expected - written);
        if (!writeError) written += n;
        return writeError;
    }

    ResultOf<std::string> finish() override {
        REQUIRE(opened && !saved && written == expected);
        saved = true;
        return {"资料.bin", {}};
    }
};

void testRoutes() {
    REQUIRE(escape("测试 +/?") == "%E6%B5%8B%E8%AF%95%20%2B%2F%3F");
    REQUIRE(number("18446744073709551615") == UINT64_MAX);
    REQUIRE(!number("18446744073709551616") && !number("-1") && !number("12 "));
    REQUIRE(routeAllows(Route::Account, "https://PAN.quark.cn:443/account/info?x=1"));
#if defined(QDNX_PC_DOWNLOAD)
    REQUIRE(routeAllows(Route::Drive, PcDownloadApi));
    REQUIRE(!routeAllows(Route::Drive, WebDownloadApi));
#else
    REQUIRE(routeAllows(Route::Drive, WebDownloadApi));
    REQUIRE(!routeAllows(Route::Drive, PcDownloadApi));
#endif
    REQUIRE(!routeAllows(Route::Drive, "http://drive-pc.quark.cn/1/clouddrive/file/download"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn.example.test/1/clouddrive/file/download"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/download/task"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/sort"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/member"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/v2/play"));
#if defined(QDNX_HLS)
    REQUIRE(routeAllows(Route::Drive, "https://drive.quark.cn/1/clouddrive/file/v2/play"));
#endif
    REQUIRE(!routeAllows(Route::Drive, "https://drive.quark.cn/1/clouddrive/file/delete"));
    REQUIRE(!routeAllows(Route::Account, "https://pan.quark.cn.evil.test/account/info"));
    REQUIRE(!routeAllows(Route::Account, "https://pan.quark.cn@evil.test/account/info"));
    REQUIRE(!routeAllows(Route::Account, "https://pan.quark.cn%2eevil.test/account/info"));
    REQUIRE(!routeAllows(Route::Media, "https://drive.quark.cn:8443/api"));
    REQUIRE(!routeAllows(Route::Media, "https://drive.quark.cn\\@127.0.0.1/api"));
    REQUIRE(!routeAllows(Route::Media, "http://download.quark.cn/foo"));
    REQUIRE(mediaCookies("https://download-pc.quark.cn/foo"));
    REQUIRE(!mediaCookies("https://cloud.oss-cn-hangzhou.aliyuncs.com/file?s=mock"));
    REQUIRE(redirectTo(Route::Media, "https://d.quark.cn/a", "/next") == "https://d.quark.cn/next");
    REQUIRE(redirectTo(Route::Media, "https://d.quark.cn/a", "//abc.uc.cn/f") == "https://abc.uc.cn/f");
    REQUIRE(redirectTo(Route::Media, "https://d.quark.cn/a", "//quark.cn.evil.test/f").empty());
    REQUIRE(redirectTo(Route::Account, "https://pan.quark.cn/account/info", "/login").empty());
    REQUIRE(cloud::safeFileName("../示例/资料.pdf") == "_示例_资料.pdf");
    REQUIRE(cloud::safeFileName("CON.txt") == "_CON.txt");
    REQUIRE(cloud::sizedName("长文件名.zip", 1) == "长文件名 (2).zip");
}

void testLoginAndNavigation() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    http.queue = {{Route::Cas, jsonResponse(Start)}, {Route::Cas, jsonResponse(Wait)},
                  {Route::Cas, jsonResponse(Ticket)}, {Route::Account, jsonResponse(R"({"success":true})")},
                  {Route::Drive, jsonResponse(Directory)}, {Route::Drive, jsonResponse(Directory)}};
    auto start = client.begin(stop);
    REQUIRE(start && http.clears == 1);
    REQUIRE(start.value.address.find("https://su.quark.cn/4_eMHBJ?token=mock%2Ba%2F%3F%3D") == 0);
    REQUIRE(http.seen[0].url.find("client_id=532&v=1.2&request_id=test-request-id") != std::string::npos);
    auto waiting = client.poll(start.value.token, stop);
    REQUIRE(waiting && waiting.value.state == Poll::State::Waiting);
    auto confirmed = client.poll(start.value.token, stop);
    REQUIRE(confirmed && confirmed.value.state == Poll::State::Confirmed);
    REQUIRE(!client.authorize(confirmed.value.ticket, stop));
    REQUIRE(http.seen[3].url.find("?st=mock%2Fticket&lw=scan") != std::string::npos);
    auto root = client.list("0", 1, stop);
    REQUIRE(root && root.value.entries.size() == 2 && root.value.hasNext && root.value.total == 51);
    REQUIRE(root.value.entries[0].folder && root.value.entries[0].name == "资料");
    REQUIRE(root.value.entries[1].size == 12 && !root.value.entries[1].folder);
    auto nested = client.list(root.value.entries.front().id, 2, stop);
    REQUIRE(nested && !nested.value.hasNext && nested.value.number == 2);
    REQUIRE(http.seen[5].url.find("pdir_fid=folder-1&_page=2&_size=50") != std::string::npos);
    REQUIRE(http.seen[5].url.find("_sort=file_type%3Aasc%2Cupdated_at%3Adesc") != std::string::npos);
    REQUIRE(sortQueryValue({SortField::Name, SortOrder::Asc}) == "file_type:asc,file_name:asc");
    REQUIRE(sortQueryValue({SortField::Size, SortOrder::Desc}) == "file_type:asc,size:desc");
    REQUIRE(sortQueryValue({SortField::Type, SortOrder::Asc}) == "category:asc,updated_at:asc");
    REQUIRE(sortQueryValue({SortField::Type, SortOrder::Desc}) == "category:desc,updated_at:desc");
    REQUIRE(formatModifiedTime(1893456000000ULL) == "2030/01/01 08:00");
    REQUIRE(formatDurationHms(2736) == "00:45:36");
    const auto withMeta = readPage(R"({"status":200,"code":0,"data":{"list":[{"fid":"img-1","file_name":"photo.jpg","file":true,"dir":false,"size":15000000,"updated_at":1893456000000,"big_thumbnail":"http://image.quark.cn/t.jpg"}]}})", 1);
    REQUIRE(withMeta && withMeta.value.entries.size() == 1 &&
            withMeta.value.entries[0].updatedAt == 1893456000000ULL &&
            withMeta.value.entries[0].thumbnail == "https://image.quark.cn/t.jpg");
    REQUIRE(http.queue.empty());
    client.clear();
    REQUIRE(http.clears == 2);
}

void testErrorsAndParsing() {
    REQUIRE(readPoll(R"({"data":{"status":50004001}})"));
    REQUIRE(readPoll(R"({"status":50004002})").error.kind == Error::Expired);
    REQUIRE(readPoll(R"({"status":2000000,"data":{}})").error.kind == Error::Format);
    REQUIRE(readAccount(R"({"success":false,"code":403})").kind == Error::Service);
    REQUIRE(readQr("[]").error.kind == Error::Format);
    REQUIRE(readQr(std::string(100, '[')).error.kind == Error::Format);
    REQUIRE(readPage(R"({"status":200,"code":0})", 1).error.kind == Error::Format);
    REQUIRE(readPage(R"({"status":200,"code":0,"data":{"list":[]}})", 1));
    REQUIRE(readPage(R"({"status":401,"code":401})", 1).error.kind == Error::Expired);
    REQUIRE(readPage(R"({"status":403,"code":0})", 1).error.kind == Error::Restricted);
    REQUIRE(httpProblem(Route::Drive, 401).kind == Error::Expired);
    REQUIRE(httpProblem(Route::Media, 429).kind == Error::Restricted);
    REQUIRE(readDownload(downloadReply(0).body, "wrong").error.kind == Error::Changed);
    REQUIRE(readDownload(downloadReply(0, "bad.test").body, "file-1").error.kind == Error::Link);
    REQUIRE(readDownload(downloadReply(0).body, "file-1").value.size == 0);
}

void testSessionRecovery() {
    MockHttp http;
    Client client(http, requestId);
    std::atomic_bool stop{false};
    const auto run = [&](HttpResponse response) {
        http.queue.push_back({Route::Drive, std::move(response)});
        std::string records = "fictional-cookie-list";
        auto reply = client.verifySavedSession(records, stop);
        REQUIRE(records.empty() && http.queue.empty());
        return reply;
    };
    REQUIRE(run(jsonResponse(Directory)) && http.clears == 0);
    REQUIRE(http.seen.front().url.find("pdir_fid=0") != std::string::npos);
    HttpResponse network;
    network.error = {Error::Timeout};
    REQUIRE(run(network).error.kind == Error::Timeout && http.clears == 1);
    REQUIRE(run(jsonResponse("{}", 429)).error.kind == Error::Restricted && http.clears == 2);
    REQUIRE(run(jsonResponse("{}", 401)).error.kind == Error::Expired && http.clears == 3);
    std::string invalid = "damaged";
    REQUIRE(client.verifySavedSession(invalid, stop).error.kind == Error::VaultSession && invalid.empty());
    const auto imported = http.imports;
    stop.store(true);
    std::string pending = "fictional-cookie-list";
    REQUIRE(client.verifySavedSession(pending, stop).error.kind == Error::Cancelled && pending.empty());
    REQUIRE(http.imports == imported && http.seen.size() == 4);
}

void testProfile() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    const auto member = R"({"status":200,"code":0,"data":{"uid":"fixture-9820","member_type":"VIP","total_capacity":2048,"use_capacity":1024}})";
    http.queue = {{Route::Drive, jsonResponse(member)},
                  {Route::Account, jsonResponse(R"({"success":true,"data":{"nickname":"示例昵称","avatarUri":"http://img.alicdn.com/a/avatar.jpg"}})")}};
    const auto profile = client.profile(stop);
    REQUIRE(profile && profile.value.nickname == "示例昵称" && profile.value.accountTag == "•••• 9820");
    REQUIRE(profile.value.membership == "VIP" && profile.value.memberTier == MemberTier::Vip &&
            profile.value.memberTitle == "VIP 会员" && profile.value.memberBadge == "VIP");
    REQUIRE(profile.value.avatarUrl == "https://img.alicdn.com/a/avatar.jpg");
    REQUIRE(profile.value.used == 1024 && profile.value.capacity == 2048);
    REQUIRE(http.seen[0].url == "https://drive.quark.cn/1/clouddrive/member?pr=ucpro&fr=pc&fetch_subscribe=true&_ch=home&fetch_identity=true");
    REQUIRE(http.seen[1].url == "https://pan.quark.cn/account/info?fr=pc&platform=pc");

    const auto svipMember = R"({"status":200,"code":0,"data":{"nickname":"孤独成瘾","member_type":"SUPER_VIP","super_vip_exp_at":1893456000000,"vip88_new":true,"svip_level":6,"total_capacity":6144,"use_capacity":5610}})";
    http.queue = {{Route::Drive, jsonResponse(svipMember)},
                  {Route::Account, jsonResponse(R"({"success":true,"data":{"phone":"138****8888","avatarUri":"//image.uczzd.cn/u/head.webp"}})")}};
    const auto svip = client.profile(stop);
    REQUIRE(svip && svip.value.nickname == "孤独成瘾" && svip.value.accountTag == "138****8888");
    REQUIRE(svip.value.memberTier == MemberTier::SuperVip && svip.value.memberTitle == "SVIP 超级会员" &&
            svip.value.memberBadge == "SVIP" && svip.value.vip88 && svip.value.memberLevel == 6 &&
            svip.value.memberExpiry == "有效期至 2030-01-01" &&
            svip.value.avatarUrl == "https://image.uczzd.cn/u/head.webp");

    REQUIRE(normalizeAvatarUrl("http://thirdwx.qlogo.cn/mmopen/a.jpg") == "https://thirdwx.qlogo.cn/mmopen/a.jpg");
    REQUIRE(normalizeAvatarUrl("https://evil.example.test/a.jpg").empty());
    http.queue = {{Route::Avatar, redirectReply("https://gw.alicdn.com/tfs/head.png")},
                  {Route::Avatar, dataReply(200, 16, {}, "image/png"), 16}};
    const auto avatar = client.fetchAvatar("https://image.uc.cn/head.png", stop);
    REQUIRE(avatar && avatar.value.size() == 16);
    REQUIRE(client.fetchAvatar("https://evil.example.test/head.png", stop).error.kind == Error::Link);

    http.queue = {{Route::Drive, jsonResponse(member)}, {Route::Account, jsonResponse("{}", 503)}};
    const auto partial = client.profile(stop);
    REQUIRE(partial && partial.value.nickname.empty() && partial.value.capacity == 2048);

    http.queue = {{Route::Drive, jsonResponse("{}", 401)}};
    REQUIRE(client.profile(stop).error.kind == Error::Expired && http.queue.empty());
    stop.store(true);
    REQUIRE(client.profile(stop).error.kind == Error::Cancelled && http.seen.size() == 9);
}

void testDownload() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    MockFile out;
    Progress progress;
    http.queue = {{Route::Drive, downloadReply(12)},
                  {Route::Media, redirectReply("https://data.oss-cn-hangzhou.aliyuncs.com/f?s=mock")},
                  {Route::Media, dataReply(200, 12), 12}};
    auto r = client.download({"file-1", "资料.bin", 12, false}, out, progress, stop);
    REQUIRE(r && out.saved && progress.done.load() == 12 && progress.total.load() == 12);
#if defined(QDNX_PC_DOWNLOAD)
    REQUIRE(http.seen[0].url == std::string(PcDownloadApi) + "?pr=ucpro&fr=pc");
#else
    REQUIRE(http.seen[0].url == std::string(WebDownloadApi) + "?pr=ucpro&fr=pc");
#endif
    REQUIRE(http.seen[0].body == R"({"fids":["file-1"]})");
    REQUIRE(http.seen[1].url == "https://download-pc.quark.cn/x?s=mock");
#if defined(QDNX_STREAM_SAVE)
    REQUIRE(http.seen[1].body.empty() && http.seen[2].body.empty());
    REQUIRE(http.seen[1].range.empty() && http.seen[2].range.empty());
    REQUIRE(http.seen[1].ifRange.empty() && http.seen[2].ifRange.empty());
#else
    REQUIRE(http.seen[1].range == "0-11" && http.seen[2].range == "0-11");
#endif
    REQUIRE(mediaCookies(http.seen[1].url) && !mediaCookies(http.seen[2].url));
    REQUIRE(http.queue.empty());
}

#if defined(QDNX_PC_DOWNLOAD)
void testPcDownloadRejection() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    const Entry file{"file-1", "资料.bin", 12, false};
    http.queue = {{Route::Drive, jsonResponse("{}", 401)}, {Route::Drive, jsonResponse(Directory)}};
    const auto refused = client.openRemote(file, stop);
    REQUIRE(refused.error.kind == Error::Restricted && refused.error.http == 401);
    REQUIRE(http.seen[1].url.find("https://drive.quark.cn/1/clouddrive/file/sort?") == 0);
    REQUIRE(http.seen[1].body.empty() && http.queue.empty());

    http.queue = {{Route::Drive, jsonResponse(R"({"status":401,"code":401})")},
                  {Route::Drive, jsonResponse("{}", 401)}};
    REQUIRE(client.openRemote(file, stop).error.kind == Error::Expired);

    http.queue = {{Route::Drive, jsonResponse("{}", 401)}, {Route::Drive, jsonResponse("{}", 503)}};
    REQUIRE(client.openRemote(file, stop).error.kind == Error::Restricted);
    REQUIRE(http.seen.size() == 6 && http.queue.empty());
}
#endif

void testLargeAndEmpty() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    MockFile out;
    Progress progress;
#if defined(QDNX_STREAM_SAVE)
    const auto n = 3 * ChunkSize + 7;
    http.queue = {{Route::Drive, downloadReply(n)},
                  {Route::Media, dataReply(200, std::nullopt), n}};
    REQUIRE(client.download({"file-1", "大文件.bin", n, false}, out, progress, stop));
    REQUIRE(out.saved && out.written == n && progress.done == n && progress.total == n);
    REQUIRE(http.seen.size() == 2 && http.queue.empty());
    REQUIRE(http.seen[1].body.empty() && http.seen[1].range.empty() && http.seen[1].ifRange.empty());
#else
    const auto n = ChunkSize + 7;
    const auto total = std::to_string(n);
    const auto last = std::to_string(ChunkSize - 1);
    const std::string tag = "\"mock-version\"";
    http.queue = {{Route::Drive, downloadReply(n)},
                  {Route::Media, dataReply(206, ChunkSize, "bytes 0-" + last + "/" + total,
                                          "application/octet-stream", tag), ChunkSize},
                  {Route::Media, dataReply(206, 7, "bytes " + std::to_string(ChunkSize) + "-" +
                                          std::to_string(n - 1) + "/" + total, "application/octet-stream", tag), 7}};
    REQUIRE(client.download({"file-1", "大文件.bin", n, false}, out, progress, stop));
    REQUIRE(out.saved && progress.done == n && http.seen[2].ifRange == tag);
    REQUIRE(http.seen[1].range == "0-" + last);
#endif
    MockFile zero;
    http.queue = {{Route::Drive, downloadReply(0)}, {Route::Media, dataReply(200, 0)}};
    REQUIRE(client.download({"file-1", "空文件.bin", 0, false}, zero, progress, stop));
    REQUIRE(zero.saved && http.seen.back().range.empty());
}

#if defined(QDNX_STREAM_SAVE)
void testSaveTiming() {
    static Tick simulatedNow;
    const auto now = +[]() { return simulatedNow; };
    class TimedHttp : public MockHttp {
        HttpResponse send(const HttpRequest& r, const std::atomic_bool& cancel, BodySink* sink) override {
            simulatedNow += r.route == Route::Drive ? 750'000 : !queue.front().bytes ? 200'000 : 1'600'000;
            return MockHttp::send(r, cancel, sink);
        }
    } http;
    class TimedSd : public MockFile {
    public:
        Tick perWrite = 0;
        Problem open(std::uint64_t n) override { simulatedNow += 100'000; return MockFile::open(n); }
        Problem write(const char* b, std::size_t n) override {
            simulatedNow += perWrite;
            return MockFile::write(b, n);
        }
        ResultOf<std::string> finish() override { simulatedNow += 300'000; return MockFile::finish(); }
    };

    constexpr std::uint64_t bytes = 65536; // Two body callbacks.
    const Entry file{"file-1", "测速.bin", bytes, false};
    const std::atomic_bool cancel{false};
    Client client(http, requestId);
    Progress progress;
    netdiag::SaveTiming t;
    const auto save = [&](Tick delay) {
        simulatedNow = 1000;
        http.seen.clear();
        http.queue = {{Route::Drive, downloadReply(bytes)},
                      {Route::Media, redirectReply("https://data.oss-cn-hangzhou.aliyuncs.com/f?s=mock")},
                      {Route::Media, dataReply(200, bytes), bytes}};
        TimedSd sd;
        sd.perWrite = delay;
        REQUIRE(client.download(file, sd, progress, cancel, &t, now));
        REQUIRE(sd.saved && progress.done == bytes && t.total.bytes == bytes);
        REQUIRE(t.authorizationUs == 750'000 && t.openUs == 100'000 && t.finishUs == 300'000);
        REQUIRE(t.receiveUs() == 1'800'000 && t.writeUs == 2 * delay);
        REQUIRE(t.total.elapsedUs == 2'950'000 + 2 * delay);
        REQUIRE(http.seen.size() == 3 && http.queue.empty() && http.seen[1].range.empty() && http.seen[2].range.empty());
    };
    save(400'000);
    const auto receive = t.receiveMBps(), total = t.total.megabytesPerSecond();
    save(1'200'000); // Slow SD must not reduce the estimated receive speed.
    REQUIRE(receive && total && receive == t.receiveMBps() && t.total.megabytesPerSecond() < total);

    http.queue = {{Route::Drive, downloadReply(bytes)}, {Route::Media, dataReply(200, bytes), 123}};
    TimedSd sd;
    REQUIRE(client.download(file, sd, progress, cancel, &t, now).error.kind == Error::Changed);
    REQUIRE(!sd.saved && !t.total.bytes && !t.receiveMBps() && !t.writeUs && http.queue.empty());
    std::cout << "Save timing separates receive, SD writes and finalization; one whole GET and no partial success\n";
}
#endif

void testFailureDoesNotCommit() {
    MockHttp http;
    std::atomic_bool stop{false};
    Client client(http, requestId);
    Progress progress;
    const auto fails = [&](Problem failure, HttpResponse h, std::uint64_t delivered,
                           std::atomic_bool* cancel = nullptr) {
        const auto n = delivered > 12 ? delivered : 12;
        MockFile out;
        http.queue = {{Route::Drive, downloadReply(n)}, {Route::Media, std::move(h), delivered, cancel}};
        auto result = client.download({"file-1", "资料.bin", n, false}, out, progress, stop);
        REQUIRE(result.error.kind == failure.kind && !out.saved);
        REQUIRE(http.queue.empty());
    };
    fails({Error::Changed}, dataReply(200, 12), 10);
    fails({Error::Changed}, dataReply(200, std::nullopt), 10);
    fails({Error::Changed}, dataReply(206, 11, "bytes 0-10/12"), 11);
    fails({Error::Changed}, dataReply(206, 11, "bytes 1-11/12"), 11);
    fails({Error::Changed}, dataReply(200, 12, {}, "text/html"), 12);
    fails({Error::Changed}, dataReply(204, 0), 0);
    fails({Error::Restricted}, dataReply(403, 0), 0);
    fails({Error::Link}, redirectReply("https://evil.test/q"), 0);
    fails({Error::Cancelled}, dataReply(200, 66000), 66000, &stop);
    stop.store(false);

    MockFile full;
    full.openError = {Error::NoSpace};
    http.queue = {{Route::Drive, downloadReply(12)}};
    REQUIRE(client.download({"file-1", "资料.bin", 12, false}, full, progress, stop).error.kind == Error::NoSpace);
    REQUIRE(!full.opened && http.queue.empty());
    MockFile diskError;
    diskError.writeError = {Error::Write};
    http.queue = {{Route::Drive, downloadReply(12)}, {Route::Media, dataReply(200, 12), 12}};
    REQUIRE(client.download({"file-1", "资料.bin", 12, false}, diskError, progress, stop).error.kind == Error::Write);
    REQUIRE(!diskError.saved);
    MockFile max;
    REQUIRE(client.download({"file-1", "太大.bin", cloud::MaxFile + 1, false}, max, progress, stop).error.kind ==
            Error::TooLarge);
    REQUIRE(!max.opened && http.queue.empty());
}

void testRecentAndProgressSync() {
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/mix_list?pr=ucpro&fr=pc&kkkk=1"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/behavior/recent/list?pr=ucpro&fr=pc"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/behavior/event/report?pr=ucpro&fr=pc"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/customize_setting?_fetch_module=recent_view"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/customize_setting/change"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/behavior/recent/remove_groups"));
    REQUIRE(routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/info/list?fids=a,b"));
    REQUIRE(!routeAllows(Route::Drive, "https://evil.example.test/1/clouddrive/file/mix_list"));

    std::uint64_t srvNow = 0;
    const auto clearTs = readRecentClearTime(
        R"({"status":200,"code":0,"timestamp":1760000000,"data":{"recent_view":{"config_entries":[{"config_entry":"pc_video_tab_recent_view_timestamp","config_data":"1759000000000"}]}}})",
        &srvNow);
    REQUIRE(clearTs && clearTs.value == 1759000000000ULL && srvNow == 1760000000000ULL);

    const auto mixBody = R"({"status":200,"code":0,"data":{"list":[{"files":[{"fid":"vid-1","file_name":"07.2160p.mp4","file":true,"dir":false,"size":999,"duration":2736,"pdir_fid":"dir-1","pdir_name":"太阳星辰","big_thumbnail":"http://image.quark.cn/cover1.jpg","event_extra":{"play_progress":2463,"is_open":true},"view_at":1760000000000}],"series_info":{"series_name":"电影资源"}}]}})";
    const auto vids = readRecentVideos(mixBody);
    REQUIRE(vids && vids.value.size() == 1);
    REQUIRE(vids.value[0].entry.id == "vid-1" && vids.value[0].watchPercent() == 90);
    REQUIRE(vids.value[0].isSeries && vids.value[0].seriesName == "电影资源");
    REQUIRE(vids.value[0].entry.thumbnail == "https://image.quark.cn/cover1.jpg");

    const auto recentBody = R"({"status":200,"code":0,"data":{"list":[{"record_id":"rec-99","max_tm":1760000005000,"files":[{"fid":"doc-1","file_name":"设计方案.pdf","file":true,"dir":false,"category":4,"pdir_name":"工作文档","event_extra":{"doc_progress":5,"is_open":true}}]}]}})";
    const auto opened = readRecentOpened(recentBody);
    REQUIRE(opened && opened.value.size() == 1 && opened.value[0].recordId == "rec-99");
    REQUIRE(opened.value[0].docProgress == 5 && opened.value[0].progressLabel() == "已读第 5 页");

    const auto reportJson = buildBehaviorReportBody({BehaviorEvent::PlayVideo, "vid-1", 125ULL, std::nullopt});
    REQUIRE(reportJson.find(R"("source":"PLAY")") != std::string::npos);
    REQUIRE(reportJson.find(R"("play_progress":125)") != std::string::npos);

    // LocalHistory merge + auto-refresh deleted detection + resume cutoff
    LocalHistory hist;
    hist.recordVideoProgress({"vid-2", "本地续播.mp4", 100, false, {}, {}}, "0", "全部文件", 1000, 120, 1760000010000ULL);
    REQUIRE(hist.resumeSecondsFor("vid-2", 1000) == 120.0);
    hist.recordVideoProgress({"vid-done", "已看完.mp4", 100, false, {}, {}}, "0", "全部文件", 1000, 960, 1760000010000ULL);
    REQUIRE(hist.resumeSecondsFor("vid-done", 1000) == 0.0);

    std::vector<FileRefreshInfo> refreshed{{"vid-1", "07.2160p.mp4", "dir-1", "太阳星辰", "https://image.quark.cn/fresh.jpg", 999, {}, 2736, 2500, 0, true}};
    const auto merged = hist.mergeFeed(&vids.value, &opened.value, &refreshed, {"vid-1", "doc-1"}, 1760000020000ULL, true);
    REQUIRE(merged.cloudSynced && merged.videos.size() >= 2);
    bool foundFreshVid1 = false, foundDeletedDoc1 = false;
    for (const auto& v : merged.videos) {
        if (v.entry.id == "vid-1") foundFreshVid1 = (!v.deleted && v.entry.thumbnail == "https://image.quark.cn/fresh.jpg" && v.playProgressSec == 2500);
    }
    for (const auto& o : merged.opened) {
        if (o.entry.id == "doc-1") foundDeletedDoc1 = o.deleted;
    }
    REQUIRE(foundFreshVid1 && foundDeletedDoc1);

    // PlaySyncPolicy throttling: first frame, 30s heartbeat, 2s seek debounce, pause, finish
    PlaySyncPolicy policy;
    policy.reset("vid-1", false, 0);
    const auto first = policy.onFirstFrame(1.0, 600.0, 1000);
    REQUIRE(first && first->kind == BehaviorEvent::PlayVideo && first->playProgressSec == 1ULL);
    REQUIRE(!policy.onHeartbeat(4.0, 600.0, false, 15000)); // < 30s & < 5s
    REQUIRE(!policy.onHeartbeat(20.0, 600.0, false, 20000)); // < 30s
    const auto hb = policy.onHeartbeat(32.0, 600.0, false, 31500);
    REQUIRE(hb && hb->playProgressSec == 32ULL);
    policy.onSeek(180.0, 32000);
    REQUIRE(!policy.onHeartbeat(180.0, 600.0, false, 33000)); // debounce < 2s
    const auto afterSeek = policy.onHeartbeat(181.0, 600.0, false, 34100);
    REQUIRE(afterSeek && afterSeek->playProgressSec == 181ULL);
    const auto onPause = policy.onHeartbeat(186.0, 600.0, true, 36000);
    REQUIRE(onPause && onPause->playProgressSec == 186ULL);
    const auto done = policy.onFinish(590.0, 600.0, true, 90000);
    REQUIRE(done && done->playProgressSec == 600ULL && !policy.active());
}

}

int main(int argc, char** argv) {
#if defined(QDNX_STREAM_SAVE)
    if (argc == 2 && std::string_view(argv[1]) == "--save-timing") {
        testSaveTiming();
        return 0;
    }
#else
    (void)argc;
    (void)argv;
#endif
    testRoutes();
    testLoginAndNavigation();
    testErrorsAndParsing();
    testSessionRecovery();
    testProfile();
    testDownload();
#if defined(QDNX_PC_DOWNLOAD)
    testPcDownloadRejection();
#endif
    testLargeAndEmpty();
    testFailureDoesNotCommit();
    testRecentAndProgressSync();
    std::cout << "Client suites passed: routes, login, session recovery, parsing, profile, download, recent/sync, failure/cancel\n";
}
