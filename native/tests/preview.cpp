#include "qdnx_view.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>

namespace {
std::vector<char> read(const char* path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
}

int main(int argc, char** argv) {
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: qdnx_preview FONT_FILE OUTPUT.ppm "
                     "welcome|qr|qr-long|expired|verify|error|files|empty|scroll|save|progress|logout|"
                     "actions|opening|text|video|fullscreen|options|diagnostics|scrub|profile|remember|locked [VIDEO_RGBA]\n";
        return 2;
    }
    const auto font = read(argv[1]);
    qdnx::Renderer renderer;
    if (!renderer.fonts(font.data(), font.size(), font.data(), font.size())) return 3;
    qdnx::View view;
    qdnx::Page example;
    qdnx::PreviewData preview;
    qdnx::PlaybackStatus playback;
    qdnx::Profile profile;
    std::vector<std::uint32_t> frame;
    const std::string mode(argv[3]);
    if (mode == "welcome") {
        view.screen = qdnx::Screen::Welcome;
    } else if (mode == "locked") {
        view.screen = qdnx::Screen::Welcome;
        view.vaultPresent = true;
    } else if (mode == "profile") {
        view.screen = qdnx::Screen::Profile;
        profile.nickname = "离线示例账号";
        profile.accountTag = "•••• 4027";
        profile.membership = "示例 · 不代表账号权益";
        profile.used = 211'041'392'640;
        profile.capacity = 536'870'912'000;
        view.profile = &profile;
        view.vaultPresent = true;
    } else if (mode == "error") {
        view.screen = qdnx::Screen::Welcome;
        view.notice = "获取二维码：无法连接夸克，请检查 Switch 网络后重试";
    } else if (mode == "verify") {
        view.screen = qdnx::Screen::Verify;
        view.working = true;
    } else if (mode == "qr" || mode == "qr-long" || mode == "expired") {
        view.screen = qdnx::Screen::Scan;
        view.working = true;
        view.seconds = mode == "expired" ? 0 : 152;
        view.notice = "离线预览 · 示例二维码不能登录";
        auto address = std::string("https://example.test/QuarkDriveNX/preview?test=offline");
        if (mode == "qr-long") address += "&sample=" + std::string(570, 'q');
        if (!view.qr.make(address)) return 4;
    } else if (mode == "video" || mode == "fullscreen" || mode == "options" ||
               mode == "diagnostics" || mode == "scrub") {
        view.screen = qdnx::Screen::Video;
        view.mediaTitle = "离线测试片段.mp4";
        view.mediaKind = qdnx::PreviewKind::Video;
        view.playback = &playback;
        playback.loaded = playback.seekable = playback.paused = true;
        playback.buffering = false;
        playback.duration = 12.0;
        playback.position = 5.1;
        playback.speed = 1.25;
        playback.sourceWidth = 480;
        playback.sourceHeight = 270;
        playback.cached.add(1.8, 7.2);
        playback.cached.add(8.0, 10.4);
        view.speedChoice = 3;
        view.fullscreen = mode == "fullscreen" || mode == "scrub";
        if (mode == "scrub") view.scrubFraction = .78;
        if (mode == "diagnostics") {
            view.modal = qdnx::Modal::PlaybackDiag;
            view.reportAvailable = true;
            auto& sample = view.report;
            sample.firstFrameUs = 926'000;
            sample.loadedUs = 745'000;
            sample.firstRenderedUs = 908'000;
            sample.latestSeekUs = 316'000;
            sample.lastSeekPosition = 5.1;
            sample.seekInputs = 3;
            sample.seekCommands = 1;
            sample.rebufferCount = 1;
            sample.rebufferUs = 740'000;
            sample.playingUs = 5'800'000;
            sample.cacheSeconds = 2.1;
            sample.render.add(4'500);
            sample.compose.add(2'200);
            sample.present.add(1'800);
            sample.decoderDrops = 0;
            sample.outputDrops = 0;
            sample.avSync = -.002;
            auto& io = sample.io;
            io.authorizationUs = 125'000;
            io.prefixUs = 255'000;
            io.prefixBytes = 256 * 1024;
            io.firstData.firstByte = 83'000;
            io.last = {1700, 18'000, 20'500, 61'000, 167'000};
            io.accepted = 8;
            io.failed = 1;
            io.reused = 7;
            io.connected = 2;
            io.misses = 7;
            io.missTime = 1'191'000;
            io.acceptTime = 1'350'000;
            io.lastStatus = 206;
            io.verifiedBytes = 4211000;
        }
        if (mode == "options") {
            view.modal = qdnx::Modal::VideoOptions;
            view.optionRow = 1;
            view.optionIndex = 2;
        }
        if (argc == 5) {
            const auto raw = read(argv[4]);
            frame.resize(static_cast<std::size_t>(qdnx::VideoWidth) * qdnx::VideoHeight);
            if (raw.size() != frame.size() * sizeof(frame[0])) return 7;
            std::memcpy(frame.data(), raw.data(), raw.size());
            view.video = {frame.data(), qdnx::VideoWidth, qdnx::VideoHeight, qdnx::VideoWidth};
            playback.hasFrame = true;
        }
    } else if (mode == "text") {
        std::string memo = "旅行摄影笔记\n\n本地离线预览：这是一份用于核对版式的 UTF-8 示例。\n\n";
        for (int i = 0; i < 24; ++i)
            memo += "第 " + std::to_string(i + 1) + " 条  ·  照片和文字可以直接在网盘内查看，不会保存到 SD 卡。\n";
        preview = std::move(qdnx::textPreview(memo, true).value);
        view.screen = qdnx::Screen::Preview;
        view.mediaKind = qdnx::PreviewKind::Text;
        view.mediaTitle = "旅行摄影笔记.txt";
        view.preview = &preview;
    } else {
        view.screen = qdnx::Screen::Files;
        view.depth = 2;
        view.folder = "旅行摄影";
        view.breadcrumb = "我的网盘  /  旅行摄影";
        example.entries = {{"f1", "京都", {}, true}, {"f2", "北陆列车", {}, true},
            {"g1", "山间薄雾 · 日出.jpg", 8129423, false}, {"g2", "旅途短片 01.mp4", 108827164, false},
            {"g3", "2019 – 2025 影像笔记.pdf", 2472725, false}, {"g4", "照片原片.zip", 60194267, false},
            {"g5", "沿途的声音.flac", 5091549, false}};
        example.total = example.entries.size();
        view.page = &example;
        view.cursor = 2;
        if (mode == "save") view.modal = qdnx::Modal::Save;
        else if (mode == "logout") view.modal = qdnx::Modal::Logout;
        else if (mode == "remember") view.modal = qdnx::Modal::Remember;
        else if (mode == "progress") {
            view.modal = qdnx::Modal::Downloading;
            view.working = true;
            view.total = *example.entries[2].size;
            view.done = 5'092'713;
        } else if (mode == "empty") {
            example.entries.clear();
            example.total = 0;
        } else if (mode == "scroll") {
            example.total = 118;
            example.number = 2;
            example.hasNext = true;
            for (int i = 0; i < 10; ++i)
                example.entries.push_back({"test" + std::to_string(i), "一段足够长的文件名，用于检查手柄选择和滚动时不会覆盖文件大小列或其他列.txt", 256, false});
            view.top = 5;
            view.cursor = 11;
        } else if (mode == "actions" || mode == "opening") {
            view.cursor = 3;
            view.modal = mode == "actions" ? qdnx::Modal::FileActions : qdnx::Modal::MediaOpening;
            view.working = mode == "opening";
        } else if (mode != "files") return 5;
    }
    const auto& pixels = renderer.draw(view);
    std::ofstream file(argv[2], std::ios::binary);
    file << "P6\n" << qdnx::Width << " " << qdnx::Height << "\n255\n";
    std::vector<char> bytes;
    bytes.reserve(pixels.size() * 3);
    for (const auto pixel : pixels) {
        for (int i = 0; i < 3; ++i) bytes.push_back(static_cast<char>((pixel >> (8 * i)) & 255));
    }
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return file ? 0 : 6;
}
