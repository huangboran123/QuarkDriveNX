#include "qdnx_input.hpp"

#include <algorithm>
#include <cstdlib>

#include "qdnx_layout.hpp"
#include "qdnx_wili_osd.hpp"

namespace qdnx {
namespace {

using C = TouchCommand;
using namespace layout;

bool within(Box box, Point p) { return box.contains(p.x, p.y); }

bool seekGesture(const View& v, Point first) {
#if defined(QDNX_WILI_OSD)
    return v.screen == Screen::Video && v.modal == Modal::None &&
        !v.wili.controllerScrub && wiliui::enabled(v, wiliui::Control::Seek) &&
        within(wiliui::controlBox(wiliui::Control::Seek), first);
#else
#if defined(QDNX_CLOUD_QUALITY_UI)
    if (v.cloudSwitching) return false;
#endif
    return v.screen == Screen::Video && v.modal == Modal::None && !v.working && !v.cancelling &&
        (!v.fullscreen || v.controls) && within(v.fullscreen ? SeekFull : SeekWindow, first) && v.playback &&
        v.playback->seekable && !v.playback->ended && !v.playback->error && v.playback->duration > 0.;
#endif
}

double seekFraction(const View& v, Point p) {
#if defined(QDNX_WILI_OSD)
    (void)v;
    return wiliui::fraction(wiliui::SeekRail, p.x);
#else
    const auto track = v.fullscreen ? SeekFull : SeekWindow;
    return std::clamp((p.x - track.x) / static_cast<double>(track.w), 0., 1.);
#endif
}

#if defined(QDNX_WILI_OSD)
TouchAction wiliTouch(const View& v, Point first, Point last, bool tap) {
    using namespace wiliui;
    const auto press = [&](Box b) { return tap && within(b, first) && within(b, last); };
    if (v.modal == Modal::PlaybackDiag)
        return press(ProfileClose) ? TouchAction{C::Back} : TouchAction{};
    if (busy(v) || v.modal == Modal::MediaOpening)
        return press(controlBox(Control::Back)) && !v.cancelling ? TouchAction{C::Back} : TouchAction{};
    if (v.modal == Modal::WiliSettings) {
        if (press(Close) || (tap && first.x < RightSheet.x && last.x < RightSheet.x)) return {C::Back};
        for (int i = 0; i < SettingsCount; ++i) if (press(settingRow(i))) return {C::WiliItem, i};
        return {};
    }
    if (dropdown(v.modal)) {
        const int top = dropdownTop(v);
        if (press(dropdownClose(v)) || (tap && first.y < top && last.y < top)) return {C::Back};
#if defined(QDNX_CLOUD_QUALITY_UI)
        if (canRetryQuality(v) && press(QualityRetry)) return {C::WiliRetryQuality};
#endif
        const int dy = last.y - first.y;
        if (!tap && first.y >= top + 100 && std::abs(dy) > std::abs(last.x - first.x))
            return {C::WiliScroll, (dy < 0 ? 1 : -1) * std::max(1, std::abs(dy) / DropdownRowH)};
        const int start = firstVisibleItem(v);
        for (int i = 0; i < DropdownMaxRows && start + i < itemCount(v); ++i)
            if (press(dropdownRow(v, i))) return {C::WiliItem, start + i};
        return {};
    }
    if (v.modal == Modal::WiliVolume) {
        if (within(VolumePanel, first) && std::abs(last.y - first.y) < VolumePanel.h)
            return {C::WiliVolume, static_cast<int>(std::lround(fraction(VolumeRail, last.x) * 100.))};
        return tap ? TouchAction{C::Back} : TouchAction{};
    }
    if (v.modal != Modal::None) return {};
    if (seekGesture(v, first) && std::abs(last.y - first.y) < 78) return {C::Seek, 0, seekFraction(v, last)};
    if (!tap) return {};
    for (int index = 0; index < static_cast<int>(Control::Count); ++index) {
        const auto c = static_cast<Control>(index);
        if (c != Control::Seek && enabled(v, c) && press(controlBox(c))) return {C::WiliControl, index};
    }
    return v.wili.locked ? TouchAction{} : TouchAction{C::Controls};
}
#endif

}

TouchAction touchAction(const View& v, Point first, Point last) {
    const int dx = last.x - first.x, dy = last.y - first.y;
    const auto in = [&](Box box) { return within(box, last); };
    const bool tap = std::abs(dx) < 27 && std::abs(dy) < 27;
#if defined(QDNX_WILI_OSD)
    if (v.screen == Screen::Video) return wiliTouch(v, first, last, tap);
#endif
    if (v.modal == Modal::ExitConfirm) {
        if (!tap) return {};
        const auto press = [&](Box box) { return within(box, first) && in(box); };
        if (press(NeutralBack)) return {C::Back};
        if (press(Confirm)) return {C::Confirm};
        return {};
    }
    if (v.modal == Modal::Sort) {
        if (!tap) return {};
        namespace sd = sort_dialog_layout;
        const auto press = [&](Box box) { return within(box, first) && in(box); };
        if (!within(sd::Panel, first) && !in(sd::Panel)) return {C::Back};
        if (press(sd::Back)) return {C::Back};
        if (press(sd::Flip)) return {C::SortFlip};
        if (press(sd::Apply)) return {C::Confirm};
        for (int i = 0; i < sd::Count; ++i) {
            if (press(sd::row(i))) return {C::SortColumn, i};
        }
        return {};
    }
    namespace b = browser_layout;
    const bool browser = v.nativeBrowser && (v.screen == Screen::Files || v.screen == Screen::Recent || v.screen == Screen::Profile);
#if defined(QDNX_SPEED_DIAG)
    if (v.modal == Modal::NetworkDiag) {
        const auto press = [&](Box box) { return tap && within(box, first) && in(box); };
        if (!v.cancelling && press(NetClose)) return {C::Back};
        if (!v.working && press(NetRun) && diagnosticFile(v.page, v.cursor)) return {C::Confirm};
        return {};
    }
#endif
#if defined(QDNX_CLOUD_QUALITY_UI)
    if (v.working && v.modal == Modal::PlaybackDiag)
        return tap && in(DiagClose) ? TouchAction{C::Back} : TouchAction{};
    if (v.cloudSwitching) return tap && !v.cancelling && in(QualityWaitCancel) ? TouchAction{C::Back} : TouchAction{};
#endif
    if (!v.fullscreen && v.modal != Modal::PlayerConfig && tap && in(browser ? b::AppExit : AppExit)) return {C::Exit};
    if (v.working) {
        if (tap && (in(browser ? b::FooterB : FooterBack) || (v.modal == Modal::Downloading && in(Confirm)) ||
                    (v.modal == Modal::MediaOpening && in(LoadingCancel)))) return {C::Back};
        return {};
    }
    if (v.modal == Modal::PlaybackDiag) {
        if (tap && in(DiagClose)) return {C::Back};
#if defined(QDNX_PIPELINE_DIAG) && !defined(QDNX_WILI_CORE)
        if (tap && in(DiagMode)) return {C::Mode};
#else
        if (v.nextMode != PlaybackMode::Wiliwili && tap && in(DiagMode)) return {C::Mode};
#endif
#if defined(QDNX_COMBINED)
        if (tap && in(DiagHardware)) return {C::PlayerConfig};
#elif defined(QDNX_TRY_HW)
        if (tap && in(DiagHardware)) return {C::Hardware};
#endif
        return {};
    }
#if defined(QDNX_COMBINED)
    if (v.modal == Modal::PlayerConfig) {
        if (!tap) return {};
        if (in(ConfigClose)) return {C::Back};
#if defined(QDNX_WILI_SETTINGS)
        if (in(ConfigDiagnostics)) return {C::Diagnostics};
        for (int i = 0; i < 2; ++i) if (in(configTabBox(i))) return {C::ConfigTab, i};
        for (int i = 0; i < settingRows(v.settingsTab); ++i)
            if (in(configRowBox(i))) return {C::ConfigField, i};
#else
        for (int i = 0; i < 3; ++i) {
            const auto cell = configBox(i);
            if (in({228, cell.y, 820, cell.h})) return {C::ConfigField, i};
        }
#endif
        return {};
    }
#endif
    if (v.modal == Modal::VideoOptions) {
        if (!tap) return {};
        for (int i = 0; i < 6; ++i) if (in(speedBox(i))) return {C::Speed, i};
#if defined(QDNX_CLOUD_QUALITY_UI)
        for (int i = 0; i < v.cloudQualities.options(); ++i) if (in(qualityBox(i))) return {C::Quality, i};
#elif !defined(QDNX_DEKO3D)
        for (int i = 0; i < 3; ++i) if (in(qualityBox(i))) return {C::Quality, i};
#endif
#if defined(QDNX_COMBINED)
        if (in(OptionsConfig)) return {C::PlayerConfig};
        for (int i = 0; i < 6; ++i) if (in(aspectBox(i))) return {C::Aspect, i};
        for (int i = 0; i < 2; ++i) {
            if (in(trackBox(i))) return {C::Track, i};
            if (in(decoderBox(i))) return {C::Decoder, i};
        }
#endif
        if (in(OptionsDiag)) return {C::Diagnostics};
        if (in(OptionsClose) || (!v.fullscreen && in(FooterBack))) return {C::Back};
        return {};
    }
    if (showsFileNameDialog(v)) {
        namespace name = name_dialog_layout;
        if (within(name::NamePanel, first) && std::abs(dy) >= 27 && std::abs(dy) > std::abs(dx)) {
            const int lines = std::clamp(std::abs(dy) / name::LineHeight, 1, name::VisibleLines - 1);
            return {C::FileNameScroll, dy < 0 ? lines : -lines};
        }
        if (!tap) return {};
        const auto pressed = [&](Box box) { return within(box, first) && in(box); };
        if (pressed(name::Back)) return {C::Back};
        if (v.modal == Modal::Save) {
            if (pressed(name::Save)) return {C::Confirm};
        } else {
            if (pressed(name::Download)) return {C::Secondary};
            if (pressed(name::Play)) return {C::Confirm};
        }
        return {};
    }
    if (v.modal != Modal::None) {
        if (!tap) return {};
        if (v.modal == Modal::FileActions) {
            if (in(ActionBack)) return {C::Back};
            if (in(ActionDownload)) return {C::Secondary};
            if (in(ActionPlay)) return {C::Confirm};
        } else {
            if (in(NeutralBack)) return {C::Back};
            if (in(Confirm)) return {C::Confirm};
        }
        return {};
    }
    if (v.screen == Screen::Video) {
        if (seekGesture(v, first) && std::abs(dy) < 78) return {C::Seek, 0, seekFraction(v, last)};
        if (!tap) return {};
        if (v.fullscreen) {
            if (v.controls && in(FullExit)) return {C::Fullscreen};
            if (v.controls && in(FullSettings)) return {C::VideoOptions};
            if (v.controls && in(FullDiag)) return {C::Diagnostics};
            if (v.controls && in(FullPause)) return {C::Pause};
            return {C::Controls};
        }
        const bool music = v.mediaKind == PreviewKind::Audio;
        if (in(VideoFull)) return {music ? C::Previous : C::Fullscreen};
        if (in(VideoSettings)) return {music ? C::Next : C::VideoOptions};
        if (in(VideoDiag)) return {C::Diagnostics};
        if (in(VideoBack)) return {C::Back};
        if (in(VideoPause) || in(VideoArea)) return {C::Pause};
        return {};
    }
    if (v.screen == Screen::Preview) {
        if (tap && in(FooterBack)) return {C::Back};
        if (v.mediaKind == PreviewKind::Pdf && v.preview && v.preview->pdf.count > 0) {
            const auto& info = v.preview->pdf;
            if (tap) {
                const auto pressed = [&](Box box) { return within(box, first) && in(box); };
                if (pressed(PdfPrevious) && info.request.page > 0) return {C::PdfPrevious};
                if (pressed(PdfNext) && info.request.page + 1 < info.count) return {C::PdfNext};
                if (pressed(PdfZoomIn) && v.pdfCamera.level < PdfMaxZoom) return {C::PdfZoomIn};
                if (pressed(PdfZoomOut) && v.pdfCamera.level > 0) return {C::PdfZoomOut};
                if (pressed(PdfFit) && v.pdfCamera.level > 0) return {C::PdfFit};
            } else if (within(PdfViewport, first)) {
                if (v.pdfCamera.level > 0) return {C::PdfPan, 0, 0., {dx, dy}};
                if (std::abs(dx) >= 70 && std::abs(dx) > std::abs(dy)) {
                    if (dx < 0 && info.request.page + 1 < info.count) return {C::PdfNext};
                    if (dx > 0 && info.request.page > 0) return {C::PdfPrevious};
                }
            }
            return {};
        }
        if (isTextView(v.mediaKind) && tap) {
            const bool office = isOffice(v.mediaKind) && v.preview;
            const bool previous = office ? v.preview->office.request.section > 0 : v.textPrev;
            const bool next = office ? v.preview->office.request.section + 1 < v.preview->office.count :
                                       v.preview && v.preview->next;
            if (previous && within(TextPrev, first) && in(TextPrev)) return {C::TextPrevious};
            if (next && within(TextNext, first) && in(TextNext)) return {C::TextNext};
        }
        if (isTextView(v.mediaKind) && std::abs(dy) >= 27 && std::abs(dy) > std::abs(dx) && within({60, 85, 1160, 532}, first))
            return {C::Scroll, -dy / 23};
        return {};
    }
    if (browser) {
        const bool files = v.screen == Screen::Files;
        const bool recent = v.screen == Screen::Recent;
        const bool rail = v.browserFocus != BrowserFocus::Content;
        if (!tap && files && std::abs(dy) >= 35 && within(b::rows(Visible), first)) return {C::Scroll, -dy / 35};
        if (!tap && recent) {
            namespace rl = recent_layout;
            if (std::abs(dx) >= 40 && std::abs(dx) > std::abs(dy) && within(rl::VideoStrip, first))
                return {C::RecentVideoScroll, dx < 0 ? 1 : -1};
            if (std::abs(dy) >= 35 && std::abs(dy) > std::abs(dx) && within(rl::OpenPanel, first))
                return {C::RecentOpenScroll, -dy / 35};
            return {};
        }
        if (!tap) return {};
        if (in(b::FilesTab)) return {C::FilesTab};
        if (in(b::RecentTab)) return {C::RecentTab};
        if (in(b::ProfileTab)) return {C::ProfileTab};
        if (in(b::Diagnostics)) return {C::Diagnostics};
#if defined(QDNX_COMBINED)
        if (in(b::PlayerConfig)) return {C::PlayerConfig};
#endif
        if (in(b::FooterB) && (rail || !files || v.depth > 1)) return {C::Back};
        if (recent) {
            namespace rl = recent_layout;
            const bool hasVideo = v.recent && v.recentVideoCursor < v.recent->videos.size();
            const bool hasOpen = v.recent && v.recentOpenCursor < v.recent->opened.size();
            const bool hasItem = v.recentArea == RecentArea::Videos ? hasVideo : hasOpen;
            if (in(b::FooterA) && (rail || hasItem)) return {C::Confirm};
            if (in(b::Refresh) || in(b::FooterX)) return {C::Secondary};
            if (in(rl::ClearButton)) return {C::RecentClear};
            if (v.recent) {
                for (int idx = 0; idx < rl::CardCount; ++idx) {
                    const auto pos = v.recentVideoTop + static_cast<std::size_t>(idx);
                    if (pos < v.recent->videos.size() && in(rl::videoCard(idx)))
                        return {C::RecentVideoCard, static_cast<int>(pos)};
                }
                for (int idx = 0; idx < rl::OpenCount; ++idx) {
                    const auto pos = v.recentOpenTop + static_cast<std::size_t>(idx);
                    if (pos < v.recent->opened.size() && in(rl::openRow(idx)))
                        return {C::RecentOpenRow, static_cast<int>(pos)};
                }
            }
            return {};
        }
        if (in(b::FooterA) && (rail || !files || (v.page && v.cursor < v.page->entries.size()))) return {C::Confirm};
        if (!files) {
            if (in(b::Refresh)) return {C::RefreshProfile};
            if (in(b::ProfileLogout)) return {C::Logout};
            return {};
        }
        if (in(b::Refresh) || in(b::FooterX)) return {C::Secondary};
        if (in(b::SortButton)) return {C::SortMenu};
        if (in(b::HeaderName)) return {C::SortColumn, static_cast<int>(SortField::Name)};
        if (in(b::HeaderSize)) return {C::SortColumn, static_cast<int>(SortField::Size)};
        if (in(b::HeaderType)) return {C::SortColumn, static_cast<int>(SortField::Type)};
        if (in(b::HeaderTime)) return {C::SortColumn, static_cast<int>(SortField::UpdatedAt)};
        if (v.depth > 1 && in(b::DirectoryUp)) return {C::ParentFolder};
        if (v.page && v.page->number > 1 && in(b::Previous)) return {C::Previous};
        if (v.page && v.page->hasNext && in(b::Next)) return {C::Next};
        if (v.page && in(b::rows(Visible))) {
            const auto index = v.top + static_cast<std::size_t>((last.y - b::RowY) / b::RowHeight);
            if (index < v.page->entries.size()) return {C::FileRow, static_cast<int>(index)};
        }
        return {};
    }
    if (v.screen == Screen::Files || v.screen == Screen::Profile) {
        if (!tap && std::abs(dy) >= 35 && v.screen == Screen::Files &&
            within({108, RowsY, RowW, RowHeight * Visible}, first))
            return {C::Scroll, -dy / 35};
        if (!tap) return {};
        if (in(FilesTab)) return {C::FilesTab};
        if (in(ProfileTab)) return {C::ProfileTab};
        if (in(RailLogout)) return {C::Logout};
        if (v.screen == Screen::Profile) {
            if (in(ProfileRefresh)) return {C::Confirm};
            if (!v.automaticLogin && in(ProfileRemember)) return {C::Secondary};
            if (in(ProfileLogout)) return {C::Logout};
            return {};
        }
        if (in(Refresh)) return {C::Secondary};
        if (in(FileDiag)) return {C::Diagnostics};
        if (in(FileOpen)) return {C::Confirm};
        if (v.depth > 1 && in(DirectoryUp)) return {C::Back};
        if (in(Previous)) return {C::Previous};
        if (in(Next)) return {C::Next};
        if (v.page && in({108, RowsY, RowW, RowHeight * Visible})) {
            const int index = static_cast<int>(v.top) + (last.y - RowsY) / RowHeight;
            if (index >= 0 && static_cast<std::size_t>(index) < v.page->entries.size()) return {C::FileRow, index};
        }
        return {};
    }
    if (v.screen == Screen::Welcome && tap) {
        if (v.ready && in(LoginPrimary)) return {C::Confirm};
        if ((v.ready || v.automaticLogin) && in(LoginAlternate) && v.vaultPresent) return {C::Secondary};
    }
    return {};
}

BrowserStep browserStep(Screen screen, BrowserFocus focus, BrowserKey key) {
    if (screen != Screen::Files && screen != Screen::Recent && screen != Screen::Profile) return {screen, focus};
    if (focus == BrowserFocus::Content) {
        if (key == BrowserKey::Left) {
            const auto tab = screen == Screen::Files ? BrowserFocus::FilesTab :
                             screen == Screen::Recent ? BrowserFocus::RecentTab : BrowserFocus::ProfileTab;
            return {screen, tab, true};
        }
        return {screen, focus};
    }
#if defined(QDNX_WILI_SETTINGS)
    constexpr BrowserFocus rail[]{BrowserFocus::FilesTab, BrowserFocus::RecentTab, BrowserFocus::ProfileTab,
                                  BrowserFocus::Diagnostics, BrowserFocus::Settings};
    constexpr int maxRail = 4;
    const auto i = std::clamp(static_cast<int>(focus) - static_cast<int>(BrowserFocus::FilesTab), 0, maxRail);
    switch (key) {
    case BrowserKey::Up: return {screen, rail[std::max(i - 1, 0)], true};
    case BrowserKey::Down: return {screen, rail[std::min(i + 1, maxRail)], true};
    case BrowserKey::Confirm:
        if (i >= 3) return {screen, focus, true, i == 3 ? TouchCommand::Diagnostics : TouchCommand::PlayerConfig};
        break;
    default: break;
    }
#else
    constexpr BrowserFocus rail[]{BrowserFocus::FilesTab, BrowserFocus::RecentTab, BrowserFocus::ProfileTab};
    const auto i = std::clamp(static_cast<int>(focus) - static_cast<int>(BrowserFocus::FilesTab), 0, 2);
    if (key == BrowserKey::Up) return {screen, rail[std::max(i - 1, 0)], true};
    if (key == BrowserKey::Down) return {screen, rail[std::min(i + 1, 2)], true};
#endif
    switch (key) {
    case BrowserKey::Left: return {screen, focus, true};
    case BrowserKey::Right: case BrowserKey::Back: return {screen, BrowserFocus::Content, true};
    case BrowserKey::Confirm:
        return {focus == BrowserFocus::FilesTab ? Screen::Files :
                focus == BrowserFocus::RecentTab ? Screen::Recent : Screen::Profile,
                BrowserFocus::Content, true};
    default: break;
    }
    return {screen, focus};
}

TouchAction TouchInput::update(const View& view, unsigned fingers, Point point) {
    if (fingers > 1 || (fingers && (point.x < 0 || point.x >= Width || point.y < 0 || point.y >= Height)))
        blocked_ = true;
    if (fingers) {
        if (!touching_ && !blocked_) {
            touching_ = true;
            first_ = point;
            screen_ = view.screen;
            modal_ = view.modal;
            full_ = view.fullscreen;
            waiting_ = view.working;
            scrubbing_ = seekGesture(view, first_);
            panningPdf_ = view.screen == Screen::Preview && view.mediaKind == PreviewKind::Pdf &&
                          view.preview && !view.working && view.pdfCamera.level > 0 && within(PdfViewport, first_);
            last_ = first_;
        }
        const Point movement{point.x - last_.x, point.y - last_.y};
        last_ = point;
        if (scrubbing_) {
            if (blocked_ || !seekGesture(view, first_) || full_ != view.fullscreen || std::abs(point.y - first_.y) >= 78) {
                scrubbing_ = false;
                blocked_ = true;
                return {C::ScrubCancel};
            }
            return {C::Scrub, 0, seekFraction(view, point)};
        }
        if (panningPdf_ && !blocked_ && view.screen == screen_ && view.modal == modal_ && !view.working &&
            view.mediaKind == PreviewKind::Pdf && view.pdfCamera.level > 0 && (movement.x || movement.y))
            return {C::PdfPan, 0, 0., movement};
        return {};
    }
    const bool accept = touching_ && !panningPdf_ && !blocked_ && screen_ == view.screen && modal_ == view.modal &&
                        full_ == view.fullscreen && waiting_ == view.working;
    const bool wasScrubbing = scrubbing_;
    touching_ = blocked_ = false;
    scrubbing_ = panningPdf_ = false;
    const auto action = accept ? touchAction(view, first_, last_) : TouchAction{};
    if (wasScrubbing && action.command != C::Seek) return {C::ScrubCancel};
    return action;
}

TouchAction TouchInput::interrupt(unsigned fingers) {
    const bool wasScrubbing = scrubbing_;
    touching_ = scrubbing_ = panningPdf_ = false;
    blocked_ = fingers > 0;
    return wasScrubbing ? TouchAction{C::ScrubCancel} : TouchAction{};
}

}
