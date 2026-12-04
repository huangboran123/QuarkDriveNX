#include "memory_origin.hpp"

using namespace qdnx;

int main() {
    MemoryOrigin web;
    std::atomic_bool stop{false};
    Client client(web, requestId);
    web.file.resize(StreamBlock * 3 + 36);
    for (std::size_t i = 0; i < web.file.size(); ++i) web.file[i] = static_cast<std::uint8_t>(i % 251);
    const Entry mp4{"test-file", "旅行片段.MP4", web.file.size(), false};
    REQUIRE(previewKind(mp4) == PreviewKind::Video);
    for (const auto* name : {"a.M4V", "a.MOV", "a.3gp", "a.MKV", "a.WebM", "a.TS", "a.MTS", "a.M2TS",
                            "a.AVI", "a.FLV", "a.MPG", "a.mpeg", "a.WMV", "a.ASF", "a.fmp4", "a.ogv",
                            "a.mxf", "a.rm", "a.rmvb", "a.dv", "a.m2v", "a.h264", "a.hevc"})
        REQUIRE(previewKind({"test-file", name, {}, false}) == PreviewKind::Video);
#if defined(QDNX_PDF)
    REQUIRE(previewKind({"test-file", "a.PDF", {}, false}) == PreviewKind::Pdf);
#else
    REQUIRE(previewKind({"test-file", "a.PDF", {}, false}) == PreviewKind::None);
#endif
    REQUIRE(previewKind({"test-file", "list.m3u8", {}, false}) == PreviewKind::None);
    REQUIRE(previewKind({"test-file", "folder.mp4", {}, true}) == PreviewKind::None);
    for (const auto* name : {"a.MP3", "a.FLAC", "a.wav", "a.aac", "a.m4a", "a.ogg", "a.opus", "a.aiff", "a.ape"})
        REQUIRE(previewKind({"test-file", name, {}, false}) == PreviewKind::Audio);
    for (const auto* name : {"a.MD", "a.LOG", "a.csv", "a.tsv", "a.json", "a.xml", "a.yaml", "a.srt", "a.lrc"})
        REQUIRE(previewKind({"test-file", name, {}, false}) == PreviewKind::Text);
    auto prepared = prepareVideo(client, mp4, stop);
    const auto seed = firstReadBytes(PlaybackMode::Optimized);
    REQUIRE(prepared && prepared.value.first.size() == seed && web.received == seed);
    REQUIRE(prepared.value.container == VideoContainer::Mov);
    const auto io = prepared.value.request.io;
    RemoteStream stream(client, std::move(prepared.value));
    REQUIRE(stream.size() == static_cast<std::int64_t>(web.file.size()));
    char sample[18]{};
    REQUIRE(stream.read(sample, sizeof(sample), stop) == sizeof(sample));
    REQUIRE(web.reads == 1);
    REQUIRE(stream.seek(seed - 2) == static_cast<std::int64_t>(seed - 2));
    REQUIRE(stream.read(sample, sizeof(sample), stop) == 2 && web.received == seed);
    REQUIRE(stream.read(sample, sizeof(sample), stop) == sizeof(sample) && web.received == StreamBlock);
    REQUIRE(static_cast<std::uint8_t>(sample[0]) == seed % 251);
    REQUIRE(stream.seek(StreamBlock * 2 + 11) == StreamBlock * 2 + 11);
    REQUIRE(stream.read(sample, sizeof(sample), stop) == sizeof(sample));
    REQUIRE(static_cast<std::uint8_t>(sample[0]) == web.file[StreamBlock * 2 + 11] && web.reads == 3);
    REQUIRE(stream.seek(StreamBlock * 2 + 5) == StreamBlock * 2 + 5);
    REQUIRE(stream.read(sample, sizeof(sample), stop) == sizeof(sample) && web.reads == 3);
    REQUIRE(stream.seek(3) == 3 && stream.read(sample, sizeof(sample), stop) == sizeof(sample) && web.reads == 3);
    const auto transfer = io->snapshot();
    REQUIRE(transfer.accepted == 3 && transfer.misses == 2 && transfer.verifiedBytes == StreamBlock * 2 &&
            transfer.duplicateBytes == 0 && transfer.prefixBytes == seed);
    REQUIRE(stream.seek(stream.size()) == stream.size() && stream.read(sample, 1, stop) == 0);
    REQUIRE(stream.seek(-1) < 0 && stream.seek(stream.size() + 1) < 0);
    REQUIRE(stream.seek(0) == 0);
    stop.store(true);
    REQUIRE(stream.read(sample, 1, stop) < 0 && stream.error().kind == Error::Cancelled);
    stop.store(false);

    const auto before = web.received.load();
    auto reference = prepareVideo(client, mp4, stop, {PlaybackMode::Reference});
    REQUIRE(reference && reference.value.first.size() == StreamBlock && web.received == before + StreamBlock);
    const auto referenceIo = reference.value.request.io;
    RemoteStream old(client, std::move(reference.value));
    REQUIRE(old.seek(StreamBlock * 2) > 0 && old.read(sample, 1, stop) == 1);
    REQUIRE(old.seek(0) == 0 && old.read(sample, 1, stop) == 1 && referenceIo->snapshot().duplicateBytes == StreamBlock);

    auto remote = client.openRemote(mp4, stop);
    REQUIRE(remote);
    PreviewLoad rejected;
    rejected.reset();
    web.mode = MemoryOrigin::Reply::Whole;
    const auto transferred = web.received.load();
    REQUIRE(client.readRemote(remote.value, 0, 10, stop, nullptr, &rejected).error.kind == Error::NoRange);
    REQUIRE(web.received == transferred);
    REQUIRE(rejected.snapshot().bytes == 0 && !rejected.snapshot().reading && rejected.snapshot().percent() == -1);
    PlaybackIo rejectedRate;
    REQUIRE(client.readRemote(remote.value, 0, 10, stop, &rejectedRate).error.kind == Error::NoRange);
    REQUIRE(!rejectedRate.snapshot().reading && rejectedRate.snapshot().liveMbps() == 0.);
    web.mode = MemoryOrigin::Reply::BadRange;
    REQUIRE(client.readRemote(remote.value, 2, 10, stop).error.kind == Error::Changed);
    web.mode = MemoryOrigin::Reply::Range;
    REQUIRE(client.readRemote(remote.value, 3, 10, stop));
    web.mode = MemoryOrigin::Reply::Changed;
    REQUIRE(client.readRemote(remote.value, 4, 10, stop).error.kind == Error::Changed);
    web.mode = MemoryOrigin::Reply::Denied;
    auto links = web.links.load();
    REQUIRE(client.readRemote(remote.value, 7, 10, stop).error.kind == Error::Restricted);
    REQUIRE(web.links == links + 1);
    REQUIRE(client.readRemote(remote.value, 7, 10, stop).error.kind == Error::Restricted);
    REQUIRE(web.links == links + 1);

    const auto refused = std::make_shared<PlaybackIo>();
    auto failedStart = prepareVideo(client, mp4, stop, {PlaybackMode::Optimized, 0, refused});
    REQUIRE(!failedStart && failedStart.error.kind == Error::Restricted);
    REQUIRE(refused->snapshot().failed == 1 && refused->snapshot().lastStatus == 403 &&
            refused->snapshot().prefixBytes == 0 && refused->snapshot().stage == PlaybackStage::Read);
    REQUIRE(web.links == links + 2);
    web.denyLink = true;
    const auto badAuth = std::make_shared<PlaybackIo>();
    REQUIRE(prepareVideo(client, mp4, stop, {PlaybackMode::Optimized, 0, badAuth}).error.kind == Error::Restricted);
    REQUIRE(badAuth->snapshot().stage == PlaybackStage::Authorize && badAuth->snapshot().requests == 0);
    REQUIRE(!badAuth->snapshot().liveMBps);
    web.denyLink = false;

    {
        using namespace std::chrono_literals;
        MemoryOrigin slow;
        Client reader(slow, requestId);
        slow.file.assign(TextLimit, 42);
        slow.firstByteDelay = 120ms;
        slow.chunkDelay = 60ms;
        auto file = reader.openRemote({"test-file", "慢速.mp4", slow.file.size(), false}, stop);
        REQUIRE(file);
        PlaybackIo live;
        std::atomic_bool done{false}, succeeded{false};
        std::thread worker([&] {
            succeeded = static_cast<bool>(reader.readRemote(file.value, 0, slow.file.size(), stop, &live));
            done = true;
        });
        bool waiting = false, receiving = false;
        for (const auto until = std::chrono::steady_clock::now() + 3s;
             !done && std::chrono::steady_clock::now() < until; ) {
            const auto snapshot = live.snapshot();
            waiting |= snapshot.reading && snapshot.liveMBps == 0.;
            receiving |= snapshot.reading && snapshot.liveMBps > 0. && snapshot.accepted == 0;
            std::this_thread::sleep_for(2ms);
        }
        worker.join();
        const auto arrived = live.snapshot();
        REQUIRE(succeeded && waiting && receiving && !arrived.reading && arrived.verifiedBytes == slow.file.size());
    }

    MemoryOrigin tiny;
    Client tinyClient(tiny, requestId);
    tiny.file.resize(seed * 3, 42);
    tiny.mode = MemoryOrigin::Reply::Whole;
    auto legacyWhole = prepareVideo(tinyClient, {"test-file", "很短.mp4", tiny.file.size(), false}, stop);
    REQUIRE(legacyWhole && legacyWhole.value.first.size() == tiny.file.size() && tiny.received == tiny.file.size());
    REQUIRE(legacyWhole.value.request.io->snapshot().failed == 1 && tiny.reads == 2);
    tiny.file.resize(StreamBlock + 12);
    REQUIRE(prepareVideo(tinyClient, {"test-file", "较长.mp4", tiny.file.size(), false}, stop).error.kind == Error::NoRange);
    REQUIRE(tiny.reads == 3 && tiny.received == seed * 3);

    const std::string text = "第一行\r\n含有\t制表符\n第三行";
    auto p = textPreview(text, false);
    REQUIRE(p && p.value.lines.size() == 3 && p.value.lines[1] == "含有    制表符");
    REQUIRE(textPreview("\xef\xbb\xbf" "中文", false).value.lines[0] == "中文");
    REQUIRE(textPreview("abc\xe4\xb8", true).value.lines[0] == "abc");
    REQUIRE(textPreview("abc\xe4\xb8", false).error.kind == Error::TextEncoding);
    REQUIRE(textPreview("abc\xff", true).error.kind == Error::TextEncoding);
    REQUIRE(textPreview(std::string(120, 'W'), false).value.lines.size() == 3);
    REQUIRE(!imagePreview({0x89, 'P', 'N', 'G', 0, 0, 0, 0}));
    web.mode = MemoryOrigin::Reply::Range;
    web.file.assign(TextLimit + 40, 'A');
    auto txt = loadPreview(client, {"test-file", "notes.txt", web.file.size(), false}, stop);
    REQUIRE(txt && txt.value.truncated && txt.value.lines.size() > TextRows);
    {
        using namespace std::chrono_literals;
        MemoryOrigin slow;
        Client reader(slow, requestId);
        slow.file.assign(TextLimit * 2, 'A');
        slow.chunkDelay = 50ms;
        PreviewLoad progress;
        progress.reset();
        std::atomic_bool done{false}, succeeded{false};
        std::thread worker([&] {
            succeeded = static_cast<bool>(loadPreview(reader, {"test-file", "慢速.txt", slow.file.size(), false},
                                                      stop, {}, &progress));
            done = true;
        });
        bool sawPartial = false;
        for (const auto deadline = std::chrono::steady_clock::now() + 2s;
             !done && std::chrono::steady_clock::now() < deadline; ) {
            const auto state = progress.snapshot();
            sawPartial |= state.reading && state.bytes > 0 && state.bytes < state.planned &&
                          state.percent() > 0 && state.percent() < 100;
            std::this_thread::sleep_for(2ms);
        }
        worker.join();
        const auto final = progress.snapshot();
        REQUIRE(succeeded && sawPartial && !final.reading && final.percent() == 100 && final.bytes == final.planned);
    }
    {
        const auto beforeLinks = web.links.load();
        const auto checkPages = [&](const std::string& input, std::size_t offset, std::string_view expected) {
            web.file.assign(input.begin(), input.end());
            const Entry entry{"test-file", "日志.MD", web.file.size(), false};
            auto head = loadPreview(client, entry, stop);
            REQUIRE(head && head.value.next == offset && head.value.text.offset == 0);
            auto tail = loadPreview(client, entry, stop, {head.value.text.file, head.value.next});
            REQUIRE(tail && tail.value.next == 0 && tail.value.text.offset == offset);
            REQUIRE(!tail.value.lines.empty() && tail.value.lines.front() == expected);
            web.mode = MemoryOrigin::Reply::Changed;
            REQUIRE(loadPreview(client, entry, stop, {tail.value.text.file, 0}).error.kind == Error::Changed);
            web.mode = MemoryOrigin::Reply::Range;
        };
        checkPages(std::string(TextLimit - 1, 'x') + "新一段", TextLimit - 1, "新一段");
        checkPages(std::string(TextLimit - 1, 'x') + "\r\n下一行", TextLimit - 1, "");
        checkPages(std::string(TextLimit - 6, 'x') + "\n跨段的第一行", TextLimit - 5, "跨段的第一行");
        REQUIRE(web.links == beforeLinks + 3);
    }
    REQUIRE(previewKind({"test-file", "photo.WEBP", {}, false}) == PreviewKind::Image);
    REQUIRE(loadPreview(client, {"test-file", "large.jpg", MaxImageBytes + 1, false}, stop).error.kind ==
            Error::PreviewLimit);
    std::cout << "Memory-only read, byte seek, range refusal, ETag, reauthorization and UTF-8 preview passed\n";
}
