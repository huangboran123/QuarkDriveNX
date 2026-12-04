#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <fstream>
#include <iomanip>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;

namespace {

const char* label(PlaybackMode mode) {
    switch (mode) {
    case PlaybackMode::Reference: return "ref-0.3.0";
    case PlaybackMode::Optimized: return "p1-256";
    case PlaybackMode::Trial512: return "p1-512";
    case PlaybackMode::TrialGate: return "p1-256-initial-wait";
    case PlaybackMode::TrialResume1500: return "p1-256-resume-1.5s";
    case PlaybackMode::Wiliwili: return "wiliwili-native";
    }
    return "?";
}

template<class Ready>
bool sampleUntil(Player& player, Tick limit, Ready ready) {
    const auto deadline = clockUs() + limit;
    do {
        player.pulse();
        if (player.frame().pixels) player.presented(clockUs(), 0, 0); // Host-rendered frame, not a console scanout.
        if (player.status().error) return false;
        if (ready()) return true;
        std::this_thread::sleep_for(7ms);
    } while (clockUs() < deadline);
    return false;
}

PlaybackReport sample(const std::vector<std::uint8_t>& video, PlaybackMode mode, bool wave) {
    MemoryOrigin origin;
    origin.file = video;
    origin.linkDelay = 45ms;
    origin.firstByteDelay = 80ms;
    origin.chunkDelay = 16ms; // 32 KiB at a time, about 16.4 Mbps body delivery.
    if (wave) {
        origin.interruptAt = 3ull * StreamBlock;
        origin.interruption = 3200ms;
    }
    std::atomic_bool cancel{false};
    Client client(origin, requestId);
    const auto start = clockUs();
    auto opened = prepareVideo(client, {"test-file", "合成样片.mp4", video.size(), false},
                               cancel, {mode, start});
    REQUIRE(opened);
    Player player(client);
    REQUIRE(!player.start(std::move(opened.value)));
    REQUIRE(sampleUntil(player, 15'000'000, [&] { return player.report().firstFrameUs.has_value(); }));
    const auto first = player.report();
    if (wave) {
        REQUIRE(player.setSpeed(2.0));
        REQUIRE(sampleUntil(player, 18'000'000, [&] {
            const auto& s = player.status();
            return s.ended || (s.position >= 14.0 && !s.buffering);
        }));
    }
    const auto active = wave ? player.report() : first;
    player.requestStop();
    REQUIRE(sampleUntil(player, 12'000'000, [&] { return player.status().ended; }));
    return active;
}

void row(std::string_view scene, PlaybackMode mode, const std::vector<PlaybackReport>& samples) {
    std::vector<Tick> frames, prefix, stalls;
    unsigned requests = 0, rebuffer = 0;
    std::uint64_t bytes = 0;
    for (const auto& s : samples) {
        frames.push_back(*s.firstFrameUs);
        prefix.push_back(*s.io.prefixUs);
        stalls.push_back(s.rebufferUs);
        requests += s.io.requests;
        rebuffer += s.rebufferCount;
        bytes += s.io.duplicateBytes;
    }
    const auto median = [](std::vector<Tick>& us) {
        std::sort(us.begin(), us.end());
        return us[us.size() / 2] / 1000.;
    };
    std::cout << scene << ',' << label(mode) << ',' << samples.size() << ','
              << samples.front().io.prefixBytes / 1024 << ',' << std::fixed << std::setprecision(1) << median(prefix)
              << ',' << median(frames) << ',' << frames.front() / 1000. << ',' << frames.back() / 1000.
              << ',' << median(stalls) << ',' << rebuffer << ',' << requests << ',' << bytes << std::endl;
}

}

int main(int argc, char** argv) {
    REQUIRE(argc == 4 || argc == 5);
    const auto runs = number(argv[3]);
    REQUIRE(runs && *runs >= 1 && *runs <= 40 && *runs % 2);
    const bool waves = argc == 5 && std::string_view(argv[4]) == "wave";
    auto read = [](const char* path) {
        std::ifstream file(path, std::ios::binary);
        return std::vector<std::uint8_t>{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    };
    const auto head = read(argv[1]), tail = read(argv[2]);
    REQUIRE(head.size() > 3 * StreamBlock && tail.size() > 3 * StreamBlock);
    std::cout << "case,mode,n,prefix_KiB,prefix_median_ms,first_median_ms,first_min_ms,first_max_ms,"
                 "stall_median_ms,stall_count_sum,range_attempt_sum,repeat_bytes_sum\n";
    constexpr PlaybackMode modes[]{PlaybackMode::Reference, PlaybackMode::Optimized,
                                   PlaybackMode::Trial512, PlaybackMode::TrialGate};
    if (waves) {
        for (const auto mode : {PlaybackMode::Reference, PlaybackMode::Optimized, PlaybackMode::TrialResume1500}) {
            std::vector<PlaybackReport> results;
            for (std::uint64_t i = 0; i < *runs; ++i) results.push_back(sample(head, mode, true));
            row("head-wave-2x", mode, results);
        }
        return 0;
    }
    for (const auto& scene : {std::string_view("head-index"), std::string_view("tail-index")}) {
        std::array<std::vector<PlaybackReport>, 4> results;
        for (std::uint64_t i = 0; i < *runs; ++i) for (std::size_t j = 0; j < results.size(); ++j) {
            const auto n = (j + i) % results.size();
            results[n].push_back(sample(scene == "head-index" ? head : tail, modes[n], false));
        }
        for (std::size_t n = 0; n < results.size(); ++n) row(scene, modes[n], results[n]);
    }
}
