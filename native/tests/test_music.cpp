#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <fstream>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;

template<class Predicate>
bool until(Player& player, Predicate ready, std::chrono::milliseconds limit = 4s) {
    const auto end = std::chrono::steady_clock::now() + limit;
    do {
        player.pulse();
        if (ready()) return true;
        if (player.status().error || player.status().ended) return false;
        std::this_thread::sleep_for(8ms);
    } while (std::chrono::steady_clock::now() < end);
    return false;
}

int main(int argc, char** argv) {
    constexpr const char* names[]{"片段.mp3", "片段.flac", "片段.WAV", "片段.AAC", "片段.M4A", "片段.opus", "片段.ogg", "片段.aiff"};
    constexpr const char* codecs[]{"mp3", "flac", "pcm_s16le", "aac", "alac", "opus", "vorbis", "pcm_s16be"};
    REQUIRE(argc == static_cast<int>(std::size(names)) + 4);
    std::atomic_bool cancel{false};
    for (std::size_t i = 0; i < std::size(names) + 3; ++i) {
        MemoryOrigin origin;
        Client client(origin, requestId);
        std::ifstream file(argv[i + 1], std::ios::binary);
        origin.file.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        REQUIRE(!origin.file.empty());
        const bool audio = i < std::size(names);
        const bool main10 = i == std::size(names) + 2;
        const char* name = audio ? names[i] : main10 ? "HEVC十位样片.mkv" : "样片.mp4";
        auto opened = prepareVideo(client, {"test-file", name, origin.file.size(), false}, cancel);
        REQUIRE(opened && opened.value.audioOnly == audio);
        Player player(client);
        REQUIRE(!player.start(std::move(opened.value)));
        if (!audio) {
            REQUIRE(until(player, [&] { return static_cast<bool>(player.status().error); }));
            const auto report = player.report();
            std::cout << explain(report.failure) << " · " << playbackStageName(report.stage) << " · "
                      << report.width << 'x' << report.height << '\n';
            REQUIRE(!player.frame().pixels && report.stage == PlaybackStage::Decode);
            REQUIRE(report.failure.kind == (i == std::size(names) ? Error::NoVideoTrack : Error::VideoPixels));
            if (main10) {
                // libmpv may hit max_pixels before publishing track-list. In
                // that case the codec stays unknown instead of being guessed.
                REQUIRE(report.formats.video.empty() || report.formats.video == "hevc");
                REQUIRE(report.width == 3840 && report.height == 2160 && !report.firstFrameUs);
                REQUIRE(report.backend == RenderBackend::Cpu && report.decoderMaxPixels == SoftwarePixels);
                REQUIRE(shouldTryLargeVideo(VideoDecoder::PreferHardware, false, report));
                REQUIRE(!shouldTryLargeVideo(VideoDecoder::Software, false, report));
                REQUIRE(!shouldTryLargeVideo(VideoDecoder::LargeHardware, false, report));
            }
            continue;
        }
        const auto ready = until(player, [&] { return player.status().ready() && player.status().position > .08; });
        if (!ready) std::cerr << names[i] << ": " << explain(player.status().error) << '\n';
        REQUIRE(ready);
        REQUIRE(player.status().audioOnly && !player.status().hasFrame && !player.frame().pixels);
        REQUIRE(player.report().formats.audio == codecs[i] && player.report().firstFrameUs.has_value());
        if (i == 0 || i == 4) {
            REQUIRE(player.status().title == "合成曲目" && player.status().artist == "小怪测试");
            REQUIRE(player.togglePause() && until(player, [&] { return player.status().paused; }));
            REQUIRE(player.setSpeed(1.5) && until(player, [&] { return player.status().speed == 1.5; }));
            REQUIRE(player.seekTo(.65));
            REQUIRE(until(player, [&] { return !player.status().seekTarget && player.status().position > 2.; }));
            REQUIRE(player.report().latestSeekUs.has_value());
        }
        player.requestStop();
        REQUIRE(until(player, [&] { return player.status().ended; }));
    }
}
