#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

// Actual libmpv demux/decode, verified ranges, no server, user account or port.
// --measure also runs against the unmodified .4 playback sources for comparison.
int main(int argc, char** argv) {
    REQUIRE((argc == 3 || argc == 4) && (std::string_view(argv[2]) == "--measure" || std::string_view(argv[2]) == "--check"));
    MemoryOrigin origin;
    std::ifstream media(argv[1], std::ios::binary);
    REQUIRE(media);
    origin.file.assign(std::istreambuf_iterator<char>(media), {});
    REQUIRE(origin.file.size() > 12 * 1024 * 1024);
    const auto firstByteMs = number(argc == 4 ? argv[3] : "60");
    REQUIRE(firstByteMs && *firstByteMs <= 100);
    origin.firstByteDelay = std::chrono::milliseconds(*firstByteMs);
    origin.chunkDelay = 1ms; // per 32 KiB, identical on both runs
    std::atomic_bool cancel{false};
    Client client(origin, requestId);
    auto cacheRoot = (fs::temp_directory_path() / "qdnx-original-io-XXXXXX").string();
    REQUIRE(::mkdtemp(cacheRoot.data()));
    {
        const auto start = clockUs();
        auto source = prepareVideo(client, {"test-file", "原画.mp4", origin.file.size(), false},
                                   cancel, {PlaybackMode::Wiliwili, start});
        REQUIRE(source && source.value.first.empty() && origin.reads == 0);
        auto tuning = defaultPlaybackTuning(PlaybackMode::Wiliwili);
        tuning.wiliConfigDir = cacheRoot;
        Player player(client);
        REQUIRE(!player.start(std::move(source.value), VideoDecoder::Software, tuning));
        const auto until = [&](auto done, Tick limit) {
            const auto deadline = clockUs() + limit;
            do {
                player.pulse();
                if (player.frame().pixels) player.presented(clockUs(), 0, 0);
                if (player.status().error) return false;
                if (done(player.status())) return true;
                std::this_thread::sleep_for(4ms);
            } while (clockUs() < deadline);
            return false;
        };
        REQUIRE(until([](const auto& s) { return s.eof && s.hasFrame; }, 55'000'000));
        const auto d = player.report();
        REQUIRE(d.sourceAverageMbps.value_or(0.) > 18. && !d.fileCacheBytes);
        REQUIRE(d.io.failed == 0 && d.io.accepted && d.io.verifiedBytes >= origin.file.size() * 98 / 100);
        const double mean = static_cast<double>(d.io.verifiedBytes) / d.io.accepted / 1024.;
        std::cout << std::fixed << std::setprecision(2)
                  << "1x first_byte_ms=" << *firstByteMs << " original_Mbps=" << *d.sourceAverageMbps
                  << " requests=" << d.io.accepted
                  << " bytes=" << d.io.verifiedBytes << " mean_KiB=" << mean
                  << " active_read_s=" << d.io.acceptTime / 1e6 << " first_frame_s=" << d.firstFrameUs.value_or(0) / 1e6
                  << " rebuffers=" << d.rebufferCount << " rebuffer_s=" << d.rebufferUs / 1e6 << std::endl;
        if (std::string_view(argv[2]) == "--check") REQUIRE(mean >= 128.);
        REQUIRE(player.seekTo(.4));
        REQUIRE(until([&](const auto& s) { return !s.eof && !s.seeking && std::abs(s.position - .4 * s.duration) < .4; },
                      6'000'000));
        player.requestStop();
        REQUIRE(until([](const auto& s) { return s.ended; }, 4'000'000));
    }
    const fs::path root(cacheRoot);
    REQUIRE(!fs::exists(root / "cache/media"));
    REQUIRE(fs::remove_all(root) > 0);
}
