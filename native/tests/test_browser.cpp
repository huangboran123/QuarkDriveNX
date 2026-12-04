#include "qdnx_input.hpp"
#include "qdnx_ellipsize.hpp"
#include "qdnx_layout.hpp"

#include <cstdlib>
#include <iostream>

using namespace qdnx;
using C = TouchCommand;
namespace b = browser_layout;
namespace n = name_dialog_layout;

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

Point center(Box r) { return {r.middle(), r.y + r.h / 2}; }
TouchAction tap(const View& v, Box r) { return touchAction(v, center(r), center(r)); }

float labelWidth(std::string_view text) {
    float width = 0;
    while (!text.empty()) {
        const auto r = cloud::utf8(text);
        if (r.value == 0x2026) width += 12;
        else if (r.value == 0x200d) {}
        else if (r.value == 'W') width += 16;
        else if (r.value == 'i') width += 5;
        else width += r.value < 128 ? 9 : 20;
        text.remove_prefix(r.length);
    }
    return width;
}

int main() {
    static_assert(b::Sidebar.right() < b::ContentX && b::ContentRight < Width);
    static_assert(b::rows(Visible).bottom() < b::Previous.y && b::Previous.bottom() < b::FooterY);
    static_assert(b::FooterA.right() < b::FooterB.x && b::FooterB.right() < b::FooterX.x &&
                  b::FooterX.right() < b::AppExit.x && b::AppExit.bottom() <= Height);
    static_assert(b::NameColumn.right() + 10 <= b::SizeColumn.x &&
                  b::SizeColumn.right() + 16 <= b::TypeColumn.x &&
                  b::TypeColumn.right() + 10 <= b::TimeColumn.x &&
                  b::TimeColumn.right() <= b::row(0).w);
    static_assert(b::FilesTab.bottom() < b::RecentTab.y &&
                  b::RecentTab.bottom() < b::ProfileTab.y &&
                  b::ProfileTab.bottom() < b::Diagnostics.y);
    static_assert(recent_layout::videoCard(3).right() <= b::ContentRight &&
                  recent_layout::VideoStrip.bottom() < recent_layout::OpenPanel.y &&
                  recent_layout::OpenPanel.bottom() < b::FooterY);

    static_assert(n::Name.x >= n::NamePanel.x && n::Name.right() < n::NamePanel.right() &&
                  n::Name.y >= n::NamePanel.y && n::Name.bottom() < n::NamePanel.bottom());
    static_assert(n::NamePanel.bottom() < n::Detail.y && n::Detail.bottom() < n::Play.y &&
                  n::ScrollHint.bottom() < n::Save.y && n::Save.bottom() < n::Panel.bottom() &&
                  n::Back.right() < n::Download.x && n::Download.right() < n::Play.x);

    REQUIRE(ellipsizeLine("图.png", 100, labelWidth) == "图.png");
    REQUIRE(ellipsizeLine("iiii", 20, labelWidth) == "iiii");
    REQUIRE(ellipsizeLine("WWWW", 47, labelWidth) == "WW…");
    REQUIRE(ellipsizeLine("摄影笔记2026.txt", 64, labelWidth) == "摄影…");
    REQUIRE(ellipsizeLine("同行\n下一行", 200, labelWidth) == "同行 下一行");
    REQUIRE(ellipsizeLine("a👩‍💻文件", 45, labelWidth) == "a…");
    REQUIRE(ellipsizeLine("A🇨🇳合集", 45, labelWidth) == "A…");
    REQUIRE(ellipsizeLine("长文件名", 12, labelWidth) == "…");
    REQUIRE(ellipsizeLine("长文件名", 8, labelWidth).empty());
    const std::string longName = std::string(240, 'W') + "混排.MKV";
    const auto shown = ellipsizeLine(longName, b::NameColumn.w - 4, labelWidth);
    REQUIRE(shown.substr(shown.size() - std::string_view("…").size()) == "…");
    REQUIRE(labelWidth(shown) <= b::NameColumn.w - 4);
    REQUIRE(previewKind({"fixture", longName, {}, false}) == PreviewKind::Video);
    REQUIRE(wrapLabel("图.png", 100, labelWidth) == std::vector<std::string>{"图.png"});
    REQUIRE(wrapLabel("", 100, labelWidth).empty());
    const auto emojiRows = wrapLabel("A👩‍💻B", 40, labelWidth);
    REQUIRE((emojiRows == std::vector<std::string>{"A", "👩‍💻", "B"}));
    const auto flags = wrapLabel("A🇨🇳B", 40, labelWidth);
    REQUIRE((flags == std::vector<std::string>{"A", "🇨🇳", "B"}));
    const auto oversizedCluster = wrapLabel("👩‍💻", 20, labelWidth);
    REQUIRE(oversizedCluster.size() == 2 && oversizedCluster[0] + oversizedCluster[1] == "👩‍💻");
    // Service accepts up to 1024 bytes. Verify the longest unbroken name fits row by row,
    // is readable through the last scroll position, and keeps its suffix and spaces.
    const std::string maxName = std::string(987, 'W') + "  文件名 👩‍💻 2026.MKV";
    const auto rows = wrapLabel(maxName, n::Name.w - 4, labelWidth);
    std::string joined;
    for (const auto& row : rows) {
        REQUIRE(!row.empty() && labelWidth(row) <= n::Name.w - 4);
        joined += row;
    }
    REQUIRE(rows.size() > n::VisibleLines && joined == maxName);
    const auto total = static_cast<int>(rows.size());
    REQUIRE(n::scrollTop(0, total, -3) == 0);
    REQUIRE(n::scrollTop(0, total, 1) == 1);
    REQUIRE(n::scrollTop(0, total, total) + n::VisibleLines == total);
    REQUIRE(n::scrollTop(n::lastTop(total), total, -1) + 1 == n::lastTop(total));
    REQUIRE(n::scrollTop(0, 2, 1) == 0);

    Page listing;
    for (int n = 0; n < 12; ++n) listing.entries.push_back({"demo", "文件", 1024, false});
    View v;
    v.nativeBrowser = true;
    v.screen = Screen::Files;
    v.page = &listing;
    v.top = 3;
    v.cursor = 4;
    v.depth = 1;
    REQUIRE(tap(v, b::FilesTab).command == C::FilesTab);
    REQUIRE(tap(v, b::ProfileTab).command == C::ProfileTab);
    REQUIRE(tap(v, b::Diagnostics).command == C::Diagnostics);
    REQUIRE(tap(v, b::Refresh).command == C::Secondary);
    REQUIRE(tap(v, b::FooterX).command == C::Secondary);
    REQUIRE(tap(v, b::FooterA).command == C::Confirm);
    REQUIRE(tap(v, b::FooterB).command == C::None);
    REQUIRE(tap(v, b::DirectoryUp).command == C::None);
    v.depth = 2;
    REQUIRE(tap(v, b::FooterB).command == C::Back);
    REQUIRE(tap(v, b::DirectoryUp).command == C::ParentFolder);
    REQUIRE(tap(v, b::AppExit).command == C::Exit);
    REQUIRE(tap(v, layout::RailLogout).command == C::Diagnostics); // The old rail logout area is now diagnostics.
    REQUIRE(tap(v, b::Previous).command == C::None);
    REQUIRE(tap(v, b::Next).command == C::None);
    listing.number = 2;
    listing.hasNext = true;
    REQUIRE(tap(v, b::Previous).command == C::Previous);
    REQUIRE(tap(v, b::Next).command == C::Next);
    const auto file = tap(v, b::row(2));
    REQUIRE(file.command == C::FileRow && file.value == 5);
    const auto swipe = touchAction(v, {355, 400}, {355, 330});
    REQUIRE(swipe.command == C::Scroll && swipe.value == 2);
    REQUIRE(tap(v, {b::ContentX + 2, b::rows(Visible).bottom(), 8, 1}).command == C::None);

    v.modal = Modal::FileActions;
    REQUIRE(tap(v, b::ProfileTab).command == C::None);
    REQUIRE(tap(v, n::Play).command == C::Confirm);
    REQUIRE(tap(v, n::Download).command == C::Secondary);
    REQUIRE(tap(v, n::Back).command == C::Back);
    REQUIRE(tap(v, layout::ActionPlay).command == C::None);
    REQUIRE(tap(v, n::Name).command == C::None);
    const Point nameBottom{n::Name.middle(), n::Name.bottom() - 4}, nameTop{n::Name.middle(), n::Name.y + 8};
    const auto scrollNext = touchAction(v, nameBottom, nameTop);
    REQUIRE(scrollNext.command == C::FileNameScroll && scrollNext.value > 0);
    const auto scrollPrev = touchAction(v, nameTop, nameBottom);
    REQUIRE(scrollPrev.command == C::FileNameScroll && scrollPrev.value == -scrollNext.value);
    REQUIRE(touchAction(v, {n::Play.middle(), n::NamePanel.bottom() - 1}, center(n::Play)).command == C::FileNameScroll);
    REQUIRE(touchAction(v, {n::Play.middle(), n::Play.y - 1}, center(n::Play)).command == C::None);
    REQUIRE(touchAction(v, center(n::Play), {n::Play.middle(), n::Play.y - 1}).command == C::None);
    REQUIRE(touchAction(v, center(n::Play), nameBottom).command == C::None);
    const auto longSwipe = touchAction(v, nameBottom, {nameBottom.x, 25});
    REQUIRE(longSwipe.command == C::FileNameScroll && longSwipe.value == n::VisibleLines - 1);
    v.modal = Modal::Save;
    REQUIRE(tap(v, n::Save).command == C::Confirm);
    REQUIRE(tap(v, n::Back).command == C::Back);
    REQUIRE(touchAction(v, nameBottom, nameTop).command == C::FileNameScroll);
    v.nativeBrowser = false;
    REQUIRE(tap(v, layout::Confirm).command == C::Confirm);
    REQUIRE(touchAction(v, nameBottom, nameTop).command == C::None);
    v.modal = Modal::FileActions;
    REQUIRE(tap(v, layout::ActionPlay).command == C::Confirm);
    REQUIRE(tap(v, layout::ActionDownload).command == C::Secondary);
    v.nativeBrowser = true;
    v.modal = Modal::Downloading;
    v.working = true;
    REQUIRE(tap(v, layout::Confirm).command == C::Back);
    REQUIRE(tap(v, b::FooterB).command == C::Back);
    REQUIRE(tap(v, b::FooterA).command == C::None);
    REQUIRE(tap(v, b::row(0)).command == C::None);
    v.working = false;
    v.modal = Modal::None;

    v.top = listing.entries.size();
    REQUIRE(tap(v, b::row(0)).command == C::None);
    v.screen = Screen::Profile;
    REQUIRE(tap(v, b::Refresh).command == C::RefreshProfile);
    REQUIRE(tap(v, b::ProfileLogout).command == C::Logout);
    REQUIRE(tap(v, b::FooterB).command == C::Back);
    REQUIRE(tap(v, b::FooterX).command == C::None);
    REQUIRE(tap(v, b::Diagnostics).command == C::Diagnostics);

    using K = BrowserKey;
    using F = BrowserFocus;
    const auto rail = browserStep(Screen::Files, F::Content, K::Left);
    REQUIRE(rail.handled && rail.focus == F::FilesTab && rail.screen == Screen::Files);
    const auto down = browserStep(rail.screen, rail.focus, K::Down);
    REQUIRE(down.handled && down.focus == F::RecentTab && down.screen == Screen::Files);
    const auto recentStep = browserStep(down.screen, down.focus, K::Confirm);
    REQUIRE(recentStep.handled && recentStep.focus == F::Content && recentStep.screen == Screen::Recent);
    const auto downProfile = browserStep(down.screen, down.focus, K::Down);
    REQUIRE(downProfile.handled && downProfile.focus == F::ProfileTab && downProfile.screen == Screen::Files);
    const auto profile = browserStep(downProfile.screen, downProfile.focus, K::Confirm);
    REQUIRE(profile.handled && profile.focus == F::Content && profile.screen == Screen::Profile);
    const auto right = browserStep(Screen::Profile, F::ProfileTab, K::Right);
    REQUIRE(right.handled && right.focus == F::Content && right.screen == Screen::Profile);
    REQUIRE(browserStep(Screen::Files, F::ProfileTab, K::Back).focus == F::Content);
    REQUIRE(!browserStep(Screen::Files, F::Content, K::Down).handled);
    REQUIRE(!browserStep(Screen::Video, F::Content, K::Left).handled);
}
