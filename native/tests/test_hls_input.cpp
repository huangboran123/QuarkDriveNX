#include "memory_origin.hpp"
#include "qdnx_input.hpp"
#include "qdnx_layout.hpp"

using namespace qdnx;

int main() {
    using namespace layout;
    View view;
    view.screen = Screen::Video;
    view.modal = Modal::VideoOptions;
    const auto tap = [&](const Box& b) {
        const Point p{b.middle(), b.y + b.h / 2};
        return touchAction(view, p, p);
    };
    REQUIRE(tap(qualityBox(0)).command == TouchCommand::Quality);
    REQUIRE(tap(qualityBox(0)).value == 0);
    REQUIRE(tap(qualityBox(1)).command == TouchCommand::None);
    REQUIRE(tap(qualityBox(2)).command == TouchCommand::None);
    view.cloudQualities.add({HlsGrade::Super, 1440, 810});
    view.cloudQualities.add({HlsGrade::High, 960, 540});
    REQUIRE(tap(qualityBox(1)).command == TouchCommand::Quality && tap(qualityBox(1)).value == 1);
    REQUIRE(tap(qualityBox(2)).command == TouchCommand::Quality && tap(qualityBox(2)).value == 2);
    view.cloudQualities.remove(HlsGrade::High);
    REQUIRE(view.cloudQualities.at(tap(qualityBox(1)).value).grade == HlsGrade::Super);
    REQUIRE(tap(qualityBox(2)).command == TouchCommand::None);
    REQUIRE(!hlsFullLength(3600., 1'800'000'000));
    REQUIRE(hlsFullLength(3600., 3'599'050'000));
    view.cloudSwitching = true;
    view.working = true;
    REQUIRE(tap(qualityBox(0)).command == TouchCommand::None);
    REQUIRE(tap(QualityWaitCancel).command == TouchCommand::Back);
    view.cancelling = true;
    REQUIRE(tap(QualityWaitCancel).command == TouchCommand::None);
    view.modal = Modal::PlaybackDiag;
    REQUIRE(tap(QualityWaitCancel).command == TouchCommand::None);
    REQUIRE(tap(DiagClose).command == TouchCommand::Back);
    REQUIRE(tap(DiagMode).command == TouchCommand::None);
#if defined(QDNX_PIPELINE_DIAG)
    view.working = view.cancelling = view.cloudSwitching = false;
    REQUIRE(tap(DiagMode).command == TouchCommand::Mode);
    REQUIRE(view.nextMode == PlaybackMode::Wiliwili);
#endif
}
