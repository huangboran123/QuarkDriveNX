#include <cmath>
#include <cstdio>

#include "qdnx_input.hpp"
#include "qdnx_layout.hpp"
#include "qdnx_netdiag.hpp"

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

using namespace qdnx;
using C = TouchCommand;

int main() {
    const netdiag::Sample speed{3'000'000, 1'500'000};
    CHECK(speed.megabytesPerSecond() == 2.);
    CHECK(*speed.megabytesPerSecond() * 8. == 16.);
    CHECK(!netdiag::Sample{}.megabytesPerSecond());
    const netdiag::Budget large{4 * netdiag::MaxBytes, 1'000'000};
    CHECK(large.target() == netdiag::MaxBytes && large.allowance(0, 1'000'000, 65536) == 65536);
    CHECK(large.allowance(netdiag::MaxBytes - 75, 8'999'999, 65536) == 75);
    CHECK(large.allowance(netdiag::MaxBytes, 8'999'999, 65536) == 0);
    CHECK(large.allowance(0, 9'000'000, 65536) == 0);
    const netdiag::Budget tiny{300, 1'000'000};
    CHECK(tiny.target() == 300 && tiny.allowance(298, 1'000'000, 100) == 2);

    PlaybackIo io;
    CHECK(!io.lastTransferMBps());
    io.readActive(true, 1'000'000);
    CHECK(!io.lastTransferMBps());
    io.receive(750'000, 1'050'000);
    io.receive(250'000, 1'400'000);
    io.readActive(false, 1'410'000);
    CHECK(io.snapshot(6'000'000).liveMBps == 0.); // Idle is not line speed.
    CHECK(io.lastTransferMBps() == 2.);
    io.readActive(true, 8'000'000);
    io.receive(500'000, 8'080'000);
    io.readActive(false, 8'090'000);
    CHECK(io.lastTransferMBps() == .25); // The prior sampling window is no longer counted.

    Page page;
    page.entries = {{"folder", "目录", std::nullopt, true}, {"tiny", "片段.mp4", 1u << 20, false},
                    {"big", "视频.mp4", 80u << 20, false}, {"empty", "空", 0, false}};
    CHECK(netdiag::sampleEntry(&page, 1) == &page.entries[1]);
    CHECK(netdiag::sampleEntry(&page, 0) == &page.entries[2]);
    CHECK(netdiag::sampleEntry(&page, 3) == &page.entries[2]);
    CHECK(!netdiag::sampleEntry(nullptr, 0));

    View view;
    view.screen = Screen::Files;
    view.nativeBrowser = true;
    view.page = &page;
    const auto point = [](Box b) { return Point{b.middle(), b.y + b.h / 2}; };
    const auto tap = [&](Box b) {
        const auto p = point(b);
        return touchAction(view, p, p);
    };
    CHECK(tap(browser_layout::Diagnostics).command == C::Diagnostics);
    CHECK(tap(browser_layout::PlayerConfig).command == C::PlayerConfig);
    CHECK(browserStep(Screen::Files, BrowserFocus::Diagnostics, BrowserKey::Confirm).action == C::Diagnostics);
    view.modal = Modal::PlayerConfig;
    CHECK(tap(layout::ConfigDiagnostics).command == C::Diagnostics);
    view.modal = Modal::NetworkDiag;
    CHECK(tap(layout::NetRun).command == C::Confirm && tap(layout::NetClose).command == C::Back);
    CHECK(tap(browser_layout::row(0)).command == C::None);
    const Point drag{layout::NetRun.x - 1, layout::NetRun.y + 10}, release{layout::NetRun.x + 5, layout::NetRun.y + 10};
    CHECK(touchAction(view, drag, release).command == C::None);
    view.working = true;
    CHECK(tap(layout::NetRun).command == C::None && tap(layout::NetClose).command == C::Back);
    view.cancelling = true;
    CHECK(tap(layout::NetClose).command == C::None);
    view.working = view.cancelling = false;
    page.entries.resize(1);
    CHECK(tap(layout::NetRun).command == C::None && tap(layout::NetClose).command == C::Back);
    return 0;
}
