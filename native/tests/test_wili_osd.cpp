#include <cmath>
#include <cstdio>
#include <limits>

#include "qdnx_wili_osd.hpp"

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

using namespace qdnx;
using namespace qdnx::wiliui;
using C = TouchCommand;

int main() {
    View v;
    v.screen = Screen::Files;
    v.mediaKind = PreviewKind::Video;
    v.mediaTitle = "视频.mp4";
    v.cursor = 3;
    v.wili.volume = 35;
    const auto point = [](Box b) { return Point{b.middle(), b.y + b.h / 2}; };
    const auto tap = [&](Box b) {
        const auto p = point(b);
        return touchAction(v, p, p);
    };
    enter(v);
    v.working = true;
    CHECK(v.screen == Screen::Video && v.fullscreen && v.modal == Modal::MediaOpening);
    CHECK(v.wili.volume == 35 && PlaybackSpeeds[v.speedChoice] == 1.);
    CHECK(v.cursor == 3 && v.mediaTitle == "视频.mp4");
    CHECK(busy(v) && tap(controlBox(Control::Back)).command == C::Back);
    CHECK(tap(controlBox(Control::Play)).command == C::None);
    CHECK(tap(controlBox(Control::Quality)).command == C::None); // No leakage to the global +/quit area.
    v.modal = Modal::PlaybackDiag;
    CHECK(tap(ProfileClose).command == C::Back);
    CHECK(tap(controlBox(Control::Back)).command == C::None);
    returnToFiles(v);
    CHECK(v.screen == Screen::Files && v.modal == Modal::None && !v.fullscreen && !v.playback && v.cursor == 3);
    v.working = false;

    enter(v);
    const auto video = v.fullscreen;
    PlaybackStatus p;
    p.hasFrame = p.loaded = p.seekable = true;
    p.duration = 100.;
    v.modal = Modal::None;
    v.playback = &p;
    CHECK(video && v.fullscreen);
    CHECK(!shouldAutoHide(v, 4999, AutoHideMs) && shouldAutoHide(v, 5000, AutoHideMs));
    p.paused = true;
    CHECK(!shouldAutoHide(v, 6000, AutoHideMs));
    p.paused = false;
    v.keepVideoControls = true;
    CHECK(!shouldAutoHide(v, 6000, AutoHideMs));
    v.keepVideoControls = false;
    CHECK(tap(controlBox(Control::Play)).command == C::WiliControl);
    CHECK(tap(controlBox(Control::Settings)).value == int(Control::Settings));
    v.controls = false;
    CHECK(tap(controlBox(Control::Settings)).command == C::Controls);
    CHECK(tap(controlBox(Control::Fullscreen)).command == C::Controls);
    v.wili.locked = true;
    CHECK(tap(controlBox(Control::Play)).command == C::None);
    CHECK(tap(controlBox(Control::Lock)).value == int(Control::Lock));
    v.wili.locked = false;
    v.controls = true;

    TouchInput input;
    CHECK(input.update(v, 1, {SeekRail.x, 631}).command == C::Scrub);
    const auto drag = input.update(v, 1, {SeekRail.middle(), 631});
    CHECK(drag.command == C::Scrub && drag.fraction == .5);
    v.scrubFraction = drag.fraction;
    CHECK(!shouldAutoHide(v, 7000, AutoHideMs));
    CHECK(input.update(v, 0, {}).command == C::Seek);
    CHECK(input.update(v, 0, {}).command == C::None);
    v.scrubFraction.reset();
    CHECK(input.update(v, 1, {SeekRail.right(), 631}).command == C::Scrub);
    v.modal = Modal::WiliSettings;
    CHECK(input.update(v, 0, {}).command == C::ScrubCancel);
    CHECK(tap(settingRow(Cache)).value == Cache);
    CHECK(tap(Close).command == C::Back);
    CHECK(tap(controlBox(Control::Play)).command == C::Back);
    CHECK(progress(std::numeric_limits<double>::quiet_NaN(), 100.) == 0.);

    v.modal = Modal::WiliSpeed;
    focusRow(v, selected(v));
    CHECK(itemCount(v) == 10 && selected(v) == DefaultSpeedChoice && firstVisibleItem(v) == 1);
    CHECK(tap(dropdownRow(v, 5)).command == C::WiliItem && tap(dropdownRow(v, 5)).value == DefaultSpeedChoice);
    CHECK(tap(dropdownClose(v)).command == C::Back);
    CHECK(dropdownRow(v, DropdownMaxRows - 1).bottom() < Height);
    const Point a{350, 575}, b{350, 420};
    CHECK(touchAction(v, a, b).command == C::WiliScroll && touchAction(v, a, b).value == 2);
    focusRow(v, 200);
    CHECK(v.wili.row == 9 && firstVisibleItem(v) == 4);

    v.modal = Modal::WiliQuality;
    CHECK(itemCount(v) == 1);
    CHECK(tap(QualityRetry).command == C::None);
    v.cloudCanRetry = true;
    CHECK(tap(QualityRetry).command == C::WiliRetryQuality);
    v.cloudChecking = true;
    CHECK(tap(QualityRetry).command == C::None);
    v.cloudChecking = false;
    CHECK(tap(dropdownRow(v, 0)).value == 0);
    CHECK(tap(dropdownRow(v, 1)).command != C::WiliItem);
    v.cloudQualities.add({HlsGrade::Super, 1440, 810});
    v.cloudSource = v.cloudQualities.at(1);
    CHECK(itemCount(v) == 2 && selected(v) == 1 && hlsLabel(v.cloudQualities.at(1)) == "810P");
    v.cloudSwitching = true;
    CHECK(tap(dropdownRow(v, 1)).command == C::None);
    CHECK(tap(controlBox(Control::Back)).command == C::Back);
    v.cloudSwitching = false;
    v.modal = Modal::WiliVolume;
    CHECK(tap(VolumeRail).command == C::WiliVolume && tap(VolumeRail).value == 50);
    v.modal = Modal::WiliSubtitle;
    CHECK(itemCount(v) == 1 && selected(v) == 0);
    p.subtitleTracks[0].id = p.subtitleId = 4;
    p.subtitleCount = 1;
    CHECK(itemCount(v) == 2 && selected(v) == 1);
    return 0;
}
