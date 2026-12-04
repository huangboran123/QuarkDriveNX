#include "qdnx_brand.hpp"
#include "qdnx_file_appearance.hpp"
#include "qdnx_layout.hpp"
#include "qdnx_view.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace qdnx;

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

constexpr std::uint32_t rgba(std::uint32_t rgb) {
    return 0xff000000u | (rgb >> 16) | (rgb & 0x00ff00u) | ((rgb & 0xffu) << 16);
}

std::uint32_t at(const std::vector<std::uint32_t>& pixels, int x, int y) {
    return pixels.at(static_cast<std::size_t>(y) * Width + x);
}

void checkPlaybackNotice(Renderer& renderer) {
    PlaybackStatus status;
    REQUIRE(playbackNotice(status, false).text == "加载中");
    REQUIRE(!playbackNotice(status, false).showError);
    status.loaded = status.hasFrame = status.seekable = true;
    status.buffering = false;
    status.duration = 120;
    REQUIRE(playbackNotice(status, false).text.empty());
    status.seeking = true;
    REQUIRE(playbackNotice(status, false).text == "加载中");
    status.seeking = false;
    status.seekTarget = 0.;
    REQUIRE(playbackNotice(status, false).text == "加载中");
    status.error = {Error::Network};
    REQUIRE(playbackNotice(status, false).text == "播放中断" && playbackNotice(status, false).showError);
    REQUIRE(!playbackNotice(status, true).showError);
    status.error = {};
    status.seekTarget.reset();

    View v;
    v.screen = Screen::Video;
    v.playback = &status;
    constexpr int x = layout::VideoArea.middle();
    constexpr int y = layout::VideoArea.y + layout::VideoArea.h / 2;
    const auto& baseline = renderer.draw(v);
    const auto center = at(baseline, x, y), timeline = at(baseline, x, 596);
    status.seekTarget = 60;
    const auto& loading = renderer.draw(v);
    REQUIRE(at(loading, x, y) == rgba(0xffffff) && at(loading, x, y) != center);
    REQUIRE(at(loading, x, 596) == timeline); // No text badge after a committed jump.
    status.seekTarget.reset();
    v.scrubFraction = .5;
    const auto& dragging = renderer.draw(v);
    REQUIRE(at(dragging, x, y) == center);
    REQUIRE(at(dragging, x, 596) != timeline); // Drag-only timestamp.
}

int main() {
    using M = ThemeMode;
    static_assert(resolveTheme(M::Light, M::Dark) == M::Dark);
    static_assert(resolveTheme(M::Dark, std::nullopt) == M::Dark);
    static_assert(resolveTheme(M::Dark, M::Light) == M::Light);
    static_assert(std::size(QuarkMark) == 9);
    REQUIRE(fileAppearance({"fixture", "文件夹", {}, true}).drawing == FileArt::Folder);
    REQUIRE(fileAppearance({"fixture", "影片.MKV", {}, false}).color == 0x6352be);
    REQUIRE(fileAppearance({"fixture", "照片.PNG", {}, false}).drawing == FileArt::Picture);
    REQUIRE(std::string_view(fileAppearance({"fixture", "说明.PDF", {}, false}).stamp) == "PDF");

    Renderer renderer;
    View v;
    v.screen = Screen::Scan;
    v.working = true;
    REQUIRE(v.qr.make("https://example.invalid/theme-fixture"));
    const auto light = renderer.draw(v, M::Light);
    const auto dark = renderer.draw(v, M::Dark);
    REQUIRE(at(light, 12, 500) != at(dark, 12, 500));
    REQUIRE(at(light, 1268, 711) == rgba(themeColors(M::Light).surface));
    REQUIRE(at(dark, 1268, 711) == rgba(themeColors(M::Dark).surface));
    int brandCore = 0;
    for (int y = 27; y < 60; ++y)
        for (int x = 91; x < 132; ++x)
            brandCore += at(dark, x, y) == rgba(QuarkBlue) && at(light, x, y) == rgba(QuarkBlue);
    // Anti-aliased edge pixels can differ on the two backgrounds; the brand stroke core cannot.
    REQUIRE(brandCore > 10);

    const int modules = qrcodegen_getSize(v.qr.data.data());
    REQUIRE(modules > 0);
    constexpr int qrWidth = 324, qrY = 199;
    const auto span = (modules + 8) * (qrWidth / (modules + 8));
    const auto startX = layout::Login.middle() - span / 2;
    const auto startY = qrY + (qrWidth - span) / 2;
    REQUIRE(at(dark, startX, startY) == rgba(0xffffff));
    for (int y = startY; y < startY + span; ++y)
        for (int x = startX; x < startX + span; ++x)
            REQUIRE(at(dark, x, y) == at(light, x, y)); // Preserve black modules and four-module quiet zone.
    REQUIRE(renderer.draw(v, M::Light) == light); // Switching back invalidates cached backgrounds too.

    PreviewData data;
    data.kind = PreviewKind::Image;
    data.image.width = data.image.originalWidth = 2;
    data.image.height = data.image.originalHeight = 2;
    data.image.rgba = {rgba(0xf12250), rgba(0x23cb53), rgba(0x032567), rgba(0xffffff)};
    v.screen = Screen::Preview;
    v.working = false;
    v.mediaKind = PreviewKind::Image;
    v.preview = &data;
    const auto imageLight = renderer.draw(v, M::Light);
    const auto imageDark = renderer.draw(v, M::Dark);
    REQUIRE(at(imageLight, 66, 480) != at(imageDark, 66, 480));
    REQUIRE(at(imageLight, 639, 350) == data.image.rgba[0]);
    REQUIRE(at(imageDark, 639, 350) == data.image.rgba[0]);
    checkPlaybackNotice(renderer);
}
