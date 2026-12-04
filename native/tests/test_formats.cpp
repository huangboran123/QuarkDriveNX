#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

using namespace qdnx;
using namespace std::chrono_literals;

namespace {

struct Case {
    const char* tableName;
    VideoContainer container;
    const char* video;
    const char* audio;
};

constexpr Case Cases[]{
    {"样片.MOV",  VideoContainer::Mov,      "h264",       "aac"},
    {"样片.3gp",  VideoContainer::Mov,      "h263",       "aac"},
    {"错标.MP4",  VideoContainer::Matroska, "hevc",       "aac"},
    {"样片.WebM", VideoContainer::Matroska, "vp9",        "opus"},
    {"样片.TS",   VideoContainer::MpegTs,   "h264",       "aac"},
    {"样片.M2TS", VideoContainer::MpegTs,   "h264",       "aac"},
    {"样片.AVI",  VideoContainer::Avi,      "mpeg4",      "pcm_s16le"},
    {"样片.FLV",  VideoContainer::Flv,      "flv1",       "aac"},
    {"样片.MPG",  VideoContainer::MpegPs,   "mpeg2video", "mp2"},
    {"样片.WMV",  VideoContainer::Asf,      "wmv2",       "wmav2"},
    {"样片.VOB",  VideoContainer::MpegPs,   "mpeg2video", "mp2"},
    {"样片.3G2",  VideoContainer::Mov,      "h263",       "aac"},
    {"样片.fmp4", VideoContainer::Mov,      "h264",       "aac"},
    {"样片.ogv",  VideoContainer::Ogg,      "theora",     "vorbis"},
    {"样片.mxf",  VideoContainer::Mxf,      "mpeg2video", "pcm_s16le"},
    {"样片.rm",   VideoContainer::RealMedia,"rv20",       "ac3"},
    {"样片.dv",   VideoContainer::Dv,       "dvvideo",    "pcm_s16le"},
    {"样片.m2v",  VideoContainer::MpegVideo,"mpeg2video", ""},
    {"样片.h264", VideoContainer::H264,     "h264",       ""},
    {"样片.hevc", VideoContainer::Hevc,     "hevc",       ""},
};

template<class Predicate>
bool pumpWhile(Player& player, Predicate predicate, std::chrono::milliseconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    do {
        player.pulse();
        if (predicate()) return true;
        if (player.status().error || player.status().ended) return false;
        std::this_thread::sleep_for(8ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

}

int main(int argc, char** argv) {
    REQUIRE(argc == 2 + static_cast<int>(std::size(Cases)));
    constexpr PlaybackTuning standard, tuned{true, 2};
    static_assert(standard.forwardMiB(PlaybackMode::Optimized) == 12 && standard.backMiB() == 2);
    static_assert(standard.forwardMiB(PlaybackMode::Reference) == 8 && tuned.forwardMiB(PlaybackMode::Reference) == 16);
    PlaybackReport route;
    route.failure = {Error::VideoPixels};
    route.width = 3840;
    route.height = 2160;
    route.formats.video = "hevc";
    REQUIRE(shouldTryLargeVideo(VideoDecoder::PreferHardware, false, route));
    REQUIRE(!shouldTryLargeVideo(VideoDecoder::Software, false, route));
    REQUIRE(!shouldTryLargeVideo(VideoDecoder::LargeHardware, false, route));
    REQUIRE(!shouldTryLargeVideo(VideoDecoder::PreferHardware, true, route));
    route.formats.video = "av1";
    REQUIRE(!shouldTryLargeVideo(VideoDecoder::PreferHardware, false, route));
    route.failure = {Error::VideoOutput};
    route.gpuOutput = true;
    REQUIRE(shouldRetrySoftware(VideoDecoder::PreferHardware, false, route));
    REQUIRE(shouldRetrySoftware(VideoDecoder::Software, false, route));
    REQUIRE(!shouldRetrySoftware(VideoDecoder::SafeSoftware, false, route));
    REQUIRE(!shouldRetrySoftware(VideoDecoder::LargeHardware, false, route));
    std::atomic_bool cancel{false};
    for (std::size_t i = 0; i < std::size(Cases); ++i) {
        const auto& sample = Cases[i];
        MemoryOrigin origin;
        Client client(origin, requestId);
        std::ifstream file(argv[i + 1], std::ios::binary);
        origin.file.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        REQUIRE(!origin.file.empty());
        auto opened = prepareVideo(client, {"test-file", sample.tableName, origin.file.size(), false}, cancel);
        REQUIRE(opened && opened.value.container == sample.container);
        Player player(client);
        const auto start = player.start(std::move(opened.value));
        if (start) std::cerr << sample.tableName << ": " << explain(start) << '\n';
        REQUIRE(!start);
        const auto ready = pumpWhile(player, [&] {
            const auto f = player.report().formats;
            return player.status().loaded && player.status().hasFrame && !f.video.empty() && (!sample.audio[0] || !f.audio.empty());
        }, 4s);
        const auto formats = player.report().formats;
        std::cout << sample.tableName << ": " << formats.container << " / " << formats.video << " / " << formats.audio << std::endl;
        if (!ready) std::cerr << explain(player.status().error) << '\n';
        REQUIRE(ready);
        REQUIRE(formats.container == videoContainerName(sample.container));
        REQUIRE(formats.video == sample.video && formats.audio == sample.audio);
        REQUIRE(formats.hardware.empty() || formats.hardware == "no");
        player.requestStop();
        REQUIRE(pumpWhile(player, [&] { return player.status().ended; }, 3s));
    }

    {
        MemoryOrigin origin;
        Client client(origin, requestId);
        std::ifstream file(argv[argc - 1], std::ios::binary);
        origin.file.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        auto prepared = prepareVideo(client, {"test-file", "多轨.mkv", origin.file.size(), false}, cancel);
        REQUIRE(prepared);
        Player player(client);
        REQUIRE(!player.start(std::move(prepared.value), VideoDecoder::Software, tuned));
        const auto& state = player.status();
        REQUIRE(pumpWhile(player, [&] {
            return state.hasFrame && state.audioCount == 2 && state.audioId != 0 && state.subtitleCount == 1 &&
                   player.report().audioHz == 44100 && player.report().channels == 1;
        }, 4s));
        REQUIRE(player.report().cacheMiB == 16 && player.report().lowQualityDecode);
        REQUIRE(state.subtitleId == 0 && state.subtitleTracks[0].language == "zho");
        REQUIRE(player.togglePause());
        REQUIRE(pumpWhile(player, [&] { return state.paused; }, 2s));
        const int first = state.audioId;
        REQUIRE(player.stepTrack(false, 1));
        REQUIRE(pumpWhile(player, [&] { return state.audioId != 0 && state.audioId != first; }, 2s));
        REQUIRE(player.stepTrack(true, 1));
        REQUIRE(pumpWhile(player, [&] { return state.subtitleId == state.subtitleTracks[0].id; }, 2s));
        REQUIRE(player.stepTrack(true, 1));
        REQUIRE(pumpWhile(player, [&] { return state.subtitleId == 0; }, 2s));
        const auto pixel = [&](int x, int y) {
            const auto f = player.frame();
            if (!f.pixels) return std::uint32_t{};
            const auto* rgb = reinterpret_cast<const unsigned char*>(f.pixels +
                (f.height * y / 100) * f.stride + f.width * x / 100);
            return static_cast<std::uint32_t>((rgb[0] << 16) | (rgb[1] << 8) | rgb[2]);
        };
        REQUIRE(pumpWhile(player, [&] { return pixel(5, 35) == 0 && pixel(20, 35) != 0; }, 2s));
        REQUIRE(player.setAspect(VideoAspect::Stretch));
        REQUIRE(pumpWhile(player, [&] { return pixel(5, 35) != 0; }, 2s));
        const auto sampleBefore = pixel(5, 35);
        REQUIRE(player.setMirror(true));
        REQUIRE(pumpWhile(player, [&] { return pixel(5, 35) != sampleBefore; }, 2s));
        player.requestStop();
        REQUIRE(pumpWhile(player, [&] { return state.ended; }, 3s));
    }

    // Reject a playlist disguised as a supported movie; it must never play a surrounding file.
    MemoryOrigin invalid;
    const std::string playlist = "#EXTM3U\n#EXTINF:1,\nnot-a-fixture.ts\n";
    invalid.file.assign(playlist.begin(), playlist.end());
    Client client(invalid, requestId);
    auto opened = prepareVideo(client, {"test-file", "错标.mp4", invalid.file.size(), false}, cancel);
    REQUIRE(opened && opened.value.container == VideoContainer::Mov);
    Player player(client);
    REQUIRE(!player.start(std::move(opened.value)));
    REQUIRE(pumpWhile(player, [&] { return static_cast<bool>(player.status().error); }, 3s));
    REQUIRE(!player.status().hasFrame && !player.status().loaded && invalid.reads == 1);
}
