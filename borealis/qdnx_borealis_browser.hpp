#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <borealis/core/box.hpp>

#include "qdnx_view.hpp"
#include "qdnx_wili_anim.hpp"

namespace qdnx {

inline bool showsNativeBrowser(const View& v) {
    return v.nativeBrowser && (v.screen == Screen::Files || v.screen == Screen::Recent || v.screen == Screen::Profile);
}

class BrowserView final : public brls::Box {
public:
    explicit BrowserView(ThemeMode theme);
    ~BrowserView() override;
    void setTheme(ThemeMode theme);
    void bind(const qdnx::View& v);
    void draw(NVGcontext*, float, float, float, float, brls::Style, brls::FrameContext*) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class BrowserDialog {
public:
    void draw(NVGcontext* vg, const View& v, ThemeMode theme, std::uint64_t timeMs = 0);
    void scroll(Modal modal, int lines);
    void reset();

private:
    Modal modal_ = Modal::None;
    Modal animModal_ = Modal::None;
    std::string name_;
    std::vector<std::string> rows_;
    int firstRow_ = 0;
    int font_ = -1;
    float window_ = 0;
    wili_anim::FrameClock clock_{};
    float openAnim_ = 0.f;
    float meterRatio_ = 0.f;
};

}
