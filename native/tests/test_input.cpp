#include <cmath>
#include <cstdlib>
#include <iostream>

#include "qdnx_input.hpp"
#include "qdnx_layout.hpp"
#include "qdnx_session.hpp"

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

using namespace qdnx;
using C = TouchCommand;

Point middle(Box b) { return {b.middle(), b.y + b.h / 2}; }

int main() {
    using namespace layout;
    auto tap = [](const View& v, Box b) { return touchAction(v, middle(b), middle(b)); };
    View v;
    REQUIRE(tap(v, LoginPrimary).command == C::Confirm);
    REQUIRE(tap(v, LoginAlternate).command == C::None);
    v.vaultPresent = true;
    REQUIRE(tap(v, LoginAlternate).command == C::Secondary);
    v.modal = Modal::DiscardSaved;
    REQUIRE(tap(v, Confirm).command == C::Confirm);
    REQUIRE(tap(v, NeutralBack).command == C::Back);
    REQUIRE(tap(v, LoginPrimary).command == C::None);
    View automatic;
    automatic.automaticLogin = true;
    automatic.vaultPresent = true;
    automatic.working = true;
    REQUIRE(tap(automatic, LoginPrimary).command == C::None);
    automatic.working = false;
    automatic.ready = false;
    REQUIRE(tap(automatic, LoginPrimary).command == C::None);
    REQUIRE(tap(automatic, LoginAlternate).command == C::Secondary); // Can deliberately forget the session offline.
    automatic.screen = Screen::Profile;
    REQUIRE(tap(automatic, ProfileRemember).command == C::None);
    REQUIRE(tap(automatic, ProfileLogout).command == C::Logout);
    REQUIRE(tap(automatic, AppExit).command == C::Exit);
    v.modal = Modal::None;
    v.screen = Screen::Files;
    Page p;
    for (int i = 0; i < 13; ++i) p.entries.push_back({"demo", "截图测试", {}, true});
    v.page = &p;
    v.top = 2;
    const Point row{340, RowsY + RowHeight * 3 + 5};
    const auto file = touchAction(v, row, row);
    REQUIRE(file.command == C::FileRow && file.value == 5);
    const auto swipe = touchAction(v, {340, 454}, {341, 370});
    REQUIRE(swipe.command == C::Scroll && swipe.value == 2);
    REQUIRE(tap(v, ProfileTab).command == C::ProfileTab);
    REQUIRE(tap(v, ProfileLogout).command == C::FileRow); // Same position is a file, not logout.
    v.screen = Screen::Profile;
    REQUIRE(tap(v, FilesTab).command == C::FilesTab);
    REQUIRE(tap(v, ProfileRemember).command == C::Secondary);
    REQUIRE(tap(v, ProfileLogout).command == C::Logout);
    REQUIRE(tap(v, AppExit).command == C::Exit);
    TouchInput input;
    auto profile = middle(ProfileTab);
    REQUIRE(input.update(v, 1, profile).command == C::None);
    v.modal = Modal::Logout;
    REQUIRE(input.update(v, 0, {}).command == C::None);
    v.modal = Modal::None;
    REQUIRE(input.update(v, 2, profile).command == C::None);
    REQUIRE(input.update(v, 1, profile).command == C::None);
    REQUIRE(input.update(v, 0, {}).command == C::None);
    REQUIRE(input.update(v, 1, profile).command == C::None);
    REQUIRE(input.update(v, 0, {}).command == C::ProfileTab);
    REQUIRE(input.update(v, 1, profile).command == C::None);
    REQUIRE(input.interrupt(1).command == C::None); // Controller while a finger is on the tab.
    REQUIRE(input.update(v, 1, profile).command == C::None);
    REQUIRE(input.update(v, 0, {}).command == C::None); // The interrupted tap must not fire on release.
    REQUIRE(input.update(v, 1, profile).command == C::None);
    REQUIRE(input.update(v, 0, {}).command == C::ProfileTab);

    v.screen = Screen::Video;
    PlaybackStatus info;
    info.seekable = true;
    info.duration = 120.;
    v.playback = &info;
    REQUIRE(tap(v, VideoFull).command == C::Fullscreen);
    REQUIRE(tap(v, VideoSettings).command == C::VideoOptions);
    auto seek = touchAction(v, middle(SeekWindow), {SeekWindow.right() + 25, SeekWindow.y + 10});
    REQUIRE(seek.command == C::Seek && seek.fraction == 1.);
    v.fullscreen = true;
    v.controls = false;
    REQUIRE(tap(v, SeekFull).command == C::Controls);
    v.controls = true;
    seek = tap(v, SeekFull);
    REQUIRE(seek.command == C::Seek && std::abs(seek.fraction - .5) < .001);
    REQUIRE(tap(v, FullExit).command == C::Fullscreen);
    REQUIRE(tap(v, FullDiag).command == C::Diagnostics);
    const auto startSeek = middle(SeekFull);
    REQUIRE(input.update(v, 1, startSeek).command == C::Scrub);
    const auto dragging = input.update(v, 1, {SeekFull.right() - 1, startSeek.y});
    REQUIRE(dragging.command == C::Scrub && dragging.fraction > .99);
    REQUIRE(input.update(v, 0, {}).command == C::Seek);
    REQUIRE(input.update(v, 0, {}).command == C::None);
    REQUIRE(input.update(v, 1, startSeek).command == C::Scrub);
    REQUIRE(input.update(v, 2, startSeek).command == C::ScrubCancel);
    REQUIRE(input.update(v, 0, {}).command == C::None);
    REQUIRE(input.update(v, 1, startSeek).command == C::Scrub);
    REQUIRE(input.interrupt(0).command == C::ScrubCancel); // Gamepad and touch release on the same frame.
    REQUIRE(input.update(v, 0, {}).command == C::None);
    REQUIRE(input.update(v, 1, startSeek).command == C::Scrub);
    REQUIRE(input.update(v, 0, {}).command == C::Seek);
    v.modal = Modal::VideoOptions;
    auto option = tap(v, speedBox(4));
    REQUIRE(option.command == C::Speed && option.value == 4);
    REQUIRE(tap(v, qualityBox(2)).command == C::Quality);
    REQUIRE(tap(v, OptionsClose).command == C::Back);
    REQUIRE(tap(v, OptionsDiag).command == C::Diagnostics);
    REQUIRE(tap(v, SeekFull).command == C::None);
    v.modal = Modal::PlaybackDiag;
    REQUIRE(tap(v, DiagMode).command == C::Mode);
    REQUIRE(tap(v, DiagClose).command == C::Back);
    REQUIRE(tap(v, {SeekFull.x + 58, SeekFull.y + 6, 2, 2}).command == C::None);
#if defined(QDNX_COMBINED)
    REQUIRE(tap(v, DiagHardware).command == C::PlayerConfig);
    v.modal = Modal::PlayerConfig;
    for (int i = 0; i < 3; ++i) {
        const auto cell = tap(v, configBox(i));
        REQUIRE(cell.command == C::ConfigField && cell.value == i);
    }
    REQUIRE(tap(v, ConfigClose).command == C::Back);
#if defined(QDNX_WILI_SETTINGS)
    v.fullscreen = false;
    v.screen = Screen::Files;
    v.nativeBrowser = true;
    REQUIRE(tap(v, ConfigClose).command == C::Back); // The underlying home Exit button must not receive it.
    v.screen = Screen::Video;
    v.nativeBrowser = false;
    v.fullscreen = true;
    REQUIRE(tap(v, ConfigDiagnostics).command == C::Diagnostics);
    REQUIRE(tap(v, configTabBox(1)).command == C::ConfigTab && tap(v, configTabBox(1)).value == 1);
    v.settingsTab = SettingsTab::Interface;
    REQUIRE(tap(v, configBox(1)).command == C::ConfigField);
    REQUIRE(tap(v, configBox(2)).command == C::ConfigField && tap(v, configBox(2)).value == 2);
    static_assert(selectedTheme(ThemeChoice::System, ThemeMode::Dark) == ThemeMode::Dark);
    static_assert(selectedTheme(ThemeChoice::Light, ThemeMode::Dark) == ThemeMode::Light);
    static_assert(selectedTheme(ThemeChoice::Dark, ThemeMode::Light) == ThemeMode::Dark);
#endif
    REQUIRE(tap(v, FullPause).command == C::None);
    v.modal = Modal::VideoOptions;
    REQUIRE(tap(v, OptionsConfig).command == C::PlayerConfig);
    REQUIRE(tap(v, aspectBox(5)).command == C::Aspect);
    REQUIRE(tap(v, trackBox(1)).command == C::Track);
    REQUIRE(tap(v, decoderBox(1)).command == C::Decoder);
    v.modal = Modal::None;
    v.fullscreen = false;
    v.screen = Screen::Files;
    v.nativeBrowser = true;
    REQUIRE(tap(v, browser_layout::PlayerConfig).command == C::PlayerConfig);
    REQUIRE(tap(v, browser_layout::SortButton).command == C::SortMenu);
    REQUIRE(tap(v, browser_layout::HeaderTime).command == C::SortColumn &&
            tap(v, browser_layout::HeaderTime).value == static_cast<int>(SortField::UpdatedAt));
    REQUIRE(tap(v, browser_layout::HeaderName).command == C::SortColumn &&
            tap(v, browser_layout::HeaderName).value == static_cast<int>(SortField::Name));
    REQUIRE(tap(v, browser_layout::HeaderSize).command == C::SortColumn &&
            tap(v, browser_layout::HeaderSize).value == static_cast<int>(SortField::Size));
    REQUIRE(tap(v, browser_layout::HeaderType).command == C::SortColumn &&
            tap(v, browser_layout::HeaderType).value == static_cast<int>(SortField::Type));
    v.modal = Modal::Sort;
    REQUIRE(tap(v, sort_dialog_layout::row(2)).command == C::SortColumn &&
            tap(v, sort_dialog_layout::row(2)).value == 2);
    REQUIRE(tap(v, sort_dialog_layout::Flip).command == C::SortFlip);
    REQUIRE(tap(v, sort_dialog_layout::Apply).command == C::Confirm);
    REQUIRE(tap(v, sort_dialog_layout::Back).command == C::Back);
    v.modal = Modal::None;
    REQUIRE(tap(v, browser_layout::RecentTab).command == C::RecentTab);
    v.screen = Screen::Recent;
    RecentFeed feed;
    feed.videos.push_back({{"vid-1", "movie.mp4", 1024, false, {}, {}}, "0", "电影", "", 1200, 600, 0, false, true, false, false, false});
    feed.opened.push_back({"rec-1", {"doc-1", "notes.pdf", 512, false, {}, {}}, "0", "文档", "", "", 4, 0, 0, 3, 0, true, false, false});
    v.recent = &feed;
    REQUIRE(tap(v, recent_layout::videoCard(0)).command == C::RecentVideoCard &&
            tap(v, recent_layout::videoCard(0)).value == 0);
    REQUIRE(tap(v, recent_layout::openRow(0)).command == C::RecentOpenRow &&
            tap(v, recent_layout::openRow(0)).value == 0);
    REQUIRE(tap(v, recent_layout::ClearButton).command == C::RecentClear);
    v.recent = nullptr;
    v.screen = Screen::Files;
#if defined(QDNX_WILI_SETTINGS)
    REQUIRE(browser_layout::PlayerConfig.y > browser_layout::Diagnostics.bottom());
    REQUIRE(browser_layout::Diagnostics.y > browser_layout::ProfileTab.bottom());
    auto rail = browserStep(Screen::Files, BrowserFocus::FilesTab, BrowserKey::Down);
    REQUIRE(rail.focus == BrowserFocus::RecentTab && rail.handled);
    rail = browserStep(rail.screen, rail.focus, BrowserKey::Down);
    REQUIRE(rail.focus == BrowserFocus::ProfileTab && rail.handled);
    rail = browserStep(rail.screen, rail.focus, BrowserKey::Down);
    REQUIRE(rail.focus == BrowserFocus::Diagnostics && rail.handled);
    rail = browserStep(rail.screen, rail.focus, BrowserKey::Down);
    REQUIRE(rail.focus == BrowserFocus::Settings && rail.handled);
    REQUIRE(browserStep(rail.screen, rail.focus, BrowserKey::Confirm).action == C::PlayerConfig);
    REQUIRE(browserStep(rail.screen, rail.focus, BrowserKey::Right).focus == BrowserFocus::Content);
#endif
    v.nativeBrowser = false;
    v.screen = Screen::Video;
#endif

    v.fullscreen = false;
    v.modal = Modal::None;
    v.mediaKind = PreviewKind::Audio;
    info.audioOnly = true;
    REQUIRE(tap(v, VideoFull).command == C::Previous);
    REQUIRE(tap(v, VideoSettings).command == C::Next);
    REQUIRE(tap(v, VideoPause).command == C::Pause);
    REQUIRE(tap(v, SeekWindow).command == C::Seek);
    v.screen = Screen::Preview;
    v.mediaKind = PreviewKind::Text;
    PreviewData paged;
    v.preview = &paged;
    REQUIRE(tap(v, TextPrev).command == C::None && tap(v, TextNext).command == C::None);
    paged.next = TextLimit;
    v.textPrev = true;
    REQUIRE(tap(v, TextPrev).command == C::TextPrevious && tap(v, TextNext).command == C::TextNext);
    v.working = true;
    REQUIRE(tap(v, TextNext).command == C::None && tap(v, FooterBack).command == C::Back);

    std::string parsed;
    REQUIRE(sessionCookie("#HttpOnly_.quark.cn\tTRUE\t/\tFALSE\t0\tfixture\ttest-value", parsed));
    REQUIRE(parsed == "#HttpOnly_.quark.cn\tTRUE\t/\tTRUE\t0\tfixture\ttest-value");
    REQUIRE(!sessionCookie("quark.cn.example\tTRUE\t/\tTRUE\t0\tf\tx", parsed) && parsed.empty());
    REQUIRE(!sessionCookie("quark.cn/path\tFALSE\t/\tTRUE\t0\tf\tx", parsed));
    REQUIRE(!sessionCookie("quark.cn\tFALSE\t/\tTRUE\t0\tf\tx\ny", parsed));
    REQUIRE(!sessionCookie(".aliyuncs.com\tTRUE\t/\tTRUE\t0\tf\tx", parsed));
    const auto member = readMember(R"({"status":200,"code":0,"data":{"uid":"account9901","nickname":"示例","member_type":"VIP","use_capacity":"2048","total_capacity":4096}})");
    REQUIRE(member && member.value.accountTag == "•••• 9901" && member.value.used == 2048 &&
            member.value.capacity == 4096 && member.value.membership == "VIP");
    REQUIRE(readNickname(R"({"success":true,"data":{"nickname":"离线示例"}})") == "离线示例");
    REQUIRE(readMember(R"({"status":401,"code":401})").error.kind == Error::Expired);
    REQUIRE(routeAllows(Route::Drive, "https://drive.quark.cn/1/clouddrive/member?pr=ucpro"));
    REQUIRE(!routeAllows(Route::Drive, "https://drive.quark.cn/1/clouddrive/member/modify"));
    std::cout << "Touch targets, modality, multi-touch, profile parsing and private cookie scope checked\n";
}
