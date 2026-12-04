#include "hls_memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

using namespace qdnx;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

using namespace qdnx::fixtures;

constexpr char VOD[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:17\n";
constexpr char End[] = "#EXT-X-ENDLIST\n";

void playlistTests() {
    REQUIRE(hlsLabel({}) == "原画" && hlsLabel(High) == "540P" && hlsLabel(Super) == "810P");
    auto list = readHlsOffers(offers(row("super", 1440, 810), row("high", 960, 540)), Fid);
    REQUIRE(list && list.value.size() == 2 && list.value[0].quality == High && list.value[1].quality == Super);
    REQUIRE(readHlsOffers(offers(row("high", 960, 540)), "other-file").error.kind == Error::Changed);
    REQUIRE(readHlsOffers(R"({"status":403,"code":403})", Fid).error.kind == Error::Restricted);
    auto restricted = readHlsOffers(offers(row("high", 960, 540, R"(,"right":"svip","member_right":"normal")"),
                                         row("super", 1440, 810, R"(,"is_trial":true)")), Fid);
    REQUIRE(restricted && restricted.value.empty());
    auto duplicate = readHlsOffers(offers(row("high", 960, 540), row("high", 1280, 720)), Fid);
    REQUIRE(duplicate && duplicate.value.empty());
    auto wrongHost = readHlsOffers(offers(row("high", 960, 540, "", "https://pan.quark.cn/account/info")), Fid);
    REQUIRE(wrongHost && wrongHost.value.empty());
    REQUIRE(routeAllows(Route::Drive, "https://drive.quark.cn/1/clouddrive/file/v2/play?pr=ucpro&fr=pc"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive-pc.quark.cn/1/clouddrive/file/v2/play?pr=ucpro&fr=pc"));

    const auto base = "https://media.quark.cn/v/index.m3u8?private=manifest";
    const auto good = std::string(VOD) + "#EXTINF:2.50,\r\npart0.ts?private=one\r\n"
        "#EXT-X-DISCONTINUITY\n#EXTINF:3.125,\n//other.uc.cn/part1.ts?private=two\n" + End;
    auto p = readHlsPlaylist(good, base);
    REQUIRE(p && p.value->targetSeconds == 4 && p.value->sequence == 17 && p.value->segments.size() == 2);
    REQUIRE(p.value->durationUs == 5625000 && p.value->atTime(2.75) == 1 && p.value->atTime(2.49) == 0);
    REQUIRE(p.value->segments[0].address.value == "https://media.quark.cn/v/part0.ts?private=one");
    REQUIRE(p.value->segments[1].address.value == "https://other.uc.cn/part1.ts?private=two");
    REQUIRE(p.value->segments[1].discontinuity);
    const auto rewritten = hlsMemoryManifest(*p.value, "https://qdnx.invalid/hls/9/");
    REQUIRE(rewritten.find("https://qdnx.invalid/hls/9/1.ts") != std::string::npos);
    REQUIRE(rewritten.find("private") == std::string::npos && rewritten.find("quark.cn") == std::string::npos);
    for (auto tag : {"#EXT-X-KEY:METHOD=AES-128,URI=\"key\"\n", "#EXT-X-SESSION-KEY:METHOD=SAMPLE-AES\n",
                    "#EXT-X-STREAM-INF:BANDWIDTH=300000\n", "#EXT-X-BYTERANGE:188@0\n",
                    "#EXT-X-MAP:URI=\"init.mp4\"\n", "#EXT-X-PART:URI=\"part001.ts\"\n", "#EXT-X-GAP\n"})
        REQUIRE(!readHlsPlaylist(std::string(VOD) + tag + "#EXTINF:3,\nx.ts\n" + End, base));
    for (auto uri : {"https://bad.example/x.ts", "http://media.quark.cn/x.ts", "file:///etc/passwd",
                     "https://host.quark.cn@bad.example/x.ts", "https://drive.quark.cn/x.ts", "?q=x", "x.ts#x"})
        REQUIRE(!readHlsPlaylist(std::string(VOD) + "#EXTINF:3,\n" + uri + "\n" + End, base));
    REQUIRE(!readHlsPlaylist(std::string(VOD) + "#EXTINF:3,\npart0.ts\n", base));
    REQUIRE(!readHlsPlaylist(std::string(VOD) + "#EXTINF:3,\n" + End, base));
    REQUIRE(!readHlsPlaylist(std::string(VOD) + "#EXTINF:500,\npart0.ts\n" + End, base));
    REQUIRE(!readHlsPlaylist(std::string(VOD) + "#EXTINF:nan,\npart0.ts\n" + End, base));
    REQUIRE(!readHlsPlaylist(std::string(HlsPlaylistLimit + 1u, 'a'), base));
    auto other = readHlsPlaylist(good, base);
    REQUIRE(other && p.value->sameTimeline(*other.value));
    other.value->segments[0].durationUs += 1;
    REQUIRE(!p.value->sameTimeline(*other.value));
}


template<class Test> bool until(Player& player, Test predicate, std::chrono::milliseconds limit,
                                bool allowError = false, bool showCacheDetails = true) {
    const auto end = std::chrono::steady_clock::now() + limit;
    do {
        player.pulse(showCacheDetails);
        if (player.frame().pixels) player.presented(clockUs(), 0, 0);
        const auto& s = player.status();
        if (predicate(s)) return true;
        if (s.error && !allowError) {
            std::cerr << "playback error: " << static_cast<int>(s.error.kind) << ", " << s.error.http << ", "
                      << s.error.service << "\n";
            return false;
        }
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < end);
    std::cerr << "timeout at " << player.status().position << " / " << player.status().duration << "\n";
    return false;
}

}

int main(int argc, char** argv) {
    REQUIRE(argc == 2);
    playlistTests();
    std::atomic_bool cancel{false};
    MemoryHls server;
    server.install(argv[1], "high");
    server.install(argv[1], "super");
    Client client(server, requestId);
    server.refuseSuper = true;
    auto hidden = client.discoverHls(Fid, cancel);
    REQUIRE(hidden && hidden.value.options() == 2 && hidden.value.at(1) == High && hidden.value.at(0).grade == HlsGrade::Original);
    server.refuseHigh = true;
    auto originalOnly = client.discoverHls(Fid, cancel);
    REQUIRE(originalOnly && originalOnly.value.options() == 1);
    server.refuseHigh = server.refuseSuper = false;
    server.badRange = true;
    auto badRange = client.discoverHls(Fid, cancel);
    REQUIRE(badRange && badRange.value.options() == 2 && badRange.value.at(1) == Super);
    server.badRange = false;
    server.forgedPayload = true;
    auto notTs = client.discoverHls(Fid, cancel);
    REQUIRE(notTs && notTs.value.options() == 1);
    server.forgedPayload = false;
    auto catalog = client.discoverHls(Fid, cancel);
    REQUIRE(catalog && catalog.value.options() == 3 && catalog.value.at(1) == High && catalog.value.at(2) == Super);
    catalog.value.remove(HlsGrade::High);
    REQUIRE(catalog.value.options() == 2 && catalog.value.at(1) == Super);
    cancel = true;
    REQUIRE(client.discoverHls(Fid, cancel).error.kind == Error::Cancelled);
    cancel = false;

    const Entry entry{Fid, "授权测试.mp4", {}, false};
    REQUIRE(client.openHls(Fid, High, 52., cancel).error.kind == Error::Changed);
    auto smaller = prepareHlsVideo(client, entry, High, 0., cancel);
    REQUIRE(smaller && !smaller.value.audioOnly && smaller.value.hls->segments.size() == 7);
    PlaybackStart resume;
    {
        server.expireHighOnce = true;
        const auto requestsBefore = server.variants.load();
        Player player(client);
        REQUIRE(!player.start(std::move(smaller.value), VideoDecoder::Software));
        REQUIRE(until(player, [](const auto& s) { return s.hasFrame && s.seekable && s.sourceWidth == 960 &&
            s.sourceHeight == 540 && s.duration > 13.5; }, 8s));
        REQUIRE(player.togglePause() && player.setSpeed(1.5));
        REQUIRE(until(player, [](const auto& s) { return s.paused && s.speed == 1.5; }, 3s));
        REQUIRE(player.seekTo(.68));
        REQUIRE(until(player, [](const auto& s) { return s.position > 9.2 && s.position < 9.8 &&
            s.hasFrame && !s.seeking; }, 7s));
        REQUIRE(player.report().formats.container == "HLS / MPEG-TS" && player.report().io.accepted > 0);
        REQUIRE(!player.report().sourceAverageMbps && server.late > 0 && server.expires == 1);
        REQUIRE(server.variants == requestsBefore + 1);
        const auto& s = player.status();
        resume = {s.position, s.speed, s.paused};
        player.requestStop();
        REQUIRE(until(player, [](const auto& s) { return s.ended; }, 4s));
    }
    auto larger = prepareHlsVideo(client, entry, Super, resume.position, cancel);
    REQUIRE(larger);
    {
        Player player(client);
        REQUIRE(!player.start(std::move(larger.value), VideoDecoder::Software, {}, resume));
        REQUIRE(until(player, [&](const auto& s) { return s.sourceWidth == 1440 && s.sourceHeight == 810 &&
            s.hasFrame && s.paused && s.speed == 1.5 && std::abs(s.position - resume.position) < .35; }, 8s));
        REQUIRE(player.togglePause());
        REQUIRE(until(player, [&](const auto& s) { return !s.paused && s.position > resume.position + .20; }, 5s));
    }
    {
        auto stalled = prepareHlsVideo(client, entry, High, 0., cancel);
        REQUIRE(stalled);
        server.stallHighWhole = true;
        Player player(client, {2'000'000, 700'000, 2'800'000});
        REQUIRE(!player.start(std::move(stalled.value), VideoDecoder::Software));
        REQUIRE(until(player, [](const auto& s) { return s.error.kind == Error::PlaybackLoading; }, 5s));
        // A stop command acknowledgement can arrive before the transport's
        // next cancellation poll. Wait for both, not their event order.
        REQUIRE(until(player, [&](const auto& s) { return s.ended && server.didCancelRead.load(); }, 5s, true));
        REQUIRE(player.report().stage == PlaybackStage::Read);
    }
    server.stallHighWhole = false;
    {
        auto denied = prepareHlsVideo(client, entry, High, 0., cancel);
        REQUIRE(denied);
        server.denyHighWhole = true; // CDN permissions can change after the prefix check.
        Player player(client);
        REQUIRE(!player.start(std::move(denied.value), VideoDecoder::Software));
        REQUIRE(until(player, [](const auto& s) { return s.error.kind == Error::Restricted && s.error.http == 403; }, 5s));
    }
    // The upstream policy does not prepare a byte window. Native probing also
    // recognizes this MPEG-TS file even though it is named MP4.
    {
        MemoryOrigin raw;
        const auto& fixture = server.objects.at(std::string(Origin) + "high/part0.ts");
        raw.file.assign(fixture.begin(), fixture.end());
        Client origin(raw, requestId);
        auto source = prepareVideo(origin, {"test-file", "源.mp4", raw.file.size(), false},
                                   cancel, {PlaybackMode::Wiliwili});
        REQUIRE(source && source.value.first.empty() && raw.reads == 0 && raw.links == 1);
        Player player(origin);
        REQUIRE(!player.start(std::move(source.value), VideoDecoder::Software));
        REQUIRE(until(player, [](const auto& s) { return s.hasFrame && s.sourceHeight == 540 &&
            s.wiliPolicy && !s.nativeLoading; }, 8s));
        REQUIRE(player.report().mode == PlaybackMode::Wiliwili && player.report().cacheMiB == 0);
        REQUIRE(player.report().formats.container == "mpegts" && player.report().io.prefixBytes == 0);
        REQUIRE(!player.report().fileCacheBytes);
        player.requestStop();
        REQUIRE(until(player, [](const auto& s) { return s.ended; }, 4s));
    }
    {
        auto directoryTemplate = (fs::temp_directory_path() / "qdnx-native-cache-XXXXXX").string();
        REQUIRE(::mkdtemp(directoryTemplate.data()));
        const fs::path directory = directoryTemplate;
        const fs::path config = directory / "mpv.conf";
        const fs::path cache = directory / "cache";
        const fs::path mediaCache = cache / "media";
        const auto writeConfig = [&](std::string_view text) {
            std::ofstream file(config, std::ios::binary);
            file << text;
            file.close();
            REQUIRE(file);
        };
        const auto play = [&](PlaybackTuning tuning, bool expectDisk, int expectMiB) {
            auto source = prepareHlsVideo(client, entry, High, 0., cancel, {PlaybackMode::Wiliwili});
            REQUIRE(source);
            Player player(client);
            REQUIRE(!player.start(std::move(source.value), VideoDecoder::Software, tuning));
            if (expectDisk) {
                REQUIRE(until(player, [](const auto& s) { return s.hasFrame && s.position > .6; },
                              8s, false, false)); // fullscreen, controls hidden
                REQUIRE(!player.report().fileCacheBytes);
            }
            REQUIRE(until(player, [&](const auto& s) { return s.hasFrame && !s.paused &&
                (expectDisk ? player.report().fileCacheBytes.value_or(0) > 0 : s.position > .3); }, 9s));
            const auto report = player.report();
            REQUIRE(report.fileCacheBytes.has_value() == expectDisk && report.cacheMiB == expectMiB);
            player.requestStop();
            REQUIRE(until(player, [](const auto& s) { return s.ended; }, 4s));
        };
        auto tuning = defaultPlaybackTuning(PlaybackMode::Wiliwili);
        tuning.wiliConfigDir = directoryTemplate;
        REQUIRE(!fs::exists(config));
        // Default uses RAM-only cache to avoid Switch SD write stalls.
        play(tuning, false, 10);

        writeConfig("cache-on-disk = yes\n");
        play(tuning, true, 10);
        REQUIRE(fs::is_empty(mediaCache)); // libmpv removed its temporary packet cache.

        writeConfig("# Continue to honor an explicit opt-out\r\ncache-on-disk = no  # RAM only\r\n"
                    "pause=yes\r\n[unused]\r\ncache-on-disk=yes\r\n");
        play(tuning, false, 10);
        writeConfig("cache=yes\ncache-on-disk=yes\n");
        auto off = tuning;
        off.cacheChoice = 0;
        play(off, false, 0);

        REQUIRE(fs::remove(mediaCache));
        // A non-directory at the cache path simulates an unavailable SD cache when opted in.
        {
            std::ofstream blocked(mediaCache, std::ios::binary);
            REQUIRE(blocked);
        }
        play(tuning, false, 10);
        REQUIRE(fs::is_regular_file(mediaCache));
        REQUIRE(fs::remove(config) && fs::remove(mediaCache) && fs::remove(cache) && fs::remove(directory));
    }
    {
        MemoryOrigin raw;
        constexpr std::string_view concat = "ffconcat version 1.0\nfile should-never-be-opened.mp4\n";
        raw.file.assign(concat.begin(), concat.end());
        Client origin(raw, requestId);
        auto source = prepareVideo(origin, {"test-file", "伪装的文件.mp4", raw.file.size(), false},
                                   cancel, {PlaybackMode::Wiliwili});
        REQUIRE(source);
        Player player(origin);
        REQUIRE(!player.start(std::move(source.value), VideoDecoder::Software));
        REQUIRE(until(player, [](const auto& s) { return s.error.kind == Error::VideoFormat &&
                                                 s.ended && !s.nativeLoading && !s.hasFrame; }, 5s));
    }
    auto both = client.discoverHls(Fid, cancel);
    REQUIRE(both && both.value.count == 2); // The super CDN ignores Range, but the tier is playable.
    {
        auto src = prepareHlsVideo(client, entry, Super, 5., cancel, {PlaybackMode::Wiliwili});
        REQUIRE(src);
        Player player(client);
        REQUIRE(!player.start(std::move(src.value), VideoDecoder::Software, {false, 0}, {5., 1., true}));
        REQUIRE(until(player, [](const auto& s) { return s.hasFrame && s.seekable && s.sourceHeight == 810 &&
            s.paused && std::abs(s.position - 5.) < .4; }, 9s));
        REQUIRE(player.seekTo(.78));
        REQUIRE(until(player, [](const auto& s) { return s.position > 10.6 && s.position < 11.4 &&
                                                  !s.nativeLoading && !s.seeking; }, 7s));
    }
    server.rangeForSuper = true;
    both = client.discoverHls(Fid, cancel);
    REQUIRE(both && both.value.count == 2);
    const auto wholeBefore = server.parts.load(), rangedBefore = server.rangedPayloads.load();
    for (const auto quality : {High, Super}) {
        const auto start = quality.grade == HlsGrade::High ? 4.25 : 8.10;
        auto src = prepareHlsVideo(client, entry, quality, start, cancel, {PlaybackMode::Wiliwili});
        REQUIRE(src);
        Player player(client);
        REQUIRE(!player.start(std::move(src.value), VideoDecoder::Software,
                              {false, quality.grade == HlsGrade::High ? 0 : 1}, {start, 1.5, true}));
        REQUIRE(until(player, [&](const auto& s) { return s.wiliPolicy && !s.nativeLoading && s.hasFrame &&
            s.sourceHeight == quality.height && s.paused && s.speed == 1.5 &&
            std::abs(s.position - start) < .40; }, 9s));
        REQUIRE(player.report().cacheMiB == (quality.grade == HlsGrade::High ? 0 : 10));
        REQUIRE(!player.report().fileCacheBytes);
        auto commands = player.report().seekCommands;
        REQUIRE(player.seekTo(.78));
        REQUIRE(player.report().seekCommands == commands + 1); // No batched seek queue.
        REQUIRE(until(player, [](const auto& s) { return s.position > 10.6 && s.position < 11.4 &&
                                                 !s.nativeLoading && !s.seeking; }, 7s));
        player.requestStop();
        REQUIRE(until(player, [](const auto& s) { return s.ended; }, 4s));
    }
    REQUIRE(server.parts.load() == wholeBefore && server.rangedPayloads.load() > rangedBefore);
    std::cout << "HLS authorization plus RAM-by-default cache, explicit disk opt-in and fallback; no full-segment preload\n";
}
