#include "qdnx_borealis_browser.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string_view>

#include <borealis/core/application.hpp>

#include "qdnx_borealis_theme.hpp"
#include "qdnx_ellipsize.hpp"
#include "qdnx_file_appearance.hpp"
#include "qdnx_layout.hpp"
#include "qdnx_wili_anim.hpp"
#include "util.hpp"

namespace qdnx {
namespace {

namespace b = browser_layout;
using namespace wili_anim;
constexpr Box Canvas{0, 0, Width, Height};

using Palette = ChromeColors;

void shape(NVGcontext* vg, Box r, float radius) {
    nvgBeginPath(vg);
    if (radius) nvgRoundedRect(vg, r.x, r.y, r.w, r.h, radius);
    else nvgRect(vg, r.x, r.y, r.w, r.h);
}

void fill(NVGcontext* vg, Box r, NVGcolor col, float radius = 0) {
    if (r.w <= 0 || r.h <= 0 || col.a <= 0.004f) return;
    shape(vg, r, radius);
    nvgFillColor(vg, col);
    nvgFill(vg);
}

void fillF(NVGcontext* vg, float x, float y, float w, float h, NVGcolor col, float radius = 0.f) {
    if (w <= 0.f || h <= 0.f || col.a <= 0.004f) return;
    nvgBeginPath(vg);
    if (radius > 0.f) nvgRoundedRect(vg, x, y, w, h, radius);
    else nvgRect(vg, x, y, w, h);
    nvgFillColor(vg, col);
    nvgFill(vg);
}

void outline(NVGcontext* vg, Box r, NVGcolor col, float thick, float radius) {
    if (col.a <= 0.004f) return;
    shape(vg, r, radius);
    nvgStrokeWidth(vg, thick);
    nvgStrokeColor(vg, col);
    nvgStroke(vg);
}

int captionFont(NVGcontext* vg, float size) {
    static NVGcontext* cachedVg = nullptr;
    static int cachedFont = -1;
    if (vg != cachedVg) {
        cachedVg = vg;
        cachedFont = nvgFindFont(vg, "zh-Hans");
        if (cachedFont < 0) cachedFont = nvgFindFont(vg, "regular");
    }
    nvgFontFaceId(vg, cachedFont);
    nvgFontSize(vg, size);
    nvgFontBlur(vg, 0.f);
    nvgFontQuality(vg, 1.f);
    nvgTextLetterSpacing(vg, 0.f);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    return cachedFont;
}

float captionWidth(NVGcontext* vg, std::string_view text) {
    float bounds[4]{};
    const auto advance = nvgTextBounds(vg, 0, 0, text.data(), text.data() + text.size(), bounds);
    return std::max(advance, bounds[2]) - std::min(0.f, bounds[0]);
}

std::string fittedText(NVGcontext* vg, std::string_view text, float width) {
    return ellipsizeLine(text, width, [&](std::string_view s) { return captionWidth(vg, s); });
}

void caption(NVGcontext* vg, Box r, float size, NVGcolor col, std::string_view text,
             int align = NVG_ALIGN_LEFT, bool fit = false) {
    if (text.empty() || col.a <= 0.004f) return;
    nvgSave(vg);
    nvgIntersectScissor(vg, r.x, r.y, r.w, r.h);
    captionFont(vg, size);
    const auto display = fit ? fittedText(vg, text, r.w - 2) : std::string{};
    if (fit) text = display;
    nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, col);
    const auto x = align == NVG_ALIGN_CENTER ? r.middle() : align == NVG_ALIGN_RIGHT ? r.right() : r.x;
    if (!text.empty()) nvgText(vg, x, r.y + r.h * .5f, text.data(), text.data() + text.size());
    nvgRestore(vg);
}

enum class Glyph { Folder, Clock, Person, Diagnostics, Chevron, Gear, Speed };

void icon(NVGcontext* vg, Glyph kind, Box r, NVGcolor col) {
    if (col.a <= 0.004f) return;
    nvgSave(vg);
    nvgTranslate(vg, r.x, r.y);
    nvgScale(vg, r.w / 32.f, r.h / 32.f);
    nvgStrokeWidth(vg, 2);
    nvgStrokeColor(vg, col);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    nvgBeginPath(vg);
    switch (kind) {
    case Glyph::Folder:
        nvgMoveTo(vg, 4, 26); nvgLineTo(vg, 4, 7); nvgLineTo(vg, 13, 7); nvgLineTo(vg, 17, 11);
        nvgLineTo(vg, 28, 11); nvgLineTo(vg, 28, 26); nvgClosePath(vg);
        break;
    case Glyph::Clock:
        nvgCircle(vg, 16, 16, 11.5f);
        nvgMoveTo(vg, 16, 9); nvgLineTo(vg, 16, 16.5f); nvgLineTo(vg, 21.5f, 19.5f);
        break;
    case Glyph::Person:
        nvgCircle(vg, 16, 10, 5);
        nvgMoveTo(vg, 6, 27); nvgBezierTo(vg, 6, 16, 26, 16, 26, 27);
        break;
    case Glyph::Diagnostics:
        nvgMoveTo(vg, 5, 6); nvgLineTo(vg, 5, 26); nvgLineTo(vg, 28, 26);
        nvgMoveTo(vg, 10, 18); nvgLineTo(vg, 15, 13); nvgLineTo(vg, 20, 16); nvgLineTo(vg, 27, 8);
        break;
    case Glyph::Speed:
        nvgArc(vg, 16, 19, 11, 2.75f, 6.67f, NVG_CW);
        nvgMoveTo(vg, 16, 19); nvgLineTo(vg, 22, 12);
        nvgMoveTo(vg, 10, 25); nvgLineTo(vg, 22, 25);
        break;
    case Glyph::Chevron:
        nvgMoveTo(vg, 12, 6); nvgLineTo(vg, 22, 16); nvgLineTo(vg, 12, 26);
        break;
    case Glyph::Gear:
        for (int i = 0; i < 48; ++i) {
            const float angle = i * 6.2831853f / 48.f;
            const float radius = i % 6 == 0 || i % 6 == 1 || i % 6 == 2 ? 13.f : 10.5f;
            const float x = 16 + radius * std::cos(angle), y = 16 + radius * std::sin(angle);
            if (!i) nvgMoveTo(vg, x, y); else nvgLineTo(vg, x, y);
        }
        nvgClosePath(vg);
        nvgCircle(vg, 16, 16, 4.5f);
        break;
    }
    nvgStroke(vg);
    nvgRestore(vg);
}

void fileIcon(NVGcontext* vg, const FileAppearance& art, int x, int y) {
    const auto ink = nvgRgb(art.color), pastel = nvgRgb(art.fill);
    nvgSave(vg);
    nvgTranslate(vg, x, y);
    if (art.drawing == FileArt::Folder) {
        fill(vg, {0, 0, 13, 9}, ink, 3);
        fill(vg, {0, 4, 31, 23}, ink, 4);
        fill(vg, {0, 8, 31, 19}, pastel, 4);
    } else {
        fill(vg, {3, 0, 24, 29}, pastel, 4);
        nvgStrokeColor(vg, ink);
        nvgStrokeWidth(vg, 1.8f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgBeginPath(vg);
        switch (art.drawing) {
        case FileArt::Picture:
            fill(vg, {17, 7, 4, 4}, ink, 2);
            nvgBeginPath(vg);
            nvgMoveTo(vg, 7, 20); nvgLineTo(vg, 13, 13); nvgLineTo(vg, 17, 17);
            nvgLineTo(vg, 19, 15); nvgLineTo(vg, 23, 20);
            nvgStroke(vg);
            break;
        case FileArt::Video:
            nvgMoveTo(vg, 12, 9); nvgLineTo(vg, 12, 20); nvgLineTo(vg, 21, 14); nvgClosePath(vg);
            nvgStroke(vg);
            break;
        case FileArt::Audio:
            nvgMoveTo(vg, 16, 19); nvgLineTo(vg, 16, 8); nvgLineTo(vg, 21, 11); nvgStroke(vg);
            fill(vg, {10, 17, 7, 5}, ink, 3);
            break;
        case FileArt::Stamp:
            if (*art.stamp) caption(vg, {3, 0, 24, 29}, 10, ink, art.stamp, NVG_ALIGN_CENTER);
            else {
                fill(vg, {8, 10, 14, 2}, ink, 1);
                fill(vg, {8, 16, 10, 2}, ink, 1);
            }
            break;
        case FileArt::Folder:
            break;
        }
    }
    nvgRestore(vg);
}

const Entry* selected(const View& v) {
    if (v.page && v.cursor < v.page->entries.size()) return &v.page->entries[v.cursor];
    return nullptr;
}

void place(brls::Box& parent, brls::View* view, Box r) {
    view->setPositionType(brls::PositionType::ABSOLUTE);
    view->setPositionLeft(r.x);
    view->setPositionTop(r.y);
    view->setDimensions(r.w, r.h);
    parent.addView(view);
}

constexpr int TextInset = 2;

// Fixed-size Yoga items do not always run Label's measuring callback. Fit the text to
// the actual rectangle before drawing, and clip overhanging glyphs as a second guard.
class TextCell final : public brls::View {
public:
    TextCell(float size, NVGcolor color, int align) : size_(size), color_(color), align_(align) { setFocusable(false); }

    void setText(std::string_view text) {
        if (text_ != text) {
            text_.assign(text);
            dirty_ = true;
        }
    }

    void setTextColor(NVGcolor color) { color_ = color; }

    void draw(NVGcontext* vg, float x, float y, float w, float h, brls::Style, brls::FrameContext*) override {
        if (text_.empty() || w <= 2 * TextInset || h <= 0.f) return;
        nvgSave(vg);
        nvgIntersectScissor(vg, x, y, w, h);
        const int font = captionFont(vg, size_);
        const auto window = brls::Application::windowWidth;
        if (dirty_ || width_ != w || font_ != font || window_ != window) {
            display_ = fittedText(vg, text_, w - 2 * TextInset);
            width_ = w;
            font_ = font;
            window_ = window;
            dirty_ = false;
        }
        if (!display_.empty()) {
            nvgTextAlign(vg, align_ | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, a(color_));
            const float anchor = align_ == NVG_ALIGN_RIGHT ? x + w - TextInset : x + TextInset;
            nvgText(vg, anchor, y + h * .5f, display_.data(), display_.data() + display_.size());
        }
        nvgRestore(vg);
    }

private:
    const float size_;
    NVGcolor color_;
    const int align_;
    std::string text_, display_;
    float width_ = 0, window_ = 0;
    int font_ = -1;
    bool dirty_ = true;
};

TextCell* addLabel(brls::Box& parent, Box r, float size, NVGcolor color, int align = NVG_ALIGN_LEFT) {
    auto* item = new TextCell(size, color, align);
    place(parent, item, r);
    return item;
}

class FileRow final : public brls::Box {
public:
    explicit FileRow(const Palette& col) : color_(col) {
        name_ = addLabel(*this, b::NameColumn, 20, col.ink);
        size_ = addLabel(*this, b::SizeColumn, 16, col.sub, NVG_ALIGN_RIGHT);
        type_ = addLabel(*this, b::TypeColumn, 16, col.sub);
        time_ = addLabel(*this, b::TimeColumn, 15, col.sub, NVG_ALIGN_RIGHT);
        setVisibility(brls::Visibility::INVISIBLE);
    }

    void setPalette(const Palette& col) {
        color_ = col;
        name_->setTextColor(col.ink);
        size_->setTextColor(col.sub);
        type_->setTextColor(col.sub);
        time_->setTextColor(col.sub);
    }

    void bind(const Entry* entry, bool current, bool focused) {
        if (visible_ != (entry != nullptr)) {
            visible_ = entry != nullptr;
            setVisibility(visible_ ? brls::Visibility::VISIBLE : brls::Visibility::INVISIBLE);
        }
        if (!entry) return;
        art_ = fileAppearance(*entry);
        current_ = current;
        focused_ = focused;
        name_->setText(entry->name);
        size_->setText(entry->size && !entry->folder ? cloud::humanSize(*entry->size) : "—");
        type_->setText(art_.label);
        time_->setText(entry->updatedAt ? formatModifiedTime(*entry->updatedAt) : "—");
    }

    void draw(NVGcontext* vg, float x, float y, float w, float h, brls::Style style, brls::FrameContext* ctx) override {
        const int dx = static_cast<int>(x), dy = static_cast<int>(y), width = static_cast<int>(w), height = static_cast<int>(h);
        // Active card & animated Borealis highlight are drawn smoothly by BrowserView behind rows.
        if (!current_) fill(vg, {dx + 12, dy + height - 1, width - 24, 1}, withAlpha(color_.line, 0.7f));
        fileIcon(vg, art_, dx + 17, dy + 14);
        if (current_ && art_.drawing == FileArt::Folder)
            icon(vg, Glyph::Chevron, {dx + width - 35, dy + 19, 16, 18}, color_.accent);
        brls::Box::draw(vg, x, y, w, h, style, ctx);
    }

private:
    Palette color_;
    TextCell *name_ = nullptr, *size_ = nullptr, *type_ = nullptr, *time_ = nullptr;
    FileAppearance art_{"文件", "", 0x627087, 0xecf1f8};
    bool visible_ = false, current_ = false, focused_ = false;
};

void key(NVGcontext* vg, Box space, const Palette& c, std::string_view letter, std::string_view word, bool enabled = true,
         bool primary = false, float alpha = 1.f) {
    const auto fg = withAlpha(primary ? c.white : enabled ? c.ink : c.sub, alpha);
    if (primary) {
        drawWiliShadow(vg, space.x, space.y, space.w, space.h, 8.f, alpha, 10.f, 6.f, 0.22f);
        fill(vg, space, withAlpha(c.primary, alpha), 8);
    }
    const int x = space.x + 10, y = space.y + (space.h - 25) / 2;
    const Box badge{x, y, 26, 25};
    outline(vg, badge, withAlpha(primary ? c.white : enabled ? c.accent : c.line, alpha), 1.4f, 7);
    caption(vg, badge, 15, withAlpha(primary ? c.white : enabled ? c.accent : c.sub, alpha), letter, NVG_ALIGN_CENTER);
    caption(vg, {x + 34, space.y, space.w - 49, space.h}, 16, fg, word);
}

void borderedKey(NVGcontext* vg, Box r, const Palette& c, std::string_view letter, std::string_view text, bool enabled,
                 float alpha = 1.f) {
    if (enabled) drawWiliShadow(vg, r.x, r.y, r.w, r.h, 8.f, alpha, 8.f, 5.f, 0.10f);
    fill(vg, r, withAlpha(enabled ? c.surface : c.canvas, alpha), 8);
    outline(vg, r, withAlpha(c.line, alpha), 1.f, 8);
    key(vg, r, c, letter, text, enabled, false, alpha);
}

void sidebarTab(NVGcontext* vg, Box r, ThemeMode theme, const Palette& c, Glyph glyph, std::string_view label,
                bool active, bool focus, std::uint64_t timeMs) {
    if (focus) {
        drawWiliHighlight(vg, static_cast<float>(r.x), static_cast<float>(r.y),
                          static_cast<float>(r.w), static_cast<float>(r.h),
                          theme, 10.f, timeMs, 1.f, true, 3.0f);
    } else if (active) {
        fill(vg, r, c.tint, 10);
    }
    icon(vg, glyph, {r.middle() - 15, r.y + 11, 30, 30}, active || focus ? c.accent : c.sub);
    caption(vg, {r.x + 2, r.y + 44, r.w - 4, 24}, 15, active || focus ? c.accent : c.ink, label, NVG_ALIGN_CENTER);
}

void topAndRail(NVGcontext* vg, const View& v, ThemeMode theme, const Palette& c,
                std::uint64_t timeMs, float tabPillY) {
    const bool files = v.screen == Screen::Files;
    const bool recent = v.screen == Screen::Recent;
    const bool profile = v.screen == Screen::Profile;
    fill(vg, Canvas, c.canvas);
    fill(vg, b::Sidebar, c.rail);
    // Subtle Borealis sidebar drop-shadow edge separator.
    const NVGpaint edgeShadow = nvgLinearGradient(
        vg, static_cast<float>(b::Sidebar.right()), 0.f, static_cast<float>(b::Sidebar.right() + 10), 0.f,
        nvgRGBA(0, 0, 0, theme == ThemeMode::Dark ? 42 : 18), nvgRGBA(0, 0, 0, 0));
    nvgBeginPath(vg);
    nvgRect(vg, static_cast<float>(b::Sidebar.right()), 0.f, 10.f, static_cast<float>(b::FooterY));
    nvgFillPaint(vg, edgeShadow);
    nvgFill(vg);
    fill(vg, {b::Sidebar.right() - 1, 0, 1, b::FooterY}, c.line);

    drawQuarkMark(vg, 34, 34, 1.15f, theme == ThemeMode::Dark);
    caption(vg, {12, 82, 92, 29}, 17, c.ink, BrandName, NVG_ALIGN_CENTER);
    fill(vg, {22, 112, 72, 1}, c.line);

    sidebarTab(vg, b::FilesTab, theme, c, Glyph::Folder, "网盘", files, v.browserFocus == BrowserFocus::FilesTab, timeMs);
    sidebarTab(vg, b::RecentTab, theme, c, Glyph::Clock, "最近", recent, v.browserFocus == BrowserFocus::RecentTab, timeMs);
    sidebarTab(vg, b::ProfileTab, theme, c, Glyph::Person, "我的", profile, v.browserFocus == BrowserFocus::ProfileTab, timeMs);
    // Smooth gliding wiliwili / Borealis active sidebar indicator bar.
    fillF(vg, static_cast<float>(b::FilesTab.x + 1), tabPillY + 16.f, 4.5f,
          static_cast<float>(b::FilesTab.h - 32), c.accent, 2.25f);

#if defined(QDNX_WILI_SETTINGS)
    const auto railControl = [&](Box button, Glyph glyph, bool focus) {
        if (focus) {
            drawWiliHighlight(vg, static_cast<float>(button.x), static_cast<float>(button.y),
                              static_cast<float>(button.w), static_cast<float>(button.h),
                              theme, button.w * 0.5f, timeMs, 1.f, true, 2.8f);
        }
        icon(vg, glyph, {button.x + 12, button.y + 12, 30, 30}, focus ? c.accent : c.sub);
    };
#if defined(QDNX_SPEED_DIAG)
    const bool networkFocus = v.browserFocus == BrowserFocus::Diagnostics;
    const auto speedButton = b::Diagnostics;
    if (networkFocus) {
        drawWiliHighlight(vg, static_cast<float>(speedButton.x), static_cast<float>(speedButton.y),
                          static_cast<float>(speedButton.w), static_cast<float>(speedButton.h),
                          theme, 10.f, timeMs, 1.f, true, 2.8f);
    }
    icon(vg, Glyph::Speed, {speedButton.middle() - 15, speedButton.y + 2, 30, 30}, networkFocus ? c.accent : c.sub);
    caption(vg, {speedButton.x - 9, speedButton.y + 31, speedButton.w + 18, 19},
            12, networkFocus ? c.accent : c.sub, "网速诊断", NVG_ALIGN_CENTER);
#else
    railControl(b::Diagnostics, Glyph::Diagnostics, v.browserFocus == BrowserFocus::Diagnostics);
#endif
    railControl(b::PlayerConfig, Glyph::Gear, v.browserFocus == BrowserFocus::Settings);
#elif defined(QDNX_COMBINED)
    sidebarTab(vg, b::PlayerConfig, theme, c, Glyph::Diagnostics, "播放设置", false,
               v.modal == Modal::PlayerConfig, timeMs);
#endif
#if !defined(QDNX_WILI_SETTINGS)
    sidebarTab(vg, b::Diagnostics, theme, c, Glyph::Diagnostics, "− 诊断", false, false, timeMs);
#endif
    if (files && v.depth > 1) borderedKey(vg, b::DirectoryUp, c, "B", "上一级", !v.working);
    if (files) borderedKey(vg, b::SortButton, c, "Y", "排序", !v.working);
    if (recent) {
        const bool onVideos = v.recentArea == RecentArea::Videos;
        const bool canClear = !v.working && v.recent &&
            (onVideos ? !v.recent->videos.empty() :
                        (v.recentOpenCursor < v.recent->opened.size()));
        borderedKey(vg, recent_layout::ClearButton, c, "Y", onVideos ? "清空播放" : "移除记录", canClear);
    }
    borderedKey(vg, b::Refresh, c, (files || recent) ? "X" : "A", "刷新", !v.working);
    fill(vg, {b::ContentX, 118, b::ContentRight - b::ContentX, 1}, c.line);
}

void footer(NVGcontext* vg, const View& v, const Palette& c, std::uint64_t timeMs) {
    fill(vg, {0, b::FooterY, Width, Height - b::FooterY}, c.surface);
    fill(vg, {0, b::FooterY, Width, 1}, c.line);
    caption(vg, {36, 671, 255, 40}, 14, c.sub, std::string("云栈 · ") + Version);
    if (v.working && v.modal == Modal::None) {
        drawWiliSpinner(vg, 245.f, 691.f, 20.f, timeMs, c.accent, 0.95f, false);
    }
    const bool files = v.screen == Screen::Files;
    const bool recent = v.screen == Screen::Recent;
    const bool rail = v.browserFocus != BrowserFocus::Content;
    caption(vg, {267, 669, 393, 43}, 15, c.sub,
#if defined(QDNX_WILI_SETTINGS)
        rail ? "↑ ↓ 移动焦点　→ 回到内容" :
        files ? "ZL / ZR 切分区 · Y 排序 · − 设置" :
        recent ? "ZL / ZR 切分区 · ← → 选视频 · Y 清空/移除" :
                 "ZL / ZR 切换分区　− 打开设置");
#else
        rail ? "↑ ↓ 选分区　→ 回到内容" : "ZL / ZR 切换分区　← 前往左栏");
#endif
    const auto* item = selected(v);
    bool hasRecentTarget = false;
    const char* recentConfirm = "打开";
    if (recent && v.recent) {
        if (v.recentArea == RecentArea::Videos && v.recentVideoCursor < v.recent->videos.size()) {
            const auto& rv = v.recent->videos[v.recentVideoCursor];
            hasRecentTarget = !rv.deleted;
            recentConfirm = rv.playProgressSec >= 5 ? "继续播放" : "在线播放";
        } else if (v.recentArea == RecentArea::Opened && v.recentOpenCursor < v.recent->opened.size()) {
            const auto& ro = v.recent->opened[v.recentOpenCursor];
            hasRecentTarget = !ro.deleted;
            recentConfirm = ro.entry.folder ? "进入目录" :
                playable(previewKind(ro.entry)) ? (ro.playProgressSec >= 5 ? "继续播放" : "在线播放") :
                previewKind(ro.entry) != PreviewKind::None ? "打开预览" : "下载";
        }
    }
    if (!v.working && (rail || (files && item) || (recent && hasRecentTarget) || v.screen == Screen::Profile)) {
        const auto* confirm = rail ? "进入分区" :
            recent ? recentConfirm :
            !files ? "刷新" :
            item->folder || previewKind(*item) != PreviewKind::None ? "打开" : "下载";
#if defined(QDNX_WILI_SETTINGS)
        if (v.browserFocus == BrowserFocus::Settings) confirm = "设置";
        if (v.browserFocus == BrowserFocus::Diagnostics)
#if defined(QDNX_SPEED_DIAG)
            confirm = "网速诊断";
#else
            confirm = "诊断";
#endif
#endif
        key(vg, b::FooterA, c, "A", confirm, true, true);
    }
    if (v.working || rail || !files || v.depth > 1)
        key(vg, b::FooterB, c, "B", v.working ? "取消" : "返回");
    if ((files || recent) && !v.working) key(vg, b::FooterX, c, "X", "刷新");
    key(vg, b::AppExit, c, "+", "退出应用");
}

void filesSurface(NVGcontext* vg, const View& v, ThemeMode theme, const Palette& c,
                  std::uint64_t timeMs, float rowHighlightY, float scrollThumbY) {
    const auto drawColHeader = [&](Box cell, SortField field, const char* title, int align) {
        const Box box{b::ContentX + cell.x + TextInset, 132, cell.w - 2 * TextInset, 34};
        const bool active = v.fileSort.field == field;
        std::string label(title);
        if (active) label += v.fileSort.order == SortOrder::Desc ? " ↓" : " ↑";
        caption(vg, box, 16, active ? c.accent : c.sub, label, align);
        if (active) {
            nvgSave(vg);
            captionFont(vg, 16.f);
            const float tw = std::min(static_cast<float>(box.w), captionWidth(vg, label));
            const float ux = align == NVG_ALIGN_RIGHT ? static_cast<float>(box.right()) - tw : static_cast<float>(box.x);
            fillF(vg, ux, 171.f, tw, 2.5f, c.accent, 1.25f);
            nvgRestore(vg);
        }
    };
    fill(vg, {b::ContentX, 173, b::ContentRight - b::ContentX, 1}, c.line);
    drawColHeader(b::NameColumn, SortField::Name, "文件名", NVG_ALIGN_LEFT);
    drawColHeader(b::SizeColumn, SortField::Size, "大小", NVG_ALIGN_RIGHT);
    drawColHeader(b::TypeColumn, SortField::Type, "类型", NVG_ALIGN_LEFT);
    drawColHeader(b::TimeColumn, SortField::UpdatedAt, "修改时间", NVG_ALIGN_RIGHT);

    if (!v.page || v.page->entries.empty()) {
        const int x = b::rows(Visible).middle();
        drawWiliShadow(vg, static_cast<float>(x - 36), 287.f, 72.f, 72.f, 16.f, 1.f, 12.f, 6.f, 0.14f);
        fill(vg, {x - 36, 287, 72, 72}, c.surface, 16);
        if (v.working) {
            drawWiliSpinner(vg, static_cast<float>(x), 323.f, 44.f, timeMs, c.accent, 1.f, false);
        } else {
            icon(vg, Glyph::Folder, {x - 18, 305, 36, 36}, c.accent);
        }
        caption(vg, {x - 250, 376, 500, 39}, 23, c.ink, v.working ? "正在读取目录…" : "这个文件夹是空的", NVG_ALIGN_CENTER);
        if (!v.working) caption(vg, {x - 290, 416, 580, 30}, 16, c.sub,
            v.depth > 1 ? "按 B 返回上一级，或按 X 刷新" : "按 X 刷新网盘目录", NVG_ALIGN_CENTER);
    } else {
        // Elevated card container behind file list (wiliwili / Borealis clean surface).
        const auto area = b::rows(Visible);
        drawWiliShadow(vg, static_cast<float>(area.x), static_cast<float>(area.y),
                       static_cast<float>(area.w), static_cast<float>(area.h), 10.f, 1.f, 10.f, 6.f,
                       theme == ThemeMode::Dark ? 0.20f : 0.08f);
        fill(vg, area, c.surface, 10);

        // Smooth gliding Borealis selection highlight behind the focused row.
        if (v.cursor >= v.top && v.cursor < v.top + Visible && v.cursor < v.page->entries.size()) {
            const auto targetRow = b::row(static_cast<int>(v.cursor - v.top));
            const float ry = rowHighlightY >= 0.f ? rowHighlightY : static_cast<float>(targetRow.y);
            const bool contentFocus = v.browserFocus == BrowserFocus::Content && v.modal == Modal::None;
            if (contentFocus) {
                drawWiliHighlight(vg, static_cast<float>(targetRow.x + 2), ry + 3.f,
                                  static_cast<float>(targetRow.w - 5), static_cast<float>(targetRow.h - 6),
                                  theme, 8.f, timeMs, 1.f, true, 3.2f);
            } else {
                fillF(vg, static_cast<float>(targetRow.x + 2), ry + 3.f,
                      static_cast<float>(targetRow.w - 5), static_cast<float>(targetRow.h - 6),
                      c.tint, 8.f);
            }
        }

        if (v.page->entries.size() > Visible) {
            const int height = b::rows(Visible).h - 8;
            const auto size = v.page->entries.size();
            const auto thumb = std::max(27, height * Visible / static_cast<int>(size));
            fill(vg, {1249, b::RowY + 4, 4, height}, c.line, 2);
            fillF(vg, 1249.f, b::RowY + 4.f + scrollThumbY, 4.f, static_cast<float>(thumb), c.accent, 2.f);
        }
    }
    if (v.page) {
        borderedKey(vg, b::Previous, c, "L", "上页", v.page->number > 1 && !v.working);
        borderedKey(vg, b::Next, c, "R", "下页", v.page->hasNext && !v.working);
        caption(vg, b::PageNumber, 16, c.sub, "第 " + std::to_string(v.page->number) + " 页", NVG_ALIGN_CENTER);
    }
}

struct BadgeColors {
    NVGcolor bg0, bg1, border, text;
};

BadgeColors tierBadgeColors(MemberTier tier, ThemeMode theme, const Palette& c) {
    const bool dark = theme == ThemeMode::Dark;
    switch (tier) {
    case MemberTier::SuperVipPlus:
        return dark
            ? BadgeColors{nvgRGBA(68, 48, 16, 245), nvgRGBA(96, 66, 20, 245), nvgRGBA(232, 180, 72, 230), nvgRGBA(255, 224, 140, 255)}
            : BadgeColors{nvgRGBA(252, 228, 164, 255), nvgRGBA(238, 194, 102, 255), nvgRGBA(206, 152, 46, 235), nvgRGBA(88, 50, 0, 255)};
    case MemberTier::SuperVip:
        return dark
            ? BadgeColors{nvgRGBA(61, 47, 21, 240), nvgRGBA(78, 58, 23, 240), nvgRGBA(212, 161, 60, 220), nvgRGBA(250, 215, 126, 255)}
            : BadgeColors{nvgRGBA(251, 232, 182, 255), nvgRGBA(240, 206, 126, 255), nvgRGBA(219, 170, 68, 225), nvgRGBA(97, 59, 0, 255)};
    case MemberTier::Vip:
        return dark
            ? BadgeColors{nvgRGBA(22, 47, 74, 240), nvgRGBA(28, 60, 94, 240), nvgRGBA(73, 148, 232, 220), nvgRGBA(133, 196, 255, 255)}
            : BadgeColors{nvgRGBA(225, 241, 255, 255), nvgRGBA(207, 231, 255, 255), nvgRGBA(116, 180, 250, 225), nvgRGBA(11, 86, 179, 255)};
    case MemberTier::Normal:
    case MemberTier::Unknown:
        return BadgeColors{c.tint, c.tint, withAlpha(c.line, 0.9f), c.sub};
    }
    return BadgeColors{c.tint, c.tint, withAlpha(c.line, 0.9f), c.sub};
}

BadgeColors vip88BadgeColors(ThemeMode theme) {
    return theme == ThemeMode::Dark
        ? BadgeColors{nvgRGBA(28, 23, 18, 248), nvgRGBA(48, 38, 26, 248), nvgRGBA(212, 168, 78, 230), nvgRGBA(250, 217, 134, 255)}
        : BadgeColors{nvgRGBA(37, 32, 27, 248), nvgRGBA(58, 49, 38, 248), nvgRGBA(201, 157, 70, 230), nvgRGBA(246, 210, 122, 255)};
}

float measurePillBadge(NVGcontext* vg, float fontSize, float padX, std::string_view label) {
    if (label.empty()) return 0.f;
    captionFont(vg, fontSize);
    return std::ceil(captionWidth(vg, label)) + padX * 2.f;
}

float drawPillBadge(NVGcontext* vg, float x, float y, float h, float fontSize, float padX,
                    std::string_view label, const BadgeColors& bc) {
    if (label.empty()) return 0.f;
    const float w = measurePillBadge(vg, fontSize, padX, label);
    const float r = h * 0.5f;
    const NVGpaint bg = nvgLinearGradient(vg, x, y, x + w, y + h, bc.bg0, bc.bg1);
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, w, h, r);
    nvgFillPaint(vg, bg);
    nvgFill(vg);
    nvgStrokeWidth(vg, 1.f);
    nvgStrokeColor(vg, bc.border);
    nvgStroke(vg);
    nvgSave(vg);
    captionFont(vg, fontSize);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, bc.text);
    nvgText(vg, x + w * 0.5f, y + h * 0.5f + 0.5f, label.data(), label.data() + label.size());
    nvgRestore(vg);
    return w;
}

void drawCircularAvatar(NVGcontext* vg, float cx, float cy, float radius,
                        int avatarTex, MemberTier tier, ThemeMode theme, const Palette& c) {
    const NVGpaint shadow = nvgRadialGradient(vg, cx, cy + 3.f, radius * 0.65f, radius + 6.f,
                                              nvgRGBA(0, 0, 0, theme == ThemeMode::Dark ? 72 : 34), nvgRGBA(0, 0, 0, 0));
    nvgBeginPath(vg);
    nvgCircle(vg, cx, cy + 3.f, radius + 6.f);
    nvgFillPaint(vg, shadow);
    nvgFill(vg);

    nvgBeginPath(vg);
    nvgCircle(vg, cx, cy, radius);
    nvgFillColor(vg, c.tint);
    nvgFill(vg);

    if (avatarTex > 0) {
        const NVGpaint img = nvgImagePattern(vg, cx - radius, cy - radius, radius * 2.f, radius * 2.f, 0.f, avatarTex, 1.f);
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, radius);
        nvgFillPaint(vg, img);
        nvgFill(vg);
    } else {
        const int sz = static_cast<int>(std::lround(radius * 1.06f));
        icon(vg, Glyph::Person, {static_cast<int>(std::lround(cx)) - sz / 2,
                                 static_cast<int>(std::lround(cy)) - sz / 2, sz, sz}, c.accent);
    }

    NVGcolor ring = withAlpha(c.line, 0.9f);
    float ringW = 1.5f;
    if (tier == MemberTier::SuperVip || tier == MemberTier::SuperVipPlus) {
        ring = theme == ThemeMode::Dark ? nvgRGBA(244, 198, 102, 225) : nvgRGBA(224, 168, 58, 225);
        ringW = 2.2f;
    } else if (tier == MemberTier::Vip) {
        ring = withAlpha(c.accent, 0.85f);
        ringW = 2.0f;
    }
    nvgBeginPath(vg);
    nvgCircle(vg, cx, cy, radius - 0.5f);
    nvgStrokeWidth(vg, ringW);
    nvgStrokeColor(vg, ring);
    nvgStroke(vg);
}

void personalSurface(NVGcontext* vg, const View& v, ThemeMode theme, const Palette& c,
                     float storageRatio, int avatarTex) {
    const auto* p = v.profile;
    const MemberTier tier = p ? p->memberTier : MemberTier::Unknown;
    constexpr Box profile{148, 146, 1090, 433};
    drawWiliShadow(vg, profile.x, profile.y, profile.w, profile.h, 12.f, 1.f, 16.f, 8.f,
                   theme == ThemeMode::Dark ? 0.30f : 0.12f);
    fill(vg, profile, c.surface, 12);
    outline(vg, profile, withAlpha(c.line, 0.7f), 1.f, 12);
    fill(vg, {821, 166, 1, 388}, c.line);

    drawCircularAvatar(vg, 210.f, 207.f, 34.f, avatarTex, tier, theme, c);

    // Nickname + inline compact VIP badge(s) right beside the nickname.
    const std::string_view nickRaw = p && !p->nickname.empty() ? std::string_view(p->nickname) : std::string_view("当前夸克账号");
    std::string inlineBadge;
    if (p && !p->memberBadge.empty()) {
        inlineBadge = p->memberBadge;
        if (p->memberLevel > 0) inlineBadge += " Lv." + std::to_string(p->memberLevel);
    }
    const bool showInline88 = p && p->vip88;
    constexpr float nickX = 262.f, nickCenterY = 194.f, rowMaxW = 527.f;
    const float wPrimary = measurePillBadge(vg, 13.f, 10.f, inlineBadge);
    const float w88 = showInline88 ? measurePillBadge(vg, 13.f, 9.f, "88VIP") : 0.f;
    float badgesW = wPrimary + (wPrimary > 0.f && w88 > 0.f ? 6.f : 0.f) + w88;
    const float nickMaxW = std::max(140.f, rowMaxW - (badgesW > 0.f ? badgesW + 12.f : 0.f));

    nvgSave(vg);
    captionFont(vg, 25.f);
    const std::string fittedNick = fittedText(vg, nickRaw, nickMaxW);
    const float nickW = captionWidth(vg, fittedNick);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, c.ink);
    if (!fittedNick.empty()) nvgText(vg, nickX, nickCenterY, fittedNick.data(), fittedNick.data() + fittedNick.size());
    nvgRestore(vg);

    if (badgesW > 0.f) {
        float bx = nickX + nickW + 12.f;
        const float by = nickCenterY - 12.f;
        if (wPrimary > 0.f) {
            bx += drawPillBadge(vg, bx, by, 24.f, 13.f, 10.f, inlineBadge, tierBadgeColors(tier, theme, c));
            if (w88 > 0.f) bx += 6.f;
        }
        if (w88 > 0.f) {
            drawPillBadge(vg, bx, by, 24.f, 13.f, 9.f, "88VIP", vip88BadgeColors(theme));
        }
    }

    std::string accountLine = "已登录夸克网盘账号";
    if (p && !p->accountTag.empty()) {
        const bool maskedId = p->accountTag.rfind("••••", 0) == 0;
        accountLine = (maskedId ? "账号 ID  " : "绑定账号  ") + p->accountTag;
    }
    caption(vg, {262, 216, 527, 28}, 16, c.sub, accountLine, NVG_ALIGN_LEFT, true);

    fill(vg, {177, 266, 612, 1}, c.line);
    drawWiliSectionBar(vg, 177.f, 297.f, 22.f, c.accent, 1.f);
    caption(vg, {191, 290, 440, 37}, 22, c.ink, "网盘空间");
    const auto usage = p && p->used ? cloud::humanSize(*p->used) : "—";
    const auto capacity = p && p->capacity ? cloud::humanSize(*p->capacity) : "—";
    caption(vg, {177, 336, 611, 32}, 21, c.sub, usage + " / " + capacity);
    fill(vg, {177, 382, 612, 10}, c.tint, 5);
    if (storageRatio > 0.002f) {
        const float barW = std::max(6.f, 612.f * clamp01(storageRatio));
        const NVGpaint grad = nvgLinearGradient(vg, 177.f, 382.f, 177.f + barW, 382.f, c.accent, c.focus);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, 177.f, 382.f, barW, 10.f, 5.f);
        nvgFillPaint(vg, grad);
        nvgFill(vg);
    }

    fill(vg, {177, 424, 612, 1}, c.line);
    drawWiliSectionBar(vg, 177.f, 449.f, 22.f, c.accent, 1.f);
    caption(vg, {191, 442, 440, 36}, 21, c.ink, "会员状态");
    const std::string_view tierTitle = p && !p->memberTitle.empty() ? std::string_view(p->memberTitle) :
                                       p && !p->membership.empty() ? std::string_view(p->membership) :
                                       v.working ? std::string_view("读取中…") : std::string_view("暂未返回");
    float mx = 177.f;
    mx += drawPillBadge(vg, mx, 486.f, 30.f, 16.f, 14.f, tierTitle, tierBadgeColors(tier, theme, c));
    if (p && p->memberLevel > 0) {
        mx += 8.f;
        mx += drawPillBadge(vg, mx, 488.f, 26.f, 14.f, 11.f, "Lv." + std::to_string(p->memberLevel),
                            tierBadgeColors(tier, theme, c));
    }
    if (p && p->vip88) {
        mx += 8.f;
        drawPillBadge(vg, mx, 488.f, 26.f, 14.f, 11.f, "88VIP", vip88BadgeColors(theme));
    }
    std::string memberDetail;
    if (p && !p->memberExpiry.empty()) memberDetail = p->memberExpiry;
    else if (p && tier == MemberTier::Normal) memberDetail = "当前为普通网盘空间与标准速率";
    else if (p && tier != MemberTier::Unknown) memberDetail = "会员权益生效中";
    if (!memberDetail.empty()) {
        caption(vg, {177, 524, 611, 28}, 15, c.sub, memberDetail, NVG_ALIGN_LEFT, true);
    }

    drawWiliSectionBar(vg, 852.f, 185.f, 22.f, c.accent, 1.f);
    caption(vg, {866, 176, 360, 42}, 22, c.ink, "登录与设备");
    caption(vg, {852, 239, 360, 35}, 19, c.accent, v.vaultPresent ? "已启用自动登录" : "登录记录尚未保存");
    caption(vg, {852, 287, 365, 36}, 17, c.sub, "退出应用会保留已保存的登录");
    caption(vg, {852, 329, 365, 36}, 17, c.sub, "退出登录会清除本机登录记录");
    caption(vg, {852, 388, 365, 36}, 17, c.sub, "播放与预览仅使用内存");
    borderedKey(vg, b::ProfileLogout, c, "Y", "退出登录", !v.working);
}

struct CoverTexSlot {
    std::string fid;
    std::uint64_t generation = 0;
    int tex = 0;
    std::uint64_t usedAt = 0;
};

int findCoverTex(const std::array<CoverTexSlot, 16>& pool, std::string_view fid) {
    for (const auto& s : pool) {
        if (s.tex > 0 && s.fid == fid) return s.tex;
    }
    return 0;
}

void drawPlayBadge(NVGcontext* vg, float cx, float cy) {
    nvgBeginPath(vg);
    nvgCircle(vg, cx, cy, 19.f);
    nvgFillColor(vg, nvgRGBA(10, 14, 22, 148));
    nvgFill(vg);
    nvgStrokeWidth(vg, 1.3f);
    nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 110));
    nvgStroke(vg);

    nvgBeginPath(vg);
    nvgMoveTo(vg, cx - 5.5f, cy - 8.f);
    nvgLineTo(vg, cx - 5.5f, cy + 8.f);
    nvgLineTo(vg, cx + 8.5f, cy);
    nvgClosePath(vg);
    nvgFillColor(vg, nvgRGBA(255, 255, 255, 238));
    nvgFill(vg);
}

void drawOverlayPill(NVGcontext* vg, float x, float y, float h, float fontSize,
                     std::string_view text, NVGcolor bg, NVGcolor fg, bool alignRight = false) {
    if (text.empty()) return;
    nvgSave(vg);
    captionFont(vg, fontSize);
    const float w = std::ceil(captionWidth(vg, text)) + 14.f;
    const float px = alignRight ? x - w : x;
    fillF(vg, px, y, w, h, bg, 5.f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, fg);
    nvgText(vg, px + w * 0.5f, y + h * 0.5f + 0.5f, text.data(), text.data() + text.size());
    nvgRestore(vg);
}

void recentSurface(NVGcontext* vg, const View& v, ThemeMode theme, const Palette& c,
                   std::uint64_t timeMs, const std::array<CoverTexSlot, 16>& coverPool,
                   float openHighlightY, float openThumbY) {
    namespace rl = recent_layout;
    const auto* feed = v.recent;
    const std::size_t videoCount = feed ? feed->videos.size() : 0;
    const std::size_t openCount = feed ? feed->opened.size() : 0;
    const bool contentFocus = v.browserFocus == BrowserFocus::Content && v.modal == Modal::None;

    // 1. Section header: 最近播放
    drawWiliSectionBar(vg, 148.f, 130.f, 20.f, c.accent, 1.f);
    caption(vg, {162, 126, 130, 28}, 20, c.ink, "最近播放");
    if (videoCount > 0) {
        caption(vg, {254, 127, 110, 26}, 14, c.sub, std::to_string(videoCount) + " 个视频");
        const std::string posText = std::to_string(std::min(v.recentVideoCursor + 1, videoCount)) + " / " +
                                    std::to_string(videoCount);
        caption(vg, {1040, 127, 198, 26}, 14, c.sub, posText, NVG_ALIGN_RIGHT);
    } else if (v.working) {
        drawWiliSpinner(vg, 266.f, 140.f, 18.f, timeMs, c.accent, 0.95f, false);
    }

    if (videoCount == 0) {
        const Box empty{148, 160, 1090, 202};
        drawWiliShadow(vg, empty.x, empty.y, empty.w, empty.h, 10.f, 1.f, 10.f, 6.f,
                       theme == ThemeMode::Dark ? 0.22f : 0.08f);
        fill(vg, empty, c.surface, 10);
        outline(vg, empty, withAlpha(c.line, 0.65f), 1.f, 10);
        if (v.working) {
            drawWiliSpinner(vg, static_cast<float>(empty.middle()), 236.f, 36.f, timeMs, c.accent, 1.f, false);
            caption(vg, {empty.x + 40, 272, empty.w - 80, 32}, 18, c.ink, "正在同步云端最近播放…", NVG_ALIGN_CENTER);
        } else {
            icon(vg, Glyph::Clock, {empty.middle() - 18, 204, 36, 36}, c.accent);
            caption(vg, {empty.x + 40, 250, empty.w - 80, 32}, 19, c.ink, "暂无最近播放记录", NVG_ALIGN_CENTER);
            caption(vg, {empty.x + 40, 286, empty.w - 80, 26}, 15, c.sub,
                    "在网盘播放视频后会自动同步云端进度并显示在这里", NVG_ALIGN_CENTER);
        }
    } else {
        for (int idx = 0; idx < rl::CardCount; ++idx) {
            const auto pos = v.recentVideoTop + static_cast<std::size_t>(idx);
            if (pos >= videoCount) break;
            const auto& item = feed->videos[pos];
            const Box card = rl::videoCard(idx);
            const bool focused = contentFocus && v.recentArea == RecentArea::Videos && pos == v.recentVideoCursor;

            drawWiliShadow(vg, static_cast<float>(card.x), static_cast<float>(card.y),
                           static_cast<float>(card.w), static_cast<float>(card.h),
                           10.f, 1.f, focused ? 16.f : 10.f, focused ? 8.f : 5.f,
                           theme == ThemeMode::Dark ? 0.30f : (focused ? 0.16f : 0.09f));
            fill(vg, card, c.surface, 10);
            if (focused) {
                drawWiliHighlight(vg, static_cast<float>(card.x - 1), static_cast<float>(card.y - 1),
                                  static_cast<float>(card.w + 2), static_cast<float>(card.h + 2),
                                  theme, 11.f, timeMs, 1.f, true, 3.2f);
            } else {
                outline(vg, card, withAlpha(c.line, 0.72f), 1.f, 10);
            }

            const Box thumb{card.x + 1, card.y + 1, card.w - 2, rl::ThumbH};
            const int tex = findCoverTex(coverPool, item.entry.id);
            nvgSave(vg);
            nvgBeginPath(vg);
            nvgRoundedRectVarying(vg, static_cast<float>(thumb.x), static_cast<float>(thumb.y),
                                  static_cast<float>(thumb.w), static_cast<float>(thumb.h), 9.f, 9.f, 0.f, 0.f);
            if (tex > 0) {
                const NVGpaint img = nvgImagePattern(vg, static_cast<float>(thumb.x), static_cast<float>(thumb.y),
                                                     static_cast<float>(thumb.w), static_cast<float>(thumb.h),
                                                     0.f, tex, item.deleted ? 0.45f : 1.f);
                nvgFillPaint(vg, img);
                nvgFill(vg);
            } else {
                const NVGpaint bg = nvgLinearGradient(
                    vg, static_cast<float>(thumb.x), static_cast<float>(thumb.y),
                    static_cast<float>(thumb.right()), static_cast<float>(thumb.bottom()),
                    theme == ThemeMode::Dark ? nvgRGBA(24, 34, 52, 255) : nvgRGBA(33, 47, 68, 255),
                    theme == ThemeMode::Dark ? nvgRGBA(16, 22, 34, 255) : nvgRGBA(21, 30, 44, 255));
                nvgFillPaint(vg, bg);
                nvgFill(vg);
            }

            // Subtle bottom readability gradient over thumbnail.
            const NVGpaint scrim = nvgLinearGradient(
                vg, static_cast<float>(thumb.x), static_cast<float>(thumb.bottom() - 48),
                static_cast<float>(thumb.x), static_cast<float>(thumb.bottom()),
                nvgRGBA(0, 0, 0, 0), nvgRGBA(0, 0, 0, 165));
            nvgBeginPath(vg);
            nvgRect(vg, static_cast<float>(thumb.x), static_cast<float>(thumb.bottom() - 48),
                    static_cast<float>(thumb.w), 48.f);
            nvgFillPaint(vg, scrim);
            nvgFill(vg);
            nvgRestore(vg);

            // Centered play glyph (or subtle spinner while cover is fetching).
            if (!item.deleted) {
                drawPlayBadge(vg, static_cast<float>(thumb.middle()), static_cast<float>(thumb.y + thumb.h / 2));
                if (tex <= 0 && v.recentLoadingCovers && !item.entry.thumbnail.empty()) {
                    drawWiliSpinner(vg, static_cast<float>(thumb.right() - 18), static_cast<float>(thumb.y + 18),
                                    14.f, timeMs, nvgRGBA(255, 255, 255, 200), 0.9f, false);
                }
            }

            // Top-left progress pill (matches official Quark "已观看90%").
            const int pct = item.watchPercent();
            std::string badgeText;
            NVGcolor badgeBg = nvgRGBA(12, 16, 24, 195);
            NVGcolor badgeFg = nvgRGBA(255, 255, 255, 245);
            if (item.deleted) {
                badgeText = "文件已失效";
                badgeBg = nvgRGBA(185, 38, 46, 225);
            } else if (pct >= 98) {
                badgeText = "已看完";
            } else if (pct > 0) {
                badgeText = "已观看" + std::to_string(pct) + "%";
            } else {
                badgeText = "未观看";
            }
            drawOverlayPill(vg, static_cast<float>(thumb.x + 8), static_cast<float>(thumb.y + 8),
                            22.f, 12.5f, badgeText, badgeBg, badgeFg, false);

            // Bottom-right duration pill (matches official Quark "00:45:36").
            if (item.durationSec > 0) {
                drawOverlayPill(vg, static_cast<float>(thumb.right() - 8), static_cast<float>(thumb.bottom() - 28),
                                20.f, 12.f, formatDurationHms(item.durationSec),
                                nvgRGBA(10, 14, 22, 198), nvgRGBA(255, 255, 255, 242), true);
            }

            // Bottom progress strip along thumbnail edge.
            if (!item.deleted && pct > 0) {
                const float barY = static_cast<float>(thumb.bottom() - 3);
                fillF(vg, static_cast<float>(thumb.x), barY, static_cast<float>(thumb.w), 3.f,
                      nvgRGBA(255, 255, 255, 64));
                fillF(vg, static_cast<float>(thumb.x), barY,
                      static_cast<float>(thumb.w) * (static_cast<float>(pct) / 100.f), 3.f, c.accent);
            }

            // Card title & location/series metadata.
            caption(vg, {card.x + 10, card.y + rl::ThumbH + 6, card.w - 20, 26},
                    15, item.deleted ? c.sub : c.ink, item.entry.name, NVG_ALIGN_LEFT, true);
            const std::string sub = item.isSeries && !item.seriesName.empty()
                ? ("合辑 · " + item.seriesName)
                : ("位置 · " + (item.pdirName.empty() ? std::string("全部文件") : item.pdirName));
            caption(vg, {card.x + 10, card.y + rl::ThumbH + 33, card.w - 20, 22},
                    13, c.sub, sub, NVG_ALIGN_LEFT, true);
        }
    }

    // 2. Section header: 最近打开
    drawWiliSectionBar(vg, 148.f, 388.f, 20.f, c.accent, 1.f);
    caption(vg, {162, 384, 130, 28}, 20, c.ink, "最近打开");
    if (openCount > 0) {
        caption(vg, {254, 385, 110, 26}, 14, c.sub, std::to_string(openCount) + " 项");
        caption(vg, {840, 385, 398, 26}, 14, c.sub, "↑ ↓ 切换区域与列表 · A 直接打开", NVG_ALIGN_RIGHT);
    }

    // Elevated container for 最近打开 list.
    drawWiliShadow(vg, static_cast<float>(rl::OpenPanel.x), static_cast<float>(rl::OpenPanel.y),
                   static_cast<float>(rl::OpenPanel.w), static_cast<float>(rl::OpenPanel.h),
                   10.f, 1.f, 10.f, 6.f, theme == ThemeMode::Dark ? 0.20f : 0.08f);
    fill(vg, rl::OpenPanel, c.surface, 10);
    outline(vg, rl::OpenPanel, withAlpha(c.line, 0.65f), 1.f, 10);

    if (openCount == 0) {
        caption(vg, rl::OpenPanel, 16, c.sub,
                v.working ? "正在同步最近打开记录…" : "暂无最近打开记录", NVG_ALIGN_CENTER);
    } else {
        if (v.recentOpenCursor >= v.recentOpenTop &&
            v.recentOpenCursor < v.recentOpenTop + rl::OpenCount &&
            v.recentOpenCursor < openCount) {
            const auto targetRow = rl::openRow(static_cast<int>(v.recentOpenCursor - v.recentOpenTop));
            const float ry = openHighlightY >= 0.f ? openHighlightY : static_cast<float>(targetRow.y);
            if (contentFocus && v.recentArea == RecentArea::Opened) {
                drawWiliHighlight(vg, static_cast<float>(targetRow.x + 2), ry + 2.f,
                                  static_cast<float>(targetRow.w - 5), static_cast<float>(targetRow.h - 4),
                                  theme, 8.f, timeMs, 1.f, true, 3.0f);
            } else if (v.recentArea == RecentArea::Opened) {
                fillF(vg, static_cast<float>(targetRow.x + 2), ry + 2.f,
                      static_cast<float>(targetRow.w - 5), static_cast<float>(targetRow.h - 4),
                      c.tint, 8.f);
            }
        }

        for (int idx = 0; idx < rl::OpenCount; ++idx) {
            const auto pos = v.recentOpenTop + static_cast<std::size_t>(idx);
            if (pos >= openCount) break;
            const auto& item = feed->opened[pos];
            const Box r = rl::openRow(idx);
            const bool cur = v.recentArea == RecentArea::Opened && pos == v.recentOpenCursor;
            if (!cur && idx + 1 < rl::OpenCount && pos + 1 < openCount) {
                fill(vg, {r.x + 12, r.bottom() - 1, r.w - 24, 1}, withAlpha(c.line, 0.6f));
            }
            nvgSave(vg);
            nvgTranslate(vg, static_cast<float>(r.x + 16), static_cast<float>(r.y + 9));
            nvgScale(vg, 0.88f, 0.88f);
            fileIcon(vg, fileAppearance(item.entry), 0, 0);
            nvgRestore(vg);

            caption(vg, {r.x + 54, r.y, 498, r.h}, 17, item.deleted ? c.sub : c.ink,
                    item.entry.name, NVG_ALIGN_LEFT, true);

            const std::string loc = item.pdirName.empty() ? "全部文件" : ("位置·" + item.pdirName);
            caption(vg, {r.x + 562, r.y, 178, r.h}, 14, c.sub, loc, NVG_ALIGN_LEFT, true);

            const std::string prog = item.progressLabel();
            if (!prog.empty()) {
                const NVGcolor pcol = item.deleted ? c.danger : c.accent;
                const BadgeColors bc{withAlpha(pcol, 0.14f), withAlpha(pcol, 0.20f),
                                     withAlpha(pcol, 0.55f), pcol};
                const float pw = std::min(148.f, measurePillBadge(vg, 13.f, 9.f, prog));
                drawPillBadge(vg, static_cast<float>(r.x + 750), static_cast<float>(r.y + 10),
                              25.f, 13.f, 9.f, prog, bc);
                (void)pw;
            }

            const std::string ts = item.eventTime ? formatModifiedTime(item.eventTime) : "—";
            caption(vg, {r.right() - 182, r.y, 164, r.h}, 14, c.sub, ts, NVG_ALIGN_RIGHT);
        }

        if (openCount > rl::OpenCount) {
            const int trackH = rl::OpenPanel.h - 8;
            const int thumbH = std::max(24, trackH * rl::OpenCount / static_cast<int>(openCount));
            fill(vg, {1249, rl::OpenY + 4, 4, trackH}, c.line, 2);
            fillF(vg, 1249.f, rl::OpenY + 4.f + openThumbY, 4.f, static_cast<float>(thumbH), c.accent, 2.f);
        }
    }
}

std::string status(const View& v) {
    if (v.working) return v.cancelling ? "正在取消…" : v.busyLabel.empty() ? "正在读取…" : v.busyLabel;
    if (!v.notice.empty()) return v.notice;
    if (v.screen == Screen::Profile) return "仅显示当前账号的信息";
    if (v.screen == Screen::Recent) {
        if (!v.recent) return "正在准备最近记录…";
        if (!v.recent->syncNotice.empty()) return v.recent->syncNotice;
        return v.recent->cloudSynced
            ? "已同步夸克云端最近记录 · 封面与文件状态已自动刷新"
            : "当前显示本机缓存记录 · 按 X 重新同步云端";
    }
    if (!v.page) return {};
    const auto size = v.page->entries.size();
    const auto total = v.page->total ? "共 " + std::to_string(*v.page->total) + " 项" :
                                      "本页 " + std::to_string(size) + " 项";
    return size && v.cursor < size ? total + "  ·  本页选中 " + std::to_string(v.cursor + 1) + " / " +
                                    std::to_string(size) : total;
}

}

struct BrowserView::Impl {
    explicit Impl(ThemeMode mode) : theme(mode), color(chromeColors(mode)) {}
    ThemeMode theme;
    Palette color;
    const qdnx::View* state = nullptr;
    TextCell *title = nullptr, *path = nullptr, *notice = nullptr;
    std::array<FileRow*, Visible> rows{};
    bool shown = false;
    FrameClock clock{};
    float tabPillY = static_cast<float>(b::FilesTab.y);
    float rowHighlightY = -1.f;
    float scrollThumbY = 0.f;
    float recentOpenHighlightY = -1.f;
    float recentOpenThumbY = 0.f;
    float storageRatio = 0.f;
    Screen lastScreen = Screen::Files;
    NVGcontext* avatarVg = nullptr;
    int avatarTex = 0;
    std::uint64_t avatarGen = 0;
    NVGcontext* coverVg = nullptr;
    std::array<CoverTexSlot, 16> covers{};
    std::uint64_t coverTick = 0;

    void clearCovers(NVGcontext* vg) {
        if (vg && coverVg == vg) {
            for (auto& s : covers) {
                if (s.tex > 0) nvgDeleteImage(vg, s.tex);
            }
        }
        for (auto& s : covers) s = {};
        coverVg = nullptr;
    }
};

BrowserView::BrowserView(ThemeMode theme) : impl_(std::make_unique<Impl>(theme)) {
    const auto& c = impl_->color;
    impl_->title = addLabel(*this, {b::ContentX, 18, 620, 53}, 34, c.ink);
    impl_->path = addLabel(*this, {b::ContentX, 76, 620, 29}, 17, c.sub);
    for (int i = 0; i < Visible; ++i) {
        auto* r = new FileRow(c);
        place(*this, r, b::row(i));
        impl_->rows[static_cast<std::size_t>(i)] = r;
    }
    impl_->notice = addLabel(*this, {b::ContentX, 602, 725, 44}, 17, c.sub);
    setVisibility(brls::Visibility::INVISIBLE);
}

BrowserView::~BrowserView() {
    if (impl_) {
        if (impl_->avatarVg && impl_->avatarTex > 0) {
            nvgDeleteImage(impl_->avatarVg, impl_->avatarTex);
            impl_->avatarTex = 0;
        }
        impl_->clearCovers(impl_->coverVg);
    }
}

void BrowserView::setTheme(ThemeMode theme) {
    auto& i = *impl_;
    i.theme = theme;
    i.color = chromeColors(theme);
    i.title->setTextColor(i.color.ink);
    i.path->setTextColor(i.color.sub);
    for (auto* row : i.rows) row->setPalette(i.color);
}

void BrowserView::bind(const qdnx::View& v) {
    auto& i = *impl_;
    const bool visible = showsNativeBrowser(v);
    if (i.shown != visible) {
        i.shown = visible;
        setVisibility(visible ? brls::Visibility::VISIBLE : brls::Visibility::INVISIBLE);
        if (visible) i.clock.reset();
    }
    i.state = visible ? &v : nullptr;
    if (!visible) return;
    const bool files = v.screen == Screen::Files;
    const bool recent = v.screen == Screen::Recent;
    if (i.lastScreen != v.screen) {
        i.lastScreen = v.screen;
        if (v.screen == Screen::Profile) i.storageRatio = 0.f;
        else if (v.screen == Screen::Recent) i.recentOpenHighlightY = -1.f;
        else i.rowHighlightY = -1.f;
    }
    i.title->setText(files ? (v.folder.empty() ? "全部文件" : v.folder) :
                     recent ? "最近" : "个人信息");
    i.path->setText(files ? (v.breadcrumb.empty() ? "夸克网盘  /  全部文件" : v.breadcrumb) :
                    recent ? "夸克网盘  /  最近播放与最近打开" : "夸克网盘  /  账号");
    for (std::size_t n = 0; n < i.rows.size(); ++n) {
        const auto ix = v.top + n;
        const auto* entry = files && v.page && ix < v.page->entries.size() ? &v.page->entries[ix] : nullptr;
        const bool current = ix == v.cursor;
        i.rows[n]->bind(entry, current, current && v.browserFocus == BrowserFocus::Content && v.modal == Modal::None);
    }
    i.notice->setText(status(v));
    i.notice->setTextColor(v.working ? i.color.accent : v.notice.empty() ? i.color.sub :
                          v.success ? i.color.success : i.color.danger);
}

void BrowserView::draw(NVGcontext* vg, float x, float y, float w, float h, brls::Style style, brls::FrameContext* ctx) {
    auto& i = *impl_;
    const auto* v = i.state;
    if (!v) return;
    const auto timeMs = static_cast<std::uint64_t>(clockUs() / 1000);
    const float dt = i.clock.tick(timeMs);

    // Sync profile avatar texture with NVG context (free on logout / refresh / context swap).
    if (i.avatarVg && i.avatarVg != vg) {
        i.avatarTex = 0;
        i.avatarGen = 0;
        i.avatarVg = nullptr;
    }
    const AvatarImage* av = v->profile && v->profile->avatar.width > 0 && v->profile->avatar.height > 0 &&
                            !v->profile->avatar.rgba.empty() ? &v->profile->avatar : nullptr;
    if (!av) {
        if (i.avatarTex > 0) {
            nvgDeleteImage(vg, i.avatarTex);
            i.avatarTex = 0;
            i.avatarGen = 0;
        }
    } else if (i.avatarTex <= 0 || i.avatarGen != av->generation) {
        if (i.avatarTex > 0) nvgDeleteImage(vg, i.avatarTex);
        i.avatarTex = nvgCreateImageRGBA(vg, av->width, av->height, 0, av->rgba.data());
        i.avatarVg = vg;
        i.avatarGen = i.avatarTex > 0 ? av->generation : 0;
    }

    // Sync bounded 16-slot NanoVG cover texture cache for Recent screen.
    if (i.coverVg && i.coverVg != vg) {
        for (auto& s : i.covers) s = {};
        i.coverVg = nullptr;
    }
    if (!v->recent || v->recent->covers.empty()) {
        if (i.coverVg) i.clearCovers(vg);
    } else {
        ++i.coverTick;
        for (const auto& cov : v->recent->covers) {
            if (cov.width <= 0 || cov.height <= 0 || cov.rgba.empty()) continue;
            int found = -1, freeIdx = -1, lruIdx = 0;
            std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
            for (int idx = 0; idx < static_cast<int>(i.covers.size()); ++idx) {
                const auto& slot = i.covers[static_cast<std::size_t>(idx)];
                if (slot.tex > 0 && slot.fid == cov.fid) { found = idx; break; }
                if (slot.tex <= 0 && freeIdx < 0) freeIdx = idx;
                if (slot.usedAt < oldest) { oldest = slot.usedAt; lruIdx = idx; }
            }
            if (found >= 0) {
                auto& slot = i.covers[static_cast<std::size_t>(found)];
                if (slot.generation != cov.generation) {
                    nvgDeleteImage(vg, slot.tex);
                    slot.tex = nvgCreateImageRGBA(vg, cov.width, cov.height, 0, cov.rgba.data());
                    slot.generation = slot.tex > 0 ? cov.generation : 0;
                    i.coverVg = vg;
                }
                slot.usedAt = i.coverTick;
            } else {
                const int target = freeIdx >= 0 ? freeIdx : lruIdx;
                auto& slot = i.covers[static_cast<std::size_t>(target)];
                if (slot.tex > 0) nvgDeleteImage(vg, slot.tex);
                slot.fid = cov.fid;
                slot.tex = nvgCreateImageRGBA(vg, cov.width, cov.height, 0, cov.rgba.data());
                slot.generation = slot.tex > 0 ? cov.generation : 0;
                slot.usedAt = i.coverTick;
                i.coverVg = vg;
            }
        }
    }

    // Smoothly glide sidebar indicator pill.
    const float targetTabY = static_cast<float>(
        v->screen == Screen::Files ? b::FilesTab.y :
        v->screen == Screen::Recent ? b::RecentTab.y : b::ProfileTab.y);
    i.tabPillY = approach(i.tabPillY, targetTabY, dt, 45.f);

    // Smoothly glide file list focus highlight & scrollbar thumb.
    if (v->screen == Screen::Files && v->page && !v->page->entries.empty()) {
        if (v->cursor >= v->top && v->cursor < v->top + Visible && v->cursor < v->page->entries.size()) {
            const float targetRowY = static_cast<float>(b::row(static_cast<int>(v->cursor - v->top)).y);
            i.rowHighlightY = i.rowHighlightY < 0.f ? targetRowY : approach(i.rowHighlightY, targetRowY, dt, 38.f);
        }
        if (v->page->entries.size() > Visible) {
            const int height = b::rows(Visible).h - 8;
            const auto size = v->page->entries.size();
            const auto thumb = std::max(27, height * Visible / static_cast<int>(size));
            const float targetThumbY = static_cast<float>((height - thumb) * std::min(size - Visible, v->top) / (size - Visible));
            i.scrollThumbY = approach(i.scrollThumbY, targetThumbY, dt, 48.f);
        }
    } else {
        i.rowHighlightY = -1.f;
    }

    // Smoothly glide Recent Opened list focus highlight & scrollbar thumb.
    if (v->screen == Screen::Recent && v->recent && !v->recent->opened.empty()) {
        namespace rl = recent_layout;
        const auto openSize = v->recent->opened.size();
        if (v->recentOpenCursor >= v->recentOpenTop &&
            v->recentOpenCursor < v->recentOpenTop + rl::OpenCount &&
            v->recentOpenCursor < openSize) {
            const float targetY = static_cast<float>(rl::openRow(static_cast<int>(v->recentOpenCursor - v->recentOpenTop)).y);
            i.recentOpenHighlightY = i.recentOpenHighlightY < 0.f ? targetY : approach(i.recentOpenHighlightY, targetY, dt, 38.f);
        }
        if (openSize > rl::OpenCount) {
            const int trackH = rl::OpenPanel.h - 8;
            const int thumbH = std::max(24, trackH * rl::OpenCount / static_cast<int>(openSize));
            const float targetThumb = static_cast<float>((trackH - thumbH) *
                std::min(openSize - rl::OpenCount, v->recentOpenTop) / (openSize - rl::OpenCount));
            i.recentOpenThumbY = approach(i.recentOpenThumbY, targetThumb, dt, 48.f);
        }
    } else {
        i.recentOpenHighlightY = -1.f;
    }

    // Smoothly animate Profile storage bar fill.
    if (v->screen == Screen::Profile) {
        float targetStorage = 0.f;
        if (v->profile && v->profile->used && *v->profile->used && v->profile->capacity && *v->profile->capacity)
            targetStorage = static_cast<float>(std::min(1., static_cast<double>(*v->profile->used) / *v->profile->capacity));
        i.storageRatio = approach(i.storageRatio, targetStorage, dt, 100.f);
    }

    const auto& c = i.color;
    topAndRail(vg, *v, i.theme, c, timeMs, i.tabPillY);
    if (v->screen == Screen::Files) filesSurface(vg, *v, i.theme, c, timeMs, i.rowHighlightY, i.scrollThumbY);
    else if (v->screen == Screen::Recent) recentSurface(vg, *v, i.theme, c, timeMs, i.covers, i.recentOpenHighlightY, i.recentOpenThumbY);
    else personalSurface(vg, *v, i.theme, c, i.storageRatio, i.avatarTex);
    footer(vg, *v, c, timeMs);
    brls::Box::draw(vg, x, y, w, h, style, ctx);
}

void BrowserDialog::reset() {
    modal_ = Modal::None;
    animModal_ = Modal::None;
    name_.clear();
    rows_.clear();
    firstRow_ = 0;
    openAnim_ = 0.f;
    meterRatio_ = 0.f;
    clock_.reset();
}

void BrowserDialog::scroll(Modal modal, int lines) {
    if (modal_ == modal) firstRow_ = name_dialog_layout::scrollTop(firstRow_, static_cast<int>(rows_.size()), lines);
}

void BrowserDialog::draw(NVGcontext* vg, const View& v, ThemeMode theme, std::uint64_t timeMs) {
    namespace name = name_dialog_layout;
    if (!timeMs) timeMs = static_cast<std::uint64_t>(clockUs() / 1000);
    const bool fullName = showsFileNameDialog(v);
    if (!fullName && modal_ != Modal::None) {
        modal_ = Modal::None;
        name_.clear();
        rows_.clear();
        firstRow_ = 0;
    }
    using namespace layout;
    const bool opening = v.modal == Modal::MediaOpening, logout = v.modal == Modal::Logout;
    const bool downloading = v.modal == Modal::Downloading, sorting = v.modal == Modal::Sort;
    const bool clearRecent = v.modal == Modal::ClearRecentVideos;
    const bool removeRecent = v.modal == Modal::RemoveRecentItem;
    if (!fullName && !opening && !logout && !downloading && !sorting && !clearRecent && !removeRecent) {
        animModal_ = Modal::None;
        openAnim_ = 0.f;
        meterRatio_ = 0.f;
        return;
    }

    const float dt = clock_.tick(timeMs);
    if (animModal_ != v.modal) {
        animModal_ = v.modal;
        openAnim_ = 0.f;
        meterRatio_ = 0.f;
    }
    openAnim_ = stepLinear(openAnim_, 1.f, dt, 180.f);
    const float ease = easeOutCubic(openAnim_);

    const auto c = chromeColors(theme);
    const auto* entry = selected(v);
    const auto kind = (v.screen == Screen::Files && entry) ? previewKind(*entry) : v.mediaKind;
    const bool video = kind == PreviewKind::Video, music = kind == PreviewKind::Audio;

    // Borealis backdrop fade-in.
    fill(vg, Canvas, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));

    // Smooth wiliwili modal entrance (subtle zoom + upward settle).
    nvgSave(vg);
    const float scale = 0.96f + 0.04f * ease;
    const float liftY = 14.f * (1.f - ease);
    nvgTranslate(vg, Width * 0.5f, Height * 0.5f + liftY);
    nvgScale(vg, scale, scale);
    nvgTranslate(vg, -Width * 0.5f, -Height * 0.5f);

    if (sorting) {
        namespace sd = sort_dialog_layout;
        drawWiliShadow(vg, sd::Panel.x, sd::Panel.y, sd::Panel.w, sd::Panel.h, 14.f, ease, 22.f, 14.f, 0.36f);
        fill(vg, sd::Panel, withAlpha(c.surface, ease), 14);
        outline(vg, sd::Panel, withAlpha(c.line, ease), 1, 14);
        drawWiliSectionBar(vg, static_cast<float>(sd::Title.x), static_cast<float>(sd::Title.y + 10), 24.f, c.accent, ease);
        caption(vg, {sd::Title.x + 14, sd::Title.y, sd::Title.w - 14, sd::Title.h}, 26,
                withAlpha(c.ink, ease), "排序方式");
        const std::string subtitle = std::string("文件夹始终置顶 · 当前：") +
            sortFieldLabel(v.fileSort.field) + (v.fileSort.order == SortOrder::Desc ? " 降序 ↓" : " 升序 ↑");
        caption(vg, sd::Subtitle, 15, withAlpha(c.sub, ease), subtitle, NVG_ALIGN_LEFT, true);
        fill(vg, sd::Divider, withAlpha(c.line, ease));

        static constexpr const char* Hints[4] = {
            "按最后修改时间", "按文件名称顺序", "按文件体积大小", "按文件格式分类"
        };
        for (int idx = 0; idx < sd::Count; ++idx) {
            const Box r = sd::row(idx);
            const auto field = static_cast<SortField>(idx);
            const bool focused = v.sortFocus == idx;
            const bool active = v.fileSort.field == field;
            fill(vg, r, withAlpha(focused ? c.tint : c.canvas, ease), 9);
            if (focused) {
                drawWiliHighlight(vg, static_cast<float>(r.x), static_cast<float>(r.y),
                                  static_cast<float>(r.w), static_cast<float>(r.h),
                                  theme, 9.f, timeMs, ease, true, 2.8f);
            } else {
                outline(vg, r, withAlpha(c.line, 0.65f * ease), 1.f, 9);
            }
            caption(vg, {r.x + 16, r.y + 5, 180, 26}, 19,
                    withAlpha(active || focused ? c.ink : c.sub, ease), sortFieldLabel(field));
            caption(vg, {r.x + 16, r.y + 29, 220, 18}, 13, withAlpha(c.sub, ease), Hints[idx]);
            if (active) {
                const std::string tag = v.fileSort.order == SortOrder::Desc ? "当前 · 降序 ↓" : "当前 · 升序 ↑";
                const BadgeColors bc{withAlpha(c.accent, 0.16f * ease), withAlpha(c.accent, 0.24f * ease),
                                     withAlpha(c.accent, 0.72f * ease), withAlpha(c.accent, ease)};
                const float pw = measurePillBadge(vg, 14.f, 12.f, tag);
                drawPillBadge(vg, static_cast<float>(r.right() - 14) - pw, static_cast<float>(r.y + 12),
                              28.f, 14.f, 12.f, tag, bc);
            } else {
                const char* def = defaultSortOrder(field) == SortOrder::Desc ? "默认降序 ↓" : "默认升序 ↑";
                caption(vg, {r.right() - 150, r.y, 134, r.h}, 14, withAlpha(c.sub, ease), def, NVG_ALIGN_RIGHT);
            }
        }

        const bool sameAsActive = static_cast<SortField>(std::clamp(v.sortFocus, 0, sd::Count - 1)) == v.fileSort.field;
        borderedKey(vg, sd::Back, c, "B", "返回", true, ease);
        borderedKey(vg, sd::Flip, c, "X", "切换升降序", true, ease);
        key(vg, sd::Apply, c, "A", sameAsActive ? "翻转顺序" : "应用排序", true, true, ease);
        nvgRestore(vg);
        return;
    }

    if (fullName) {
        const bool saving = v.modal == Modal::Save;
        drawWiliShadow(vg, name::Panel.x, name::Panel.y, name::Panel.w, name::Panel.h, 14.f, ease, 22.f, 14.f, 0.36f);
        fill(vg, name::Panel, withAlpha(c.surface, ease), 14);
        outline(vg, name::Panel, withAlpha(c.line, ease), 1, 14);
        drawWiliSectionBar(vg, static_cast<float>(name::Title.x), static_cast<float>(name::Title.y + 13), 26.f, c.accent, ease);
        caption(vg, {name::Title.x + 14, name::Title.y, name::Title.w - 14, name::Title.h}, 28,
                withAlpha(c.ink, ease), saving ? "下载文件" : "文件操作");
        fill(vg, name::Divider, withAlpha(c.line, ease));
        fill(vg, name::NamePanel, withAlpha(c.canvas, ease), 9);
        const std::string_view filename = entry ? std::string_view(entry->name) : std::string_view{};
        nvgSave(vg);
        const auto font = captionFont(vg, 21.f);
        const auto window = brls::Application::windowWidth;
        if (modal_ != v.modal || name_ != filename || font_ != font || window_ != window) {
            if (modal_ != v.modal || name_ != filename) firstRow_ = 0;
            modal_ = v.modal;
            name_.assign(filename);
            font_ = font;
            window_ = window;
            rows_ = wrapLabel(name_, name::Name.w - 4, [&](std::string_view s) { return captionWidth(vg, s); });
            firstRow_ = name::scrollTop(firstRow_, static_cast<int>(rows_.size()), 0);
        }
        nvgIntersectScissor(vg, name::Name.x, name::Name.y, name::Name.w, name::Name.h);
        nvgFillColor(vg, withAlpha(c.ink, ease));
        const int total = static_cast<int>(rows_.size());
        const int end = std::min(firstRow_ + name::VisibleLines, total);
        for (int i = firstRow_; i < end; ++i) {
            const auto& line = rows_[i];
            const int y = name::Name.y + (i - firstRow_) * name::LineHeight + name::LineHeight / 2;
            nvgText(vg, name::Name.x + 2, y, line.data(), line.data() + line.size());
        }
        nvgRestore(vg);
        if (entry) fileIcon(vg, fileAppearance(*entry), name::NamePanel.x + 14, name::Name.y + 1);
        if (const int max = name::lastTop(total); max > 0) {
            const Box track{name::Name.right() + 10, name::Name.y, 4, name::Name.h};
            const int thumb = std::max(22, track.h * name::VisibleLines / total);
            fill(vg, track, withAlpha(c.line, ease), 2);
            fill(vg, {track.x, track.y + (track.h - thumb) * firstRow_ / max, track.w, thumb}, withAlpha(c.accent, ease), 2);
            caption(vg, name::ScrollHint, 16, withAlpha(c.sub, ease), "↑ ↓ 或滑动查看完整名称", NVG_ALIGN_RIGHT);
        }
        caption(vg, name::Detail, 17, withAlpha(c.sub, ease), saving ? "保存到 SD 卡 · switch / QuarkDriveNX / downloads" :
                                                                      "在线播放和预览只使用内存");
        borderedKey(vg, name::Back, c, "B", "返回", true, ease);
        if (saving) {
            key(vg, name::Save, c, "A", "开始下载", true, true, ease);
            drawWiliHighlight(vg, name::Save.x - 1.f, name::Save.y - 1.f, name::Save.w + 2.f, name::Save.h + 2.f,
                              theme, 9.f, timeMs, ease, false, 2.8f);
        } else {
            borderedKey(vg, name::Download, c, "X", "下载到 SD", true, ease);
            key(vg, name::Play, c, "A", video ? "在线播放" : music ? "播放音乐" :
                kind == PreviewKind::Pdf ? "预览 PDF" : isOffice(kind) ? "查看内容" : "预览", true, true, ease);
            drawWiliHighlight(vg, name::Play.x - 1.f, name::Play.y - 1.f, name::Play.w + 2.f, name::Play.h + 2.f,
                              theme, 9.f, timeMs, ease, false, 2.8f);
        }
        nvgRestore(vg);
        return;
    }

    drawWiliShadow(vg, Dialog.x, Dialog.y, Dialog.w, Dialog.h, 14.f, ease, 22.f, 14.f, 0.36f);
    fill(vg, Dialog, withAlpha(c.surface, ease), 14);
    outline(vg, Dialog, withAlpha(c.line, ease), 1, 14);
    const auto* title = logout ? "退出登录" :
                        clearRecent ? "清空最近播放" :
                        removeRecent ? "移除最近记录" :
                        opening ? (playable(kind) ? "正在加载" : "正在打开预览") : "正在下载";
    drawWiliSectionBar(vg, 363.f, 224.f, 26.f, c.accent, ease);
    caption(vg, {377, 211, 540, 53}, 28, withAlpha(c.ink, ease), title);
    fill(vg, {363, 275, 554, 1}, withAlpha(c.line, ease));

    if (logout || clearRecent || removeRecent) {
        if (logout) {
            caption(vg, {363, 302, 554, 40}, 21, withAlpha(c.ink, ease), "退出后会清除本机登录记录。");
            caption(vg, {363, 357, 554, 42}, 17, withAlpha(c.sub, ease), "只想关闭应用，请按 +，无需退出登录。");
        } else if (clearRecent) {
            caption(vg, {363, 302, 554, 40}, 21, withAlpha(c.ink, ease), "确定清空云端和本机的「最近播放」记录？");
            caption(vg, {363, 357, 554, 42}, 17, withAlpha(c.sub, ease), "仅清除观看记录，不会删除网盘中的视频原文件。");
        } else {
            std::string targetName = "当前选中的最近打开记录";
            if (v.recent && v.recentOpenCursor < v.recent->opened.size()) {
                targetName = v.recent->opened[v.recentOpenCursor].entry.name;
            }
            caption(vg, {363, 302, 554, 40}, 20, withAlpha(c.ink, ease), targetName, NVG_ALIGN_LEFT, true);
            caption(vg, {363, 357, 554, 42}, 17, withAlpha(c.sub, ease), "仅从「最近打开」移除该记录，不会删除原文件。");
        }
        borderedKey(vg, NeutralBack, c, "B", "返回", true, ease);
        key(vg, Confirm, c, "A", logout ? "确认退出" : clearRecent ? "确认清空" : "确认移除", true, true, ease);
        drawWiliHighlight(vg, Confirm.x - 1.f, Confirm.y - 1.f, Confirm.w + 2.f, Confirm.h + 2.f,
                          theme, 9.f, timeMs, ease, false, 2.8f);
        nvgRestore(vg);
        return;
    }

    // For MediaOpening / Downloading launched from Recent screen, display active media title cleanly.
    if (entry && v.screen == Screen::Files) {
        fileIcon(vg, fileAppearance(*entry), 369, 298);
        caption(vg, {414, 292, 502, 42}, 21, withAlpha(c.ink, ease), entry->name, NVG_ALIGN_LEFT, true);
    } else if (!v.mediaTitle.empty()) {
        caption(vg, {363, 292, 554, 42}, 21, withAlpha(c.ink, ease), v.mediaTitle, NVG_ALIGN_LEFT, true);
    }

    if (opening) {
        const bool preview = !playable(kind);
        if (!v.cancelling) {
            drawWiliSpinner(vg, 381.f, 369.f, 26.f, timeMs, c.accent, ease, false);
        }
        std::string info = v.cancelling ? "正在取消…" :
            preview ? previewLoadLabel(v.previewLoad) :
                      ("在线播放仅使用内存  ·  " + formatNetSpeed(effectiveLiveSpeed(v)));
        caption(vg, {v.cancelling ? 363 : 404, 347, v.cancelling ? 554 : 513, 43}, 17,
                withAlpha(preview ? c.sub : c.accent, ease), info);
        if (preview && !v.cancelling && v.previewLoad.percent() >= 0) {
            constexpr Box meter{363, 398, 554, 7};
            meterRatio_ = approach(meterRatio_, v.previewLoad.percent() / 100.f, dt, 65.f);
            fill(vg, meter, withAlpha(c.tint, ease), 3.5f);
            fillF(vg, static_cast<float>(meter.x), static_cast<float>(meter.y),
                  meter.w * clamp01(meterRatio_), static_cast<float>(meter.h), withAlpha(c.accent, ease), 3.5f);
        }
        borderedKey(vg, LoadingCancel, c, "B", "取消", !v.cancelling, ease);
    } else {
        constexpr Box meter{363, 366, 554, 9};
        fill(vg, meter, withAlpha(c.tint, ease), 4.5f);
        const float targetRatio = v.total ? static_cast<float>(std::min(v.done, v.total)) / static_cast<float>(v.total) : 0.f;
        meterRatio_ = approach(meterRatio_, targetRatio, dt, 65.f);
        const float barW = meter.w * clamp01(meterRatio_);
        if (barW > 1.f) {
            const NVGpaint grad = nvgLinearGradient(
                vg, static_cast<float>(meter.x), static_cast<float>(meter.y),
                static_cast<float>(meter.x) + barW, static_cast<float>(meter.y),
                withAlpha(c.accent, ease), withAlpha(c.focus, ease));
            nvgBeginPath(vg);
            nvgRoundedRect(vg, static_cast<float>(meter.x), static_cast<float>(meter.y), barW, static_cast<float>(meter.h), 4.5f);
            nvgFillPaint(vg, grad);
            nvgFill(vg);
        }
        if (!v.cancelling) {
            drawWiliSpinner(vg, 377.f, 412.f, 22.f, timeMs, c.accent, ease, false);
        }
        std::string progressText;
        if (v.cancelling) progressText = "正在取消…";
        else if (v.total) {
            char pct[16]{};
            std::snprintf(pct, sizeof(pct), "%.0f%%", clamp01(targetRatio) * 100.f);
            progressText = cloud::humanSize(v.done) + " / " + cloud::humanSize(v.total) + "  (" + pct + ")";
        } else {
            progressText = "正在准备下载…";
        }
        caption(vg, {v.cancelling ? 363 : 398, 392, 360, 40}, 17, withAlpha(c.sub, ease), progressText);
        if (!v.cancelling && v.liveSpeedBytes > 0) {
            caption(vg, {760, 392, 157, 40}, 17, withAlpha(c.accent, ease),
                    formatNetSpeed(v.liveSpeedBytes), NVG_ALIGN_RIGHT);
        }
        borderedKey(vg, Confirm, c, "B", "取消下载", !v.cancelling, ease);
    }
    nvgRestore(vg);
}

}
