#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

using namespace qdnx;
using namespace std::chrono_literals;

std::vector<std::uint8_t> bytes(const char* name) {
    std::ifstream file(name, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

template<class Test> bool until(Player& player, Test test, std::chrono::milliseconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    do {
        player.pulse();
        if (player.frame().pixels) player.presented(clockUs(), 0, 0);
        if (test(player.status())) return true;
        if (player.status().error) {
            std::cerr << "Playback failed: " << static_cast<int>(player.status().error.kind) << '\n';
            return false;
        }
        std::this_thread::sleep_for(12ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

int main(int argc, char** argv) {
    REQUIRE(argc == 4);
    std::atomic_bool cancel{false};
    MemoryOrigin origin;
    Client client(origin, requestId);
    origin.file = bytes(argv[2]);
    auto png = loadPreview(client, {"test-file", "测试.png", origin.file.size(), false}, cancel);
    REQUIRE(png && png.value.image.width == 128 && png.value.image.height == 72);
    const auto blue = png.value.image.rgba.at(130);
    REQUIRE((blue >> 16 & 255) > 240 && (blue & 255) < 27);
    origin.file = bytes(argv[3]);
    auto jpg = loadPreview(client, {"test-file", "测试.jpg", origin.file.size(), false}, cancel);
    REQUIRE(jpg && jpg.value.image.width == 96 && jpg.value.image.height == 64);
    REQUIRE((jpg.value.image.rgba.at(100) & 255) > 220);

    origin.file = bytes(argv[1]);
    REQUIRE(origin.file.size() > 100000);
    auto open = prepareVideo(client, {"test-file", "测试.mp4", origin.file.size(), false}, cancel);
    REQUIRE(open);
    auto tuned = std::make_unique<Player>(client);
    auto& player = *tuned;
    REQUIRE(!player.start(std::move(open.value)));
    REQUIRE(until(player, [](const auto& s) { return s.loaded && s.seekable && s.hasFrame &&
                                                   s.duration > 10. && s.position > .25; }, 10s));
    const auto frame = player.frame();
    const auto* rendered = frame.pixels;
    REQUIRE(frame.width == VideoWidth && frame.height == VideoHeight && rendered &&
            std::any_of(rendered, rendered + static_cast<std::size_t>(frame.stride) * frame.height,
                                    [](std::uint32_t px) { return (px & 0x00ffffffu) != 0; }));
    REQUIRE(player.report().firstFrameUs && player.report().io.prefixBytes ==
        std::min(origin.file.size(), firstReadBytes(PlaybackMode::Optimized)));
    REQUIRE(player.report().sourceAverageMbps == origin.file.size() * 8. / (player.status().duration * 1'000'000.));
    REQUIRE(player.togglePause());
    REQUIRE(until(player, [](const auto& s) { return s.paused; }, 3s));
    const auto pausedAt = player.status().position;
    REQUIRE(!until(player, [&](const auto& s) { return s.position > pausedAt + .20; }, 550ms));
    REQUIRE(player.seekBy(2.0) && player.seekBy(3.0));
    REQUIRE(until(player, [&](const auto& s) { return s.paused && s.position > pausedAt + 4.5 &&
        player.report().seekFrames == 1; }, 6s));
    REQUIRE(player.report().seekInputs == 2 && player.report().seekCommands == 1 && player.report().latestSeekUs);
    player.setDisplay(DisplayQuality::Automatic, true);
    REQUIRE(until(player, [&](const auto&) { return player.frame().width == FullVideoWidth; }, 3s));
    player.setDisplay(DisplayQuality::Economy, true);
    REQUIRE(until(player, [&](const auto&) {
        const auto f = player.frame();
        return f.width == 854 && f.height == 480 && f.stride >= f.width && f.stride % 16 == 0;
    }, 3s));
    REQUIRE(player.seekTo(.68));
    REQUIRE(until(player, [&](const auto& s) { return s.paused && s.position > 7.9 && s.position < 8.6 &&
        player.report().seekFrames == 2; }, 5s));
    REQUIRE(!player.setSpeed(5.0) && player.setSpeed(1.5));
    REQUIRE(until(player, [](const auto& s) { return s.speed == 1.5; }, 3s));
    REQUIRE(player.status().sourceWidth == 480 && player.status().sourceHeight == 270);
    const auto afterSeek = player.status().position;
    REQUIRE(player.togglePause());
    REQUIRE(until(player, [&](const auto& s) { return !s.paused && s.position > afterSeek + .25; }, 5s));
    player.requestStop();
    REQUIRE(until(player, [](const auto& s) { return s.ended; }, 3s));
    tuned.reset();

    auto reference = prepareVideo(client, {"test-file", "测试.mp4", origin.file.size(), false}, cancel,
                                  {PlaybackMode::Reference});
    REQUIRE(reference);
    Player old(client);
    REQUIRE(!old.start(std::move(reference.value)));
    REQUIRE(until(old, [](const auto& s) { return s.loaded && s.seekable && s.hasFrame && s.duration > 10.; }, 6s));
    REQUIRE(old.seekBy(2.0) && old.seekBy(3.0));
    REQUIRE(old.report().seekInputs == 2 && old.report().seekCommands == 2);
    old.requestStop();
    REQUIRE(until(old, [](const auto& s) { return s.ended; }, 4s));
    std::cout << "Real MP4 decode, pause, exact seek, 2-to-1 batching vs 0.3.0, 1.5x, full/480p and JPG/PNG passed\n";
}
