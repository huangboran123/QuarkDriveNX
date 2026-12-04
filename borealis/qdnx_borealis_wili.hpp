#pragma once

#if defined(QDNX_WILI_OSD)
#include <array>
#include <borealis/extern/nanovg/nanovg.h>

#include "qdnx_view.hpp"
#include "qdnx_wili_anim.hpp"

namespace qdnx::wiliui {

class Overlay {
public:
    void draw(NVGcontext* vg, const View& view, ThemeMode theme, std::uint64_t timeMs);
    void release(NVGcontext* vg);
    void resetAnimations();

private:
    void icon(NVGcontext* vg, int id, float x, float y, float size, float alpha = 1.f);
    std::array<int, 11> images_{};

    // Frame-rate-independent 60 FPS animation state (wiliwili / Borealis feel).
    wili_anim::FrameClock clock_{};
    float headerAnim_ = 1.f;
    float footerAnim_ = 1.f;
    float lockAnim_ = 0.f;
    float loadingAnim_ = 0.f;
    float settingsAnim_ = 0.f;
    float settingsRowY_ = -1.f;
    float dropdownAnim_ = 0.f;
    float dropdownRowY_ = -1.f;
    Modal lastDropdown_ = Modal::None;
    float volumeAnim_ = 0.f;
    float volumeDisplay_ = 100.f;
    float diagAnim_ = 0.f;
    float seekScale_ = 1.f;
    float fallbackAnim_ = 0.f;
    float focusX_ = 0.f, focusY_ = 0.f, focusW_ = 0.f, focusH_ = 0.f, focusR_ = 0.f;
    bool focusInit_ = false;
    std::uint64_t cachedSpeed_ = 0;
    std::string cachedLoadingPrefix_{"加载中"};
};

} // namespace qdnx::wiliui
#endif
