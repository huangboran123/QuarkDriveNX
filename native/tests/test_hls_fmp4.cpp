#include "qdnx_client.hpp"
#include "qdnx_hls_iso.hpp"
#include "hls_memory_origin.hpp"

using namespace qdnx;
using namespace qdnx::fixtures;

namespace {

const std::string Heading = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-PLAYLIST-TYPE:VOD\n#EXT-X-TARGETDURATION:3\n";
const std::string Map = "#EXT-X-MAP:URI=\"init.mp4?fixture=opaque\"\n";
const std::string Parts = "#EXTINF:2.0,\na.m4s\n#EXTINF:2.0,\nb.m4s\n#EXT-X-ENDLIST\n";
const std::string Url = std::string(Origin) + "high/index.m3u8";
std::string requestId() { return "test-fmp4"; }

std::string box(const char* kind, std::string value) {
    const auto size = static_cast<std::uint32_t>(8 + value.size());
    std::string out{char(size >> 24), char(size >> 16), char(size >> 8), char(size)};
    out.append(kind, 4);
    out += value;
    return out;
}
std::string makeInit() {
    return box("ftyp", std::string("iso6\0\0\0\0iso6", 12)) +
           box("moov", box("trak", box("mdia", "test")) + box("mvex", box("trex", "test")));
}
std::string makePart() {
    return box("styp", std::string("msdh\0\0\0\0msdh", 12)) +
           box("moof", box("traf", "test")) + box("mdat", std::string(62, 'a'));
}
const std::uint8_t* bytes(const std::string& value) {
    return reinterpret_cast<const std::uint8_t*>(value.data());
}

void testPlaylist() {
    auto plan = readHlsPlaylist(Heading + Map + Parts, Url);
    REQUIRE(plan && plan.value->fmp4() && plan.value->segments.size() == 2);
    REQUIRE(plan.value->partFormat() == HlsPartFormat::FragmentedMp4);
    REQUIRE(plan.value->atTime(2.01) == 1);
    REQUIRE(plan.value->timeBefore(1) == 2'000'000 && plan.value->timeBefore(0) == 0);
    REQUIRE(plan.value->initAddress.value == std::string(Origin) + "high/init.mp4?fixture=opaque");
    const auto text = hlsMemoryManifest(*plan.value, "https://qdnx.invalid/hls/1/");
    REQUIRE(text.find("#EXT-X-MAP:URI=\"https://qdnx.invalid/hls/1/init.mp4\"") != std::string::npos);
    REQUIRE(text.find("/0.mp4") != std::string::npos && text.find("/1.mp4") != std::string::npos);
    REQUIRE(text.find("media.quark.cn") == std::string::npos && text.find("fixture=") == std::string::npos);
    const auto tail = hlsMemoryManifest(*plan.value, "", 1);
    REQUIRE(tail.find("#EXT-X-MEDIA-SEQUENCE:1\n") != std::string::npos &&
            tail.find("0.mp4") == std::string::npos && tail.find("1.mp4") != std::string::npos);
    REQUIRE(tail.find("#EXT-X-MAP:URI=\"init.mp4\"") != std::string::npos);
    REQUIRE(hlsMemoryPart(*plan.value, "init.mp4")->initialization);
    REQUIRE(hlsMemoryPart(*plan.value, "1.mp4")->index == 1);
    for (const auto* bad : {"0.ts", "01.mp4", "2.mp4", "../1.mp4", "init.mp4?x=1", "INIT.mp4"})
        REQUIRE(!hlsMemoryPart(*plan.value, bad));
    auto ts = readHlsPlaylist(Heading + Parts, Url);
    REQUIRE(ts && !ts.value->fmp4() && !plan.value->sameTimeline(*ts.value));
    REQUIRE(hlsMemoryPart(*ts.value, "0.ts") && !hlsMemoryPart(*ts.value, "init.mp4"));
    for (const auto* bad : {
        "#EXT-X-MAP:URI=\"http://media.quark.cn/init.mp4\"\n",
        "#EXT-X-MAP:URI=\"https://outside.invalid/test.mp4\"\n",
        "#EXT-X-MAP:URI=\"https://drive-pc.quark.cn/1/clouddrive/file/download\"\n",
        "#EXT-X-MAP:URI=\"x.mp4\",BYTERANGE=\"52@0\"\n",
        "#EXT-X-MAP:URI=x.mp4\n",
        "#EXT-X-MAP:URI=\"x.mp4\" extra\n"})
        REQUIRE(!readHlsPlaylist(Heading + bad + Parts, Url));
    REQUIRE(!readHlsPlaylist(Heading + Map + "#EXT-X-MAP:URI=\"other.mp4\"\n" + Parts, Url));
    REQUIRE(!readHlsPlaylist(Heading + Map + "#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"key\"\n" + Parts, Url));
    REQUIRE(!readHlsPlaylist(Heading + Map + "#EXT-X-BYTERANGE:100@0\n" + Parts, Url));
    REQUIRE(!readHlsPlaylist(Heading + "#EXTINF:2.0,\na.ts\n" + Map + Parts, Url));
}

void testHeaders() {
    auto init = makeInit();
    REQUIRE(hlsiso::initialization(bytes(init), init.size()));
    REQUIRE(!hlsiso::initialization(bytes(init), init.size() - 1));
    const auto withKey = box("ftyp", std::string(12, 'a')) +
        box("moov", box("trak", "track") + box("mvex", "fragments") + box("pssh", "fixture"));
    REQUIRE(!hlsiso::initialization(bytes(withKey), withKey.size()));
    init += box("mdat", "not an initialization section");
    REQUIRE(!hlsiso::initialization(bytes(init), init.size()));
    const auto part = makePart();
    REQUIRE(hlsiso::fragment(bytes(part), 7) == hlsiso::Prefix::NeedMore);
    REQUIRE(hlsiso::fragment(bytes(part), part.size(), part.size()) == hlsiso::Prefix::Valid);
    REQUIRE(hlsiso::fragment(bytes(part), part.size(), 26) == hlsiso::Prefix::Invalid);
    auto bad = part;
    bad.replace(bad.find("moof"), 4, "moov");
    REQUIRE(hlsiso::fragment(bytes(bad), bad.size()) == hlsiso::Prefix::Invalid);
    bad = part;
    bad.replace(bad.find("mdat"), 4, "xxxx");
    REQUIRE(hlsiso::fragment(bytes(bad), bad.size()) == hlsiso::Prefix::Invalid);
}

void testDiscovery() {
    std::atomic_bool cancel{false};
    MemoryHls cloud;
    cloud.reply = offers(row("high", 960, 540), row("super", 1440, 810));
    const auto init = makeInit(), part = makePart();
    for (auto tier : {"high", "super"}) {
        const auto root = std::string(Origin) + tier + "/";
        cloud.objects[root + "index.m3u8"] = Heading + Map + Parts;
        cloud.objects[root + "init.mp4"] = init;
        cloud.objects[root + "a.m4s"] = part;
        cloud.objects[root + "b.m4s"] = part;
    }
    cloud.omitSuperLength = true; // the short 200 probe may finish below 4096 bytes
    Client client(cloud, requestId);
    auto grades = client.discoverHls(Fid, cancel);
    REQUIRE(grades && grades.value.count == 2 && cloud.probes == 2 && cloud.parts == 2);
    auto chosen = client.openHls(Fid, High, 2.5, cancel);
    REQUIRE(chosen && chosen.value->fmp4() && chosen.value->initBytes.size() == init.size());
    auto got = client.readHlsSegment(*chosen.value, 1, cancel);
    REQUIRE(got && got.value.size() == part.size());
    cloud.objects[std::string(Origin) + "high/init.mp4"] = "not an init";
    cloud.reply = offers(row("high", 960, 540),
        row("super", 1440, 810, R"(,"playable":false)"));
    HlsLookupIssue issue;
    grades = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(grades && grades.value.count == 0 && issue.step == HlsLookupStep::Segment);
    cloud.objects[std::string(Origin) + "high/init.mp4"] = init;
    cloud.objects[std::string(Origin) + "high/a.m4s"] = std::string(HlsProbeBytes, '\x47');
    REQUIRE(client.discoverHls(Fid, cancel).value.count == 0);
    auto bad = client.openHls(Fid, High, 0., cancel);
    REQUIRE(!bad && bad.error.kind == Error::VideoFormat);
    REQUIRE(!client.openHls(Fid, Super, 0., cancel));
    cancel = true;
    REQUIRE(client.discoverHls(Fid, cancel).error.kind == Error::Cancelled);
}

void writeFixture(const fs::path& path, const std::uint8_t* data, std::size_t size) {
    std::ofstream file(path, std::ios::binary);
    REQUIRE(file && file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size)));
}

// This mode takes a locally generated FFmpeg fixture, runs the real
// authorization/playlist plan against a fake origin and exports its sanitized
// layout so an independent FFmpeg process can decode it and seek in it.
void roundTrip(const fs::path& source, const fs::path& output) {
    MemoryHls cloud;
    cloud.install(source, "high");
    cloud.reply = offers(row("high", 960, 540));
    Client client(cloud, requestId);
    std::atomic_bool cancel{false};
    auto catalog = client.discoverHls(Fid, cancel);
    REQUIRE(catalog && catalog.value.count == 1);
    auto selected = client.openHls(Fid, High, 2.1, cancel);
    REQUIRE(selected && selected.value->fmp4() && selected.value->segments.size() >= 3);
    const auto& plan = *selected.value;
    fs::create_directories(output);
    const auto manifest = hlsMemoryManifest(plan, "");
    writeFixture(output / "index.m3u8", bytes(manifest), manifest.size());
    const auto first = plan.atTime(2.1);
    REQUIRE(first == 2 && plan.timeBefore(first) == 2'000'000);
    const auto resumed = hlsMemoryManifest(plan, "", first);
    writeFixture(output / "resume.m3u8", bytes(resumed), resumed.size());
    writeFixture(output / "init.mp4", plan.initBytes.data(), plan.initBytes.size());
    for (std::size_t i = 0; i < plan.segments.size(); ++i) {
        auto part = client.readHlsSegment(plan, i, cancel);
        REQUIRE(part);
        writeFixture(output / (std::to_string(i) + ".mp4"), part.value.data(), part.value.size());
    }
}
}

int main(int argc, char** argv) {
    if (argc == 3) { roundTrip(argv[1], argv[2]); return 0; }
    REQUIRE(argc == 1);
    testPlaylist();
    testHeaders();
    testDiscovery();
}
