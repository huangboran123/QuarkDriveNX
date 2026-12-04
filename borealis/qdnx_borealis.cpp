#include "qdnx_borealis.hpp"

#if defined(QDNX_TRY_HW) && !defined(QDNX_DEKO3D) && !defined(QDNX_WILI_OPENGL)
#define QDNX_USE_GL_UPLOAD 1
#define NANOVG_GL3 1
#endif
#include <borealis.hpp>
#include <switch.h>
#if defined(QDNX_USE_GL_UPLOAD)
#include <glad/glad.h>
#include <borealis/extern/nanovg/nanovg_gl.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <unistd.h>

#include "qdnx_borealis_browser.hpp"
#include "qdnx_borealis_theme.hpp"
#include "qdnx_borealis_wili.hpp"
#include "qdnx_button_palette.hpp"
#include "qdnx_font_probe.hpp"
#include "qdnx_layout.hpp"
#include "qdnx_ui_sound.hpp"
#include "qdnx_wili_anim.hpp"
#include "qdnx_wili_osd.hpp"
#include "util.hpp"
#ifdef QDNX_NATIVE_NET
#include "qdnx_native_io.hpp"
#endif

#if defined(QDNX_WILI_CORE)
// Observe the frame actually submitted, before Borealis runs mpv tasks for the
// NEXT frame. Never pace, delay or replace the GLFW swap.
namespace {
struct WindowReceipt { const qdnx::BorealisCallbacks& app; qdnx::Tick start, compose=0; bool drew=false; };
WindowReceipt* currentReceipt=nullptr;
}
struct GLFWwindow;
extern "C" void __real_glfwSwapBuffers(GLFWwindow*);
extern "C" void __wrap_glfwSwapBuffers(GLFWwindow* w) {
    __real_glfwSwapBuffers(w);
    if (currentReceipt && currentReceipt->drew) {
        const auto now=qdnx::clockUs(), elapsed=now-currentReceipt->start, compose=currentReceipt->compose;
        currentReceipt->drew=false;
        currentReceipt->app.presented(now,compose,elapsed>compose ? elapsed-compose : 0);
    }
}
#endif
namespace qdnx {
namespace {

using namespace layout;
constexpr Box Stage{0, 0, Width, Height};
const NVGcolor VideoMatte = nvgRgb(0x090d15);

const auto& buttonStyles() {
    static const auto styles = [] {
        constexpr auto light = buttonPalettes(ThemeMode::Light);
        constexpr auto dark = buttonPalettes(ThemeMode::Dark);
        std::array<brls::ButtonStyle, light.size()> result;
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto base = std::string("qdnx/button/") + light[i].name;
            const auto fill = base + "/fill", text = base + "/text", border = base + "/border";
            const auto add = [&](brls::Theme& theme, const ButtonPalette& palette) {
                theme.addColor(fill, nvgRgb(palette.fill));
                theme.addColor(text, nvgRgb(palette.text));
                theme.addColor(border, nvgRgb(palette.border));
            };
            add(brls::Theme::getLightTheme(), light[i]);
            add(brls::Theme::getDarkTheme(), dark[i]);
            result[i] = {brls::ShadowType::NONE, true, "", "brls/button/border_thickness",
                         fill, text, border, fill, text, border};
        }
        return result;
    }();
    return styles;
}

class HostTheme {
public:
    HostTheme() { appletHook(&hook_, &HostTheme::onApplet, this); }
    ~HostTheme() { appletUnhook(&hook_); }
    HostTheme(const HostTheme&) = delete;
    HostTheme& operator=(const HostTheme&) = delete;

    ThemeMode get(std::uint64_t now, bool periodic = true) {
        // Focus/resume applies on the next frame. Poll infrequently as a fallback.
        const bool refresh = refresh_.exchange(false);
        if (!refresh && (!periodic || now < nextPoll_)) return mode_;
        nextPoll_ = now + 2000;
        ColorSetId color{};
        std::optional<ThemeMode> detected;
        if (R_SUCCEEDED(setsysGetColorSetId(&color))) {
            if (color == ColorSetId_Dark) detected = ThemeMode::Dark;
            else if (color == ColorSetId_Light) detected = ThemeMode::Light;
        }
        mode_ = resolveTheme(mode_, detected);
        return mode_;
    }

private:
    static void onApplet(AppletHookType type, void* state) {
        if (type == AppletHookType_OnFocusState || type == AppletHookType_OnResume)
            static_cast<HostTheme*>(state)->refresh_.store(true);
    }

    AppletHookCookie hook_{};
    std::atomic_bool refresh_{true};
    ThemeMode mode_ = ThemeMode::Light;
    std::uint64_t nextPoll_ = 0;
};

void applyPlatformTheme(ThemeMode theme) {
    brls::Application::getPlatform()->setThemeVariant(
        theme == ThemeMode::Dark ? brls::ThemeVariant::DARK : brls::ThemeVariant::LIGHT);
}

void rect(NVGcontext* vg, Box b, float radius, NVGcolor color) {
    if (b.w <= 0 || b.h <= 0) return;
    nvgBeginPath(vg);
    if (radius) nvgRoundedRect(vg, b.x, b.y, b.w, b.h, radius);
    else nvgRect(vg, b.x, b.y, b.w, b.h);
    nvgFillColor(vg, color);
    nvgFill(vg);
}

void label(NVGcontext* vg, int x, int y, float size, NVGcolor color, std::string_view text,
           int width = 0, int align = NVG_ALIGN_LEFT) {
    nvgSave(vg);
    const int clipX = align == NVG_ALIGN_RIGHT ? x - width : align == NVG_ALIGN_CENTER ? x - width / 2 : x;
    if (width > 0) nvgIntersectScissor(vg, clipX, y - size - 4, width, size + 12);
    const int chinese = nvgFindFont(vg, "zh-Hans");
    if (chinese >= 0) nvgFontFaceId(vg, chinese);
    else nvgFontFace(vg, "regular");
    nvgFontSize(vg, size);
    nvgTextAlign(vg, align | NVG_ALIGN_BASELINE);
    nvgFillColor(vg, color);
    if (!text.empty()) nvgText(vg, x, y, text.data(), text.data() + text.size());
    nvgRestore(vg);
}

void image(NVGcontext* vg, Box target, int id) {
    if (id <= 0) return;
    nvgBeginPath(vg);
    nvgRect(vg, target.x, target.y, target.w, target.h);
    nvgFillPaint(vg, nvgImagePattern(vg, target.x, target.y, target.w, target.h, 0, id, 1));
    nvgFill(vg);
}

std::string timeLabel(double time) {
    const int s = static_cast<int>(std::clamp(std::isfinite(time) ? time : 0., 0., 3599999.));
    char out[28];
    if (s >= 3600) std::snprintf(out, sizeof(out), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(out, sizeof(out), "%02d:%02d", s / 60, s % 60);
    return out;
}

std::string speedLabel(double speed) {
    char out[28];
    std::snprintf(out, sizeof(out), "%.3g×", speed);
    return out;
}

std::string durationLabel(std::optional<Tick> us) {
    return us ? std::to_string(*us / 1000) + " ms" : "—";
}

std::string numberLabel(std::optional<std::uint64_t> number) {
    return number ? std::to_string(*number) : "—";
}

std::string decimal(double value) {
    char out[32];
    std::snprintf(out, sizeof(out), "%.1f", value);
    return out;
}

const char* modeName(PlaybackMode mode) {
    return mode == PlaybackMode::Wiliwili ? "wiliwili · libmpv" :
        mode == PlaybackMode::Reference ? "0.3.0 参考" : "优化";
}

#if defined(QDNX_HLS)
std::string cloudSourceLabel(const View& v) {
    return v.cloudSource.grade == HlsGrade::Original ? "云端原画" : "云端转码 · " + hlsLabel(v.cloudSource);
}
#endif

void settingSurface(NVGcontext* vg, const View& v, const ChromeColors& c, float anim) {
    const float ease = wili_anim::easeOutCubic(anim);
    rect(vg, Stage, 0, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));
    wili_anim::drawWiliShadow(vg, Options.x, Options.y, Options.w, Options.h, 16.f, ease, 22.f, 14.f, 0.36f);
    rect(vg, Options, 16, c.surface);
#if defined(QDNX_COMBINED)
    wili_anim::drawWiliSectionBar(vg, 166.f, 75.f, 26.f, c.accent, ease);
    label(vg, 180, 100, 31, c.ink, "播放设置");
#if defined(QDNX_HLS)
    auto origin = cloudSourceLabel(v);
#else
    std::string origin = "云端来源：原文件";
#endif
    if (v.playback && v.playback->sourceWidth > 0 && v.playback->sourceHeight > 0)
        origin += "  ·  " + std::to_string(v.playback->sourceWidth) + " × " + std::to_string(v.playback->sourceHeight);
    label(vg, 1099, 99, 17, c.accent, origin, 606, NVG_ALIGN_RIGHT);
    label(vg, 180, 153, 19, c.ink, "播放倍速");
#if defined(QDNX_HLS)
    label(vg, 180, 237, 19, c.ink, "在线播放清晰度");
    label(vg, 1099, 237, 15, c.sub, v.cloudChecking ? "正在检查可用档位…" : v.cloudQualities.count ?
        "仅显示当前文件可播放的档位" : "暂无可用转码流，使用原画", 382, NVG_ALIGN_RIGHT);
#else
    label(vg, 180, 237, 19, c.ink, "本机输出尺寸");
#if defined(QDNX_DEKO3D)
    rect(vg, {180, 247, 274, 43}, 9, c.tint);
    label(vg, 198, 275, 18, c.accent, "由主机显示模式决定", 245);
#endif
    label(vg, 1099, 237, 15, c.sub, "不改变原片码率或解码分辨率", 360, NVG_ALIGN_RIGHT);
#endif
    label(vg, 180, 321, 19, c.ink, "画面比例");
    label(vg, 180, 405, 19, c.ink, "音轨与内封字幕");
    label(vg, 1099, 405, 15, c.sub, "确认或点按切换", 285, NVG_ALIGN_RIGHT);
    label(vg, 180, 489, 19, c.ink, "解码模式（下次播放生效）");
    label(vg, 180, 577, 16, c.sub, "方向键选择  ·  A 应用  ·  − 查看当前解码器及源格式", 875);
#else
    label(vg, 294, 170, 31, c.ink, "播放设置");
    label(vg, 975, 167, 16, c.accent, "BOREALIS", 130, NVG_ALIGN_RIGHT);
    label(vg, 294, 230, 20, c.ink, "播放倍速");
    rect(vg, {294, 307, 682, 34}, 8, c.tint);
    std::string origin = "云端来源：原文件";
    if (v.playback && v.playback->sourceWidth > 0 && v.playback->sourceHeight > 0)
        origin += "  ·  " + std::to_string(v.playback->sourceWidth) + " × " + std::to_string(v.playback->sourceHeight);
    label(vg, 307, 330, 16, c.accent, origin, 652);
    label(vg, 294, 363, 19, c.ink, "本机显示");
    label(vg, 294, 459, 17, c.ink, "字幕、选集暂未接入；本机显示不改变云端码率。", 676);
    label(vg, 294, 489, 15, c.sub, "方向键浏览  ·  A 应用  ·  − 诊断  ·  B 返回", 676);
#endif
}

#if defined(QDNX_COMBINED)
std::string trackLabel(const PlaybackStatus* status, bool subtitles) {
    if (!status || !status->loaded) return subtitles ? "字幕 · 等待识别" : "音轨 · 等待识别";
    const auto count = subtitles ? status->subtitleCount : status->audioCount;
    const auto& tracks = subtitles ? status->subtitleTracks : status->audioTracks;
    const auto id = subtitles ? status->subtitleId : status->audioId;
    if (!count) return subtitles ? "无内封字幕" : "无音轨";
    const std::string title = subtitles ? "字幕 · " : "音轨 · ";
    for (std::size_t i = 0; i < count; ++i) {
        if (tracks[i].id == id) {
            std::string desc = tracks[i].language;
            if (!tracks[i].title.empty() && tracks[i].title != tracks[i].language) {
                if (!desc.empty()) desc += " · ";
                desc += tracks[i].title;
            }
            return title + std::to_string(i + 1) + " / " + std::to_string(count) +
                (desc.empty() ? "" : "  ·  " + desc);
        }
    }
    return title + (subtitles ? "关闭" : "未选") + "  ·  " + std::to_string(count) + " 条可选";
}

#if defined(QDNX_WILI_SETTINGS)
void configSurface(NVGcontext* vg, const qdnx::View& v, ThemeMode theme, const ChromeColors& c,
                   std::uint64_t timeMs, float anim, float tabY, float rowY) {
    const float ease = wili_anim::easeOutCubic(anim);
    const bool playback = v.settingsTab == SettingsTab::Playback;
    rect(vg, Stage, 0, c.canvas);
    rect(vg, ConfigSidebar, 0, c.rail);
    // Subtle Borealis sidebar drop-shadow edge separator.
    const NVGpaint edgeShadow = nvgLinearGradient(
        vg, static_cast<float>(ConfigSidebar.right()), 83.f, static_cast<float>(ConfigSidebar.right() + 10), 83.f,
        nvgRGBA(0, 0, 0, theme == ThemeMode::Dark ? 42 : 16), nvgRGBA(0, 0, 0, 0));
    nvgBeginPath(vg);
    nvgRect(vg, static_cast<float>(ConfigSidebar.right()), 83.f, 10.f, static_cast<float>(ConfigSidebar.h));
    nvgFillPaint(vg, edgeShadow);
    nvgFill(vg);
    rect(vg, {0, 0, Width, 82}, 0, c.surface);
    rect(vg, {0, 82, Width, 1}, 0, c.line);
    rect(vg, {ConfigSidebar.right() - 1, 83, 1, ConfigSidebar.h}, 0, c.line);
    rect(vg, {0, 644, Width, Height - 644}, 0, c.surface);
    rect(vg, {0, 644, Width, 1}, 0, c.line);
    wili_anim::drawWiliSectionBar(vg, 29.f, 31.f, 26.f, c.accent, ease);
    label(vg, 43, 56, 31, c.ink, "设置");
    label(vg, 1228, 56, 17, c.sub, "云栈", 200, NVG_ALIGN_RIGHT);

    constexpr const char* tabs[]{"播放设置", "界面设置"};
    for (int i = 0; i < 2; ++i) {
        const auto tab = configTabBox(i);
        const bool selected = static_cast<int>(v.settingsTab) == i;
        if (selected && v.settingsRail) {
            wili_anim::drawWiliHighlight(vg, static_cast<float>(tab.x), static_cast<float>(tab.y),
                                         static_cast<float>(tab.w), static_cast<float>(tab.h),
                                         theme, 9.f, timeMs, ease, true, 3.0f);
        } else if (selected) {
            rect(vg, tab, 9, c.tint);
        }
        label(vg, tab.x + 24, tab.y + 39, 22, selected ? c.accent : c.ink, tabs[i], 178);
    }
    // Smooth gliding Borealis / wiliwili active tab accent indicator.
    nvgBeginPath(vg);
    nvgRoundedRect(vg, static_cast<float>(configTabBox(0).x + 4), tabY + 13.f, 4.5f,
                   static_cast<float>(configTabBox(0).h - 26), 2.25f);
    nvgFillColor(vg, wili_anim::withAlpha(c.accent, ease));
    nvgFill(vg);

    wili_anim::drawWiliSectionBar(vg, 313.f, 114.f, 22.f, c.accent, ease);
    label(vg, 326, 135, 24, c.ink, playback ? "播放器设置" : "界面与主题");
    if (playback)
        label(vg, 1227, 134, 16, c.sub, "下次打开媒体时生效", 350, NVG_ALIGN_RIGHT);
    constexpr const char* playerNames[]{"低画质解码", "硬件解码", "解码缓存"};
    const char* playerHints[]{"减少解码滤波和画面缩放开销", "使用 libmpv 按设备与编码自动选择",
        "仅缓存在内存；避免 SD 卡写入卡顿"};
    constexpr const char* uiNames[]{"界面主题", "全屏控制栏", "按键音效"};
    constexpr const char* uiHints[]{"默认跟随主机的浅色／深色主题", "控制进度条和按键提示是否自动隐藏",
        "界面焦点、点击与滑块交互音效"};

    const int rows = settingRows(v.settingsTab);
    for (int i = 0; i < rows; ++i) {
        const auto row = configRowBox(i);
        wili_anim::drawWiliShadow(vg, row.x, row.y, row.w, row.h, 10.f, ease, 8.f, 5.f,
                                  theme == ThemeMode::Dark ? 0.22f : 0.08f);
        rect(vg, row, 10, c.surface);
    }
    if (!v.settingsRail && v.configFocus >= 0 && v.configFocus < rows) {
        const auto activeRow = configRowBox(v.configFocus);
        const float hlY = rowY >= 0.f ? rowY : static_cast<float>(activeRow.y);
        wili_anim::drawWiliHighlight(vg, static_cast<float>(activeRow.x), hlY,
                                     static_cast<float>(activeRow.w), static_cast<float>(activeRow.h),
                                     theme, 10.f, timeMs, ease, true, 3.2f);
    }
    for (int i = 0; i < rows; ++i) {
        const auto row = configRowBox(i);
        const bool focused = !v.settingsRail && v.configFocus == i;
        label(vg, row.x + 17, row.y + 36, 19, focused ? c.accent : c.ink,
              playback ? playerNames[i] : uiNames[i], 155);
        label(vg, row.x + 175, row.y + 36, 16, c.sub, playback ? playerHints[i] : uiHints[i], 411);
    }
    if (playback) {
        wili_anim::drawWiliSectionBar(vg, 313.f, 380.f, 22.f, c.accent, ease);
        label(vg, 326, 400, 23, c.ink, "格式设置");
        label(vg, 1227, 398, 16, c.sub, "原文件参数，不提供云端转码档位", 470, NVG_ALIGN_RIGHT);
        const auto& d = v.report;
        const auto text = [](const std::string& value) { return value.empty() ? std::string("—") : value; };
        auto video = text(d.formats.video);
        if (d.width > 0 && d.height > 0) video += "  ·  " + std::to_string(d.width) + " × " + std::to_string(d.height);
        auto audio = text(d.formats.audio);
        if (d.audioHz) audio += "  ·  " + std::to_string(d.audioHz) + " Hz";
        if (d.channels) audio += "  ·  " + std::to_string(d.channels) + " 声道";
        if (d.audioKbps) audio += "  ·  约 " + std::to_string(d.audioKbps) + " kbps";
        const std::array<std::string, 3> values{text(d.formats.container), video, audio};
        constexpr const char* fields[]{"视频格式", "视频编码", "视频音频"};
        for (int i = 0; i < 3; ++i) {
            const int y = 443 + i * 46;
            rect(vg, {313, y + 15, 915, 1}, 0, c.line);
            label(vg, 327, y, 18, c.ink, fields[i], 155);
            label(vg, 1214, y, 18, c.sub, values[i], 660, NVG_ALIGN_RIGHT);
        }
        if (!v.reportAvailable) label(vg, 327, 602, 16, c.sub, "打开媒体后显示识别到的参数", 725);
        else if (d.fileCacheBytes)
            label(vg, 327, 602, 16, c.sub, "SD 临时缓存：" + cloud::humanSize(*d.fileCacheBytes), 725);
        else if (d.cacheMiB)
            label(vg, 327, 602, 16, c.sub, "上次／本次前向缓存上限：" + std::to_string(d.cacheMiB) + " MiB", 725);
    } else {
        wili_anim::drawWiliSectionBar(vg, 313.f, 380.f, 22.f, c.accent, ease);
        label(vg, 326, 400, 23, c.ink, "操作");
        label(vg, 327, 448, 17, c.sub, "画面主题与按键音效立即生效并自动保存，网盘和播放器共用设置。", 880);
        label(vg, 327, 490, 17, c.sub, "播放时按 X 切换全屏，按 Y 打开当前视频快捷设置。", 880);
    }
    label(vg, 42, 692, 16, c.sub, "L / R 切换分页　← 返回左栏　A 或点按调整", 735);
}
#else
void configSurface(NVGcontext* vg, const qdnx::View& v, ThemeMode, const ChromeColors& c,
                   std::uint64_t, float anim, float, float) {
    const float ease = wili_anim::easeOutCubic(anim);
    rect(vg, Stage, 0, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));
    wili_anim::drawWiliShadow(vg, ConfigPanel.x, ConfigPanel.y, ConfigPanel.w, ConfigPanel.h, 16.f, ease, 22.f, 14.f, 0.36f);
    rect(vg, ConfigPanel, 16, c.surface);
    label(vg, 229, 113, 31, c.ink, "播放设置");
    label(vg, 1048, 110, 16, c.accent, "改动下次打开媒体时生效", 365, NVG_ALIGN_RIGHT);
    label(vg, 229, 156, 21, c.ink, "播放器设置");
    constexpr const char* title[]{"低画质解码", "硬件解码", "解码缓存"};
    constexpr const char* hints[]{"软解时减少滤波开销，可能损失细节", "优先尝试 NVTEGRA；不保证全部编码可硬解",
                                  "只使用内存；较大缓存可能改善高码率播放"};
    for (int i = 0; i < 3; ++i) {
        const auto cell = configBox(i);
        rect(vg, {225, cell.y, 530, cell.h}, 9, c.tint);
        label(vg, 238, cell.y + 28, 18, c.ink, title[i], 125);
        label(vg, 374, cell.y + 28, 15, c.sub, hints[i], 370);
    }
    label(vg, 229, 395, 21, c.ink, "格式设置");
    label(vg, 1048, 395, 15, c.sub, "显示原片数据 · 无云端档位可切换", 400, NVG_ALIGN_RIGHT);
    const auto& d = v.report;
    const auto text = [](const std::string& value) { return value.empty() ? std::string("—") : value; };
    auto video = text(d.formats.video);
    if (d.width > 0 && d.height > 0)
        video += "  ·  " + std::to_string(d.width) + " × " + std::to_string(d.height);
    auto audio = text(d.formats.audio);
    if (d.audioHz) audio += "  ·  " + std::to_string(d.audioHz) + " Hz";
    if (d.channels) audio += "  ·  " + std::to_string(d.channels) + " 声道";
    if (d.audioKbps) audio += "  ·  约 " + std::to_string(d.audioKbps) + " kbps";
    const std::array<std::string, 3> values{text(d.formats.container), video, audio};
    constexpr const char* formats[]{"视频格式", "视频编码", "视频音频"};
    for (int i = 0; i < 3; ++i) {
        const int y = 437 + i * 39;
        rect(vg, {229, y + 12, 819, 1}, 0, c.line);
        label(vg, 229, y, 17, c.ink, formats[i], 130);
        label(vg, 1048, y, 17, c.sub, values[i], 620, NVG_ALIGN_RIGHT);
    }
    std::string note = "↑ ↓ 选择  ·  A 或点按调整";
    if (v.reportAvailable && d.fileCacheBytes)
        note += "  ·  SD 临时缓存 " + cloud::humanSize(*d.fileCacheBytes);
    else if (v.reportAvailable && d.cacheMiB)
        note += "  ·  本次 " + std::to_string(d.cacheMiB) + " MiB" +
                (d.lowQualityDecode ? "，低画质解码已启用" : "");
    else if (!v.reportAvailable) note += "  ·  播放文件后显示格式参数";
    label(vg, 229, 617, 16, c.sub, note, 661);
}
#endif
#endif

#if defined(QDNX_SPEED_DIAG)
std::string networkRate(std::optional<double> MBps) {
    if (!MBps) return "暂无数据";
    char out[64];
    std::snprintf(out, sizeof(out), "%.2f MB/s  /  %.1f Mbps", *MBps, *MBps * 8.);
    return out;
}

void networkSurface(NVGcontext* vg, const View& v, const ChromeColors& c, std::uint64_t timeMs, float anim) {
    const float ease = wili_anim::easeOutCubic(anim);
    const auto& n = v.network;
    const auto* entry = diagnosticFile(v.page, v.cursor);
    rect(vg, Stage, 0, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));
    wili_anim::drawWiliShadow(vg, NetPanel.x, NetPanel.y, NetPanel.w, NetPanel.h, 14.f, ease, 22.f, 14.f, 0.36f);
    rect(vg, NetPanel, 14, c.surface);
    wili_anim::drawWiliSectionBar(vg, 302.f, 160.f, 26.f, c.accent, ease);
    label(vg, 316, 185, 30, c.ink, "网速诊断");
    label(vg, 303, 218, 16, c.sub, "Switch 到夸克网盘的实际传输速度");

    rect(vg, {300, 241, 680, 111}, 10, c.tint);
    if (v.working && !v.cancelling) {
        wili_anim::drawWiliSpinner(vg, 948.f, 274.f, 28.f, timeMs, c.accent, ease, false);
        if (n.target > 0) {
            const float ratio = wili_anim::clamp01(static_cast<float>(n.test.bytes) / static_cast<float>(n.target));
            rect(vg, {319, 342, 642, 4}, 2, c.line);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, 319.f, 342.f, 642.f * ratio, 4.f, 2.f);
            nvgFillColor(vg, c.accent);
            nvgFill(vg);
        }
    }
#if defined(QDNX_RANGE_DIAG)
    label(vg, 319, 269, 17, c.accent, "同文件对比 · 单连接 / 双连接");
    const auto& sample = n.comparison;
    const auto single = sample ? sample->singleMBps() : std::nullopt;
    const auto dual = sample ? sample->dualMBps() : std::nullopt;
    std::string state;
    char rates[96]{};
    if (single && dual) std::snprintf(rates, sizeof(rates), "%.2f  /  %.2f MB/s", *single, *dual);
    label(vg, 319, 307, 24, c.ink, rates[0] ? rates : "暂无完整对比", 630);
    if (v.cancelling) state = "正在取消…";
    else if (v.working && !n.target) state = "正在获取文件授权…";
    else if (v.working) {
        char amount[96];
        std::snprintf(amount, sizeof(amount), "验证 Range 并测收包 · %.1f / %.0f MiB · %.1f 秒",
                      n.test.bytes / 1048576., n.target / 1048576., n.test.elapsedUs / 1'000'000.);
        state = amount;
    } else if (sample) {
        using rangediag::Verdict;
        if (sample->probeStatus == 200) state = "服务端返回 200，未确认 Range";
        else if (!n.message.empty()) state = (sample->rangeVerified ? "206 探测通过 · 对比未完成：" : "未验证 Range：") + n.message;
        else if (sample->verdict == Verdict::TooSmall) state = "文件不足 16 MiB，未运行对比";
        else if (sample->verdict == Verdict::Gain) state = "206 已验证 · 两轮均提速（仅诊断）";
        else if (sample->verdict == Verdict::NoGain) state = "206 已验证 · 无稳定的提速";
        else state = "206 已验证 · 样本不足以判定提速";
    } else if (!n.message.empty()) state = n.message;
    else if (!entry) state = "请先在列表中选中一个文件";
    else state = "只读当前文件，约 32 MiB，不写入 SD 卡";
#else
    label(vg, 319, 269, 17, c.accent, "夸克线路测速");
    label(vg, 319, 307, 24, c.ink, networkRate(n.test.megabytesPerSecond()), 477);
    std::string state;
    if (v.cancelling) state = "正在取消…";
    else if (v.working && !n.target) state = "正在获取文件授权…";
    else if (v.working || n.test.bytes) {
        char amount[80];
        std::snprintf(amount, sizeof(amount), "%.1f MiB · %.1f 秒",
                      n.test.bytes / 1048576., n.test.elapsedUs / 1'000'000.);
        state = std::string(v.working ? "测量中  " : "已完成  ") + amount;
    } else if (!n.message.empty()) state = n.message;
    else if (!entry) state = "当前页没有可用于测速的文件";
    else state = "单次最多读取 32 MiB 或 8 秒，不保存文件";
#endif
    label(vg, 319, 334, 15, c.sub, state, 644);

    const auto row = [&](int y, const char* title, std::optional<double> rate) {
        label(vg, 304, y, 17, c.ink, title, 305);
        label(vg, 976, y, 17, rate ? c.ink : c.sub, networkRate(rate), 345, NVG_ALIGN_RIGHT);
    };
#if defined(QDNX_SAVE_TIMING)
    row(376, "上次播放取流（有数据时）", n.lastPlaybackMBps);
    rect(vg, {302, 389, 676, 1}, 0, c.line);
    row(414, "上次下载总速率（含写卡）", n.lastSave.megabytesPerSecond());
    const auto& save = n.lastSaveTiming;
    row(441, "收包速率（扣除同步写卡，估算）", save ? save->receiveMBps() : std::nullopt);
    if (save) {
        char times[192];
        std::snprintf(times, sizeof(times), "收包 %.2f 秒  ·  写卡 %.2f 秒  ·  刷盘和改名 %.2f 秒",
                      save->receiveUs() / 1e6, save->writeUs / 1e6, save->finishUs / 1e6);
        label(vg, 304, 469, 15, c.ink, times, 670);
    } else label(vg, 304, 469, 15, c.sub, "保存成功后显示各阶段耗时", 670);
    label(vg, 304, 494, 14, c.sub, "收包含 HTTP 连接开销，不代表宽带上限，也不能据此判定限速。", 670);
#else
    row(392, "上次播放取流（最近有数据时）", n.lastPlaybackMBps);
    rect(vg, {302, 410, 676, 1}, 0, c.line);
    row(442, "上次手动下载（含写入 SD 卡）", n.lastSave.megabytesPerSecond());
    label(vg, 303, 483, 15, c.sub, "播放会按需读取；这些读数不是 Wi-Fi 或宽带的最高速率。", 672);
#endif
}
#endif

void diagnosticSurface(NVGcontext* vg, const View& v, const ChromeColors& c, float anim) {
    const float ease = wili_anim::easeOutCubic(anim);
    const auto& d = v.report;
    const auto& io = d.io;
    rect(vg, Stage, 0, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));
    wili_anim::drawWiliShadow(vg, Diagnostics.x, Diagnostics.y, Diagnostics.w, Diagnostics.h, 16.f, ease, 22.f, 14.f, 0.36f);
    rect(vg, Diagnostics, 16, c.surface);
    wili_anim::drawWiliSectionBar(vg, 222.f, 106.f, 25.f, c.accent, ease);
    label(vg, 236, 131, 29, c.ink, v.nextMode == PlaybackMode::Wiliwili ? "播放诊断 · libmpv" : "播放诊断");
    label(vg, 1055, 127, 15, c.sub, v.nextMode == PlaybackMode::Wiliwili ?
        "诊断不记录账号和地址" : "仅内存 · 不记录账号和地址", 320, NVG_ALIGN_RIGHT);
    rect(vg, {222, 149, 399, 77}, 12, c.tint);
    rect(vg, {644, 149, 413, 77}, 12, c.canvas);
    label(vg, 239, 178, 17, c.accent, d.audioOnly ? "点击到音频就绪" : "点击到首帧");
    label(vg, 239, 211, 24, c.ink, durationLabel(d.firstFrameUs));
#if defined(QDNX_NET_DIAG)
    label(vg, 603, 179, 15, c.sub, "原片平均码率（估算）", 235, NVG_ALIGN_RIGHT);
    label(vg, 603, 211, 19, c.ink, d.sourceAverageMbps ? decimal(*d.sourceAverageMbps) + " Mbps" : "—", 211, NVG_ALIGN_RIGHT);
    const bool live = v.screen == Screen::Video && v.playback && !v.playback->ended && !v.cancelling;
#ifdef QDNX_NATIVE_NET
    const auto path=nativeMediaPath();
    const char* media=path==NativeMediaPath::FFmpegHttps?"FFmpeg 原生 HTTPS":
                      path==NativeMediaPath::AuthorizedHttps?"夸克授权 HTTPS":
                      path==NativeMediaPath::AuthorizedHls?"授权 HLS · FFmpeg":"等待媒体数据";
    label(vg, 661, 178, 17, c.accent, media, 236);
#else
    label(vg, 661, 178, 17, c.accent, live ? "实时取流 · 近 2 秒" : "取流快照 · 近 2 秒", 236);
#endif
    const auto* state = !io.liveMBps ? "尚无样本" : !live ? "非实时" : io.reading ?
        (*io.liveMBps > 0. ? "读取中" : "等待数据") : "暂未读取";
    label(vg, 1040, 178, 15, c.sub, state, 130, NVG_ALIGN_RIGHT);
    char rate[96]{};
    const auto mbps = io.liveMbps();
    if (mbps) std::snprintf(rate, sizeof(rate), "%.1f Mbps  /  %.2f MB/s", *mbps, *io.liveMBps);
    label(vg, 661, 211, 23, c.ink, mbps ? rate : "—", 382);
#else
    label(vg, 599, 209, 16, c.sub, v.reportAvailable ? modeName(d.mode) : "尚无样本", 210, NVG_ALIGN_RIGHT);
    label(vg, 661, 178, 17, c.sub, "播放中再缓冲");
    label(vg, 661, 211, 23, c.ink, v.reportAvailable ? std::to_string(d.rebufferCount) + " 次 · " +
        decimal(d.rebufferUs / 1'000'000.) + " 秒" : "—");
#endif
    const auto avg = [](const FrameTiming& t) {
        return t.count ? decimal(static_cast<double>(t.total) / t.count / 1000.) : std::string("—");
    };
    const auto row = [&](int x, int y, int width, std::string_view key, std::string value) {
        label(vg, x, y, 15, c.sub, key, 175);
        label(vg, x + width, y, 15, c.ink, value, width - 178, NVG_ALIGN_RIGHT);
    };
#if defined(QDNX_PIPELINE_DIAG)
    if (v.reportAvailable && !d.audioOnly && !d.failure && d.backend != RenderBackend::Unknown) {
        const auto& sample = v.diagnosticStall ? v.diagnosticStall : d.pipeline.lastStall ? d.pipeline.lastStall : d.pipeline.latest;
        const auto ms = [](Tick us) { return decimal(us / 1000.) + " ms"; };
#if defined(QDNX_WILI_CORE)
        label(vg, 222, 258, 19, c.ink, "wiliwili · MPVCore / OpenGL");
#else
        label(vg, 222, 258, 19, c.ink, d.classicOutput ? "B · 经典软输出" : "A · OpenGL 对照");
#endif
        label(vg, 644, 258, 19, c.ink, d.pipeline.lastStall ? "最近一次停顿窗口（已保留）" : "最近一个完整播放窗口");
        rect(vg, {222, 268, 399, 1}, 0, c.line); rect(vg, {644, 268, 413, 1}, 0, c.line);
        row(222, 295, 399, "请求 / 实际解码器", std::string(d.requestedHardware ? "自动 / " : "软解 / ") +
            (!d.sessionCodec.frames ? "待出帧" : d.formats.hardware.empty() ? "未确认" :
             d.formats.hardware == "no" ? "软件" : d.formats.hardware));
        row(222, 326, 399, "视频编码 / 渲染后端", (d.formats.video.empty() ? "—" : d.formats.video) +
            std::string(" / ") + renderBackendName(d.backend) + (d.gpuFallback ? " 回退" : "")
#if defined(QDNX_GL_FIX)
            + (d.backend != RenderBackend::OpenGL ? "" : d.threadedGl ? " 独立线程" : " 同线程回退")
#endif
            );
        row(222, 357, 399, "原片尺寸 / 片源帧率", (d.width && d.height ? std::to_string(d.width) + "×" +
            std::to_string(d.height) : "—") + " / " + (d.sourceFps ? decimal(*d.sourceFps) : "—"));
        if (sample) {
            const auto& w = *sample;
            row(222, 388, 399, "解码出帧 / 实际提交", (w.codecObserved ? decimal(w.rate(w.codec.frames)) : "—") +
                " / " + decimal(w.rate(w.shown)) + " fps");
            row(222, 419, 399, "NVTEGRA 帧 / 解码帧", w.codecObserved ? std::to_string(w.codec.tegra) +
                " / " + std::to_string(w.codec.frames) : "—");
            row(222, 450, 399, "硬件回读帧 / 均时", std::to_string(w.codec.copies) + " / " +
                (w.codec.copies ? ms(w.codec.copyUs / w.codec.copies) : "—"));
            row(222, 481, 399, "解码 / 输出丢帧增量", numberLabel(w.decoderDrops) + " / " + numberLabel(w.outputDrops));
            row(644, 295, 413, "窗口 / 倍速目标帧率", decimal(w.duration / 1e6) + " s / " +
                (w.target ? decimal(w.target) : "—") + " fps");
            row(644, 326, 413, "解码调用均时 / 出帧", w.codec.frames ? ms(w.codec.callsUs / w.codec.frames) : "—");
            row(644, 357, 413, d.threadedGl ? "回调等视频线程峰值" : "回调等主线程峰值", ms(w.wake));
            row(644, 388, 413, "mpv 绘制峰值（含同步）", ms(w.render));
            row(644, 419, 413, "UI 合成 / 帧循环峰值", ms(w.ui) + " / " + ms(w.submit));
            row(644, 450, 413, "最长无新画面", ms(w.gap));
            if (d.pipeline.latest) {
                const auto& recent = *d.pipeline.latest;
                row(644, 481, 413, "最新解码 / 提交 fps", (recent.codecObserved ? decimal(recent.rate(recent.codec.frames)) : "—")
                    + " / " + decimal(recent.rate(recent.shown)));
            }
            label(vg, 222, 535, 20, c.accent, std::string("观测：") + pipelineFinding(w,d.threadedGl), 835);
        } else {
            row(644, 295, 413, "本场 NVTEGRA / 解码帧", std::to_string(d.sessionCodec.tegra) + " / " + std::to_string(d.sessionCodec.frames));
            row(644, 326, 413, "本场硬件回读帧", std::to_string(d.sessionCodec.copies));
            row(644, 357, 413, "本场解码 / 输出丢帧", numberLabel(d.decoderDrops) + " / " + numberLabel(d.outputDrops));
            label(vg, 222, 505, 18, c.sub, "等待约 2 秒连续播放；暂停、跳转和播放器等待数据不计入窗口。", 835);
        }
        if (v.playback && v.playback->buffering)
            label(vg, 222, 560, 15, c.sub, "当前播放器在等待数据；此状态本身不能判定是网络带宽不足。", 835);
        return;
    }
#endif
    if (!v.reportAvailable) label(vg, 222, 257, 19, c.ink, "首帧与跳转");
    label(vg, 644, 257, 19, c.ink, "网络与音画");
    rect(vg, {222, 268, 399, 1}, 0, c.line);
    rect(vg, {644, 268, 413, 1}, 0, c.line);
#if defined(QDNX_WILI_EDITION)
    row(222, 294, 399, "片源 / 新画面提交帧率", (d.sourceFps ? decimal(*d.sourceFps) : "—") + " / " +
        (d.pictures ? decimal(d.pictures->fps) : "—") + " fps");
    row(222, 325, 399, "近 2 秒最长无新画面", d.pictures ? decimal(d.pictures->longestGap / 1000.) + " ms" : "—");
#else
    row(222, 294, 399, "授权 / 首块", durationLabel(io.authorizationUs) + " / " + durationLabel(io.prefixUs));
    row(222, 325, 399, "首块数据 / 首字节", io.prefixBytes ? cloud::humanSize(io.prefixBytes) + " / " +
        durationLabel(io.firstData.firstByte ? std::optional<Tick>(io.firstData.firstByte) : std::nullopt) : "—");
#endif
    row(222, 356, 399, "载入 / 首帧渲染", durationLabel(d.loadedUs) + " / " + durationLabel(d.firstRenderedUs));
    row(222, 387, 399, "最近跳转 / 落点", durationLabel(d.latestSeekUs) + " / " +
        (d.lastSeekPosition ? timeLabel(*d.lastSeekPosition) : "—"));
#if defined(QDNX_WILI_EDITION)
    row(222, 418, 399, "近 3 秒播放表现", d.audioOnly || !v.reportAvailable ? "—" : recentPlaybackLabel(d.recent));
#else
    row(222, 418, 399, "跳转输入 / 实发", std::to_string(d.seekInputs) + " / " + std::to_string(d.seekCommands));
#endif
    row(222, 449, 399, "渲染 / 合成 / 提交均值", avg(d.render) + " / " + avg(d.compose) + " / " + avg(d.present) + " ms");
#if defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL)
    row(222, 480, 399, "实际解码器", actualDecoderLabel(d.audioOnly, d.formats));
    row(222, 511, 399, "视频渲染后端", std::string(renderBackendName(d.backend)) +
        (d.gpuFallback && d.backend == RenderBackend::Cpu ? " · 回退" : ""));
#else
    row(222, 480, 399, "退出返回 / 手动暂停", durationLabel(d.exitUs) + " / " + std::to_string(d.manualPauses) + " 次");
    row(222, 511, 399, "成功请求平均速率", io.acceptTime ? decimal(8. * io.verifiedBytes / io.acceptTime) + " Mbps" : "—");
#endif
#if defined(QDNX_NET_DIAG)
    const auto cache = d.cacheSeconds ? decimal(*d.cacheSeconds) + " 秒" : std::string("—");
#if defined(QDNX_WILI_EDITION)
    row(644, 294, 413, "可播缓存 / SD 临时缓存", cache + " / " +
        (d.fileCacheBytes ? cloud::humanSize(*d.fileCacheBytes) : "—"));
#else
    if (d.fileCacheBytes)
        row(644, 294, 413, "可播缓存 / SD 临时缓存", cache + " / " + cloud::humanSize(*d.fileCacheBytes));
    else
        row(644, 294, 413, "可播缓存 / 再缓冲", cache + " / " +
            (v.reportAvailable ? std::to_string(d.rebufferCount) + " 次 · " + decimal(d.rebufferUs / 1'000'000.) + " 秒" : "—"));
#endif
#else
    row(644, 294, 413, "可播缓存估计", d.cacheSeconds ? decimal(*d.cacheSeconds) + " 秒" : "—");
#endif
    const bool hlsInput = d.formats.container == "HLS / MPEG-TS";
    row(644, 325, 413, hlsInput ? "分片成功 / 失败 / 重定向" : "区间成功 / 失败 / 重定向",
        std::to_string(io.accepted) + " / " +
        std::to_string(io.failed) + " / " + std::to_string(io.redirected));
    row(644, 356, 413, "已校验 / 近段重复", cloud::humanSize(io.verifiedBytes) + " / " + cloud::humanSize(io.duplicateBytes));
    row(644, 387, 413, "复用 / 新建连接", std::to_string(io.reused) + " / " + std::to_string(io.connected));
    row(644, 418, 413, "末次 DNS / TCP / TLS", std::to_string(io.last.dns / 1000) + " / " +
        std::to_string(io.last.tcp / 1000) + " / " + std::to_string(io.last.tls / 1000) + " ms");
#if defined(QDNX_WILI_EDITION)
    row(644, 449, 413, "播放中累计再缓冲", v.reportAvailable ? std::to_string(d.rebufferCount) +
        " 次 · " + decimal(d.rebufferUs / 1'000'000.) + " 秒" : "—");
#else
    row(644, 449, 413, hlsInput ? "分片等待 / HTTP" : "缺页等待 / HTTP",
        std::to_string(io.misses) + " 次 · " + durationLabel(io.missTime) + " / " +
        (io.lastStatus ? std::to_string(io.lastStatus) : "—"));
#endif
    row(644, 480, 413, "解码 / 输出丢帧 · 音画差", numberLabel(d.decoderDrops) + " / " + numberLabel(d.outputDrops) +
        " · " + (d.avSync ? decimal(*d.avSync * 1000.) + " ms" : "—"));
#if defined(QDNX_WILI_EDITION)
    row(644, 511, 413, "HTTP / 首字节 / 耗时", (io.lastStatus ? std::to_string(io.lastStatus) : "—") + " / " +
        (io.last.firstByte ? durationLabel(io.last.firstByte) : "—") + " / " +
        (io.last.elapsed ? durationLabel(io.last.elapsed) : "—"));
#else
    row(644, 511, 413, "末次首字节 / 总耗时", io.last.elapsed ? durationLabel(io.last.firstByte) + " / " +
        durationLabel(io.last.elapsed) : "—");
#endif
    rect(vg, {222, 527, 835, 1}, 0, c.line);
    const auto& f = d.formats;
    const auto token = [](const std::string& value) { return value.empty() ? std::string("—") : value; };
#if defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL)
    const std::string decoder = d.strictHardware ? "高分辨率 · 仅允许硬解" :
        d.decoderMaxPixels > 0 && !d.audioOnly ? "常规像素预算" : "—";
#else
    const auto decoder = d.audioOnly ? std::string("纯音频") :
#if defined(QDNX_WILI_SETTINGS)
        !f.hardware.empty() && f.hardware != "no" ? "硬解 " + f.hardware + " · OpenGL" :
        d.gpuOutput ? (f.hardware == "no" ? "软解 · OpenGL" : "OpenGL · 解码未确认") :
        d.gpuFallback ? "软解 · CPU 回退" : v.reportAvailable ? "软解 · CPU" : "—";
#else
        !f.hardware.empty() && f.hardware != "no" ? "硬件 " + f.hardware :
        d.gpuOutput ? (f.hardware == "no" ? "软件 · OpenGL" : "OpenGL（未确认硬解）") :
        d.gpuFallback ? "已回退软解" : v.reportAvailable ? "软件" : "—";
#endif
#endif
    auto size = d.width && d.height ? " " + std::to_string(d.width) + "×" + std::to_string(d.height) : "";
#if defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL)
    if (!f.pixel.empty()) size += " " + f.pixel;
#endif
    label(vg, 222, 552, 16, c.sub, "容器 " + token(f.container) + "  ·  视频 " + token(f.video) +
          size + "  ·  音频 " + token(f.audio) + "  ·  " + decoder, 835);
    if (v.reportAvailable) {
        const std::string phase = std::string(playbackStageName(d.stage)) + (d.failure ? "失败" : "");
        label(vg, 222, 258, 18, d.failure ? c.danger : c.sub, phase, 383, NVG_ALIGN_LEFT);
        if (d.failure) {
            auto message = explain(d.failure);
            if (d.failure.service && (d.failure.kind == Error::VideoPixels || d.failure.kind == Error::NoVideoTrack ||
                                      d.failure.kind == Error::VideoOutput))
                message += "（mpv " + std::to_string(d.failure.service) + "）";
            label(vg, 222, 627, 15, c.danger, message, 832);
        }
    }
}

void exitConfirmSurface(NVGcontext* vg, ThemeMode theme, const ChromeColors& c,
                        std::uint64_t timeMs, float anim) {
    const float ease = wili_anim::easeOutCubic(anim);
    if (ease <= 0.01f) return;
    rect(vg, Stage, 0, nvgRGBA(0, 0, 0, static_cast<unsigned char>(std::lround(178 * ease))));

    nvgSave(vg);
    const float scale = 0.96f + 0.04f * ease;
    const float liftY = 14.f * (1.f - ease);
    nvgTranslate(vg, Width * 0.5f, Height * 0.5f + liftY);
    nvgScale(vg, scale, scale);
    nvgTranslate(vg, -Width * 0.5f, -Height * 0.5f);

    wili_anim::drawWiliShadow(vg, Dialog.x, Dialog.y, Dialog.w, Dialog.h, 14.f, ease, 22.f, 14.f, 0.36f);
    rect(vg, Dialog, 14, wili_anim::withAlpha(c.surface, ease));
    nvgBeginPath(vg);
    nvgRoundedRect(vg, Dialog.x, Dialog.y, Dialog.w, Dialog.h, 14.f);
    nvgStrokeWidth(vg, 1.f);
    nvgStrokeColor(vg, wili_anim::withAlpha(c.line, ease));
    nvgStroke(vg);

    wili_anim::drawWiliSectionBar(vg, 363.f, 224.f, 26.f, c.accent, ease);
    label(vg, 377, 248, 28, wili_anim::withAlpha(c.ink, ease), "退出应用", 540);
    rect(vg, {363, 275, 554, 1}, 0, wili_anim::withAlpha(c.line, ease));
    label(vg, 363, 330, 21, wili_anim::withAlpha(c.ink, ease), "确定要退出云栈吗？", 554);
    label(vg, 363, 384, 17, wili_anim::withAlpha(c.sub, ease), "已保存的本机登录记录与界面设置会自动保留。", 554);

    // Secondary button: B 返回
    wili_anim::drawWiliShadow(vg, NeutralBack.x, NeutralBack.y, NeutralBack.w, NeutralBack.h, 8.f, ease, 8.f, 5.f, 0.10f);
    rect(vg, NeutralBack, 8, wili_anim::withAlpha(c.surface, ease));
    nvgBeginPath(vg);
    nvgRoundedRect(vg, NeutralBack.x, NeutralBack.y, NeutralBack.w, NeutralBack.h, 8.f);
    nvgStrokeWidth(vg, 1.f);
    nvgStrokeColor(vg, wili_anim::withAlpha(c.line, ease));
    nvgStroke(vg);
    const Box backBadge{NeutralBack.x + 10, NeutralBack.y + (NeutralBack.h - 25) / 2, 26, 25};
    nvgBeginPath(vg);
    nvgRoundedRect(vg, backBadge.x, backBadge.y, backBadge.w, backBadge.h, 7.f);
    nvgStrokeWidth(vg, 1.4f);
    nvgStrokeColor(vg, wili_anim::withAlpha(c.accent, ease));
    nvgStroke(vg);
    label(vg, backBadge.middle(), backBadge.y + 18, 15, wili_anim::withAlpha(c.accent, ease), "B", 24, NVG_ALIGN_CENTER);
    label(vg, NeutralBack.x + 44, NeutralBack.y + NeutralBack.h / 2 + 6, 16, wili_anim::withAlpha(c.ink, ease), "返回", NeutralBack.w - 49);

    // Primary button: A 确认退出 (with Borealis breathing focus highlight)
    wili_anim::drawWiliShadow(vg, Confirm.x, Confirm.y, Confirm.w, Confirm.h, 8.f, ease, 10.f, 6.f, 0.22f);
    rect(vg, Confirm, 8, wili_anim::withAlpha(c.primary, ease));
    const Box okBadge{Confirm.x + 10, Confirm.y + (Confirm.h - 25) / 2, 26, 25};
    nvgBeginPath(vg);
    nvgRoundedRect(vg, okBadge.x, okBadge.y, okBadge.w, okBadge.h, 7.f);
    nvgStrokeWidth(vg, 1.4f);
    nvgStrokeColor(vg, wili_anim::withAlpha(c.white, ease));
    nvgStroke(vg);
    label(vg, okBadge.middle(), okBadge.y + 18, 15, wili_anim::withAlpha(c.white, ease), "A", 24, NVG_ALIGN_CENTER);
    label(vg, Confirm.x + 44, Confirm.y + Confirm.h / 2 + 6, 16, wili_anim::withAlpha(c.white, ease), "确认退出", Confirm.w - 49);
    wili_anim::drawWiliHighlight(vg, Confirm.x - 1.f, Confirm.y - 1.f, Confirm.w + 2.f, Confirm.h + 2.f,
                                 theme, 9.f, timeMs, ease, false, 2.8f);
    nvgRestore(vg);
}

class Surface final : public brls::View {
public:
    Surface(Renderer& renderer, const BorealisCallbacks& app, ThemeMode theme)
        : legacy_(renderer), app_(app), theme_(theme), chrome_(chromeColors(theme)) {}
    ~Surface() override {
        if (vg_) {
#if defined(QDNX_WILI_OSD)
            wiliOverlay_.release(vg_);
#endif
            if (canvas_ > 0) nvgDeleteImage(vg_, canvas_);
            if (movie_ > 0) nvgDeleteImage(vg_, movie_);
#if defined(QDNX_PDF)
            if (paper_ > 0) nvgDeleteImage(vg_, paper_);
#endif
        }
    }
    void dirty() { dirty_ = true; }
    void scrollName(Modal modal, int lines) { browserDialog_.scroll(modal, lines); }
    void setTheme(ThemeMode theme) {
        theme_ = theme;
        chrome_ = chromeColors(theme);
        dirty();
    }
    Tick composition() const { return composition_; }
    bool videoDrawn() const { return videoDrawn_; }

    void draw(NVGcontext* vg, float, float, float, float, brls::Style, brls::FrameContext*) override {
        const auto started = clockUs();
        const auto timeMs = static_cast<std::uint64_t>(started / 1000);
        const float dt = modalClock_.tick(timeMs);
        vg_ = vg;
        const auto& v = app_.view();
        videoDrawn_ = false;
        const bool nativeBrowser = showsNativeBrowser(v);
        if (!nativeBrowser) browserDialog_.reset();
        const bool isVideo = v.screen == Screen::Video && v.playback;
        if (v.modal == Modal::PlayerConfig) {
            configAnim_ = wili_anim::stepLinear(configAnim_, 1.f, dt, 180.f);
#if defined(QDNX_WILI_SETTINGS)
            const float targetTabY = static_cast<float>(configTabBox(static_cast<int>(v.settingsTab)).y);
            configTabY_ = configTabY_ < 0.f ? targetTabY : wili_anim::approach(configTabY_, targetTabY, dt, 45.f);
            if (!v.settingsRail && v.configFocus >= 0 && v.configFocus < settingRows(v.settingsTab)) {
                const float targetRowY = static_cast<float>(configRowBox(v.configFocus).y);
                configRowY_ = configRowY_ < 0.f ? targetRowY : wili_anim::approach(configRowY_, targetRowY, dt, 42.f);
            }
#endif
        } else {
            configAnim_ = 0.f;
            configTabY_ = configRowY_ = -1.f;
        }
        netAnim_ = v.modal == Modal::NetworkDiag ? wili_anim::stepLinear(netAnim_, 1.f, dt, 180.f) : 0.f;
        diagAnim_ = v.modal == Modal::PlaybackDiag ? wili_anim::stepLinear(diagAnim_, 1.f, dt, 180.f) : 0.f;
        optAnim_ = v.modal == Modal::VideoOptions ? wili_anim::stepLinear(optAnim_, 1.f, dt, 180.f) : 0.f;
        exitAnim_ = v.modal == Modal::ExitConfirm ? wili_anim::stepLinear(exitAnim_, 1.f, dt, 180.f) : 0.f;
#if defined(QDNX_PDF)
        const bool isPdf = v.screen == Screen::Preview && v.preview && v.preview->kind == PreviewKind::Pdf;
        if (isPdf) {
            if (canvas_ > 0) { nvgDeleteImage(vg, canvas_); canvas_ = 0; }
            if (movie_ > 0) { nvgDeleteImage(vg, movie_); movie_ = 0; }
            paintPdf(vg, v);
            if (v.modal == Modal::ExitConfirm) exitConfirmSurface(vg, theme_, chrome_, timeMs, exitAnim_);
            dirty_ = true;
            wasVideo_ = false;
            composition_ = clockUs() - started;
            return;
        }
        if (paper_ > 0) { nvgDeleteImage(vg, paper_); paper_ = 0; }
        paperRevision_ = 0;
#endif
#if defined(QDNX_WILI_OSD)
        if (v.screen == Screen::Video) {
            if (!wasVideo_) {
                movieId_ = 0;
                wiliOverlay_.resetAnimations();
            }
            const bool showPicture = !wiliui::busy(v) && v.playback && !v.playback->audioOnly;
            const auto area = v.fullscreen ? Stage : VideoArea;
            bool direct = false;
            if (showPicture) direct = app_.drawVideoLayer(false, brls::Application::windowScale);
            const auto black = nvgRGB(0, 0, 0);
            if (!direct) {
                rect(vg, Stage, 0, black);
                if (showPicture && upload(vg, v.video)) {
                    image(vg, area, movie_);
                    videoDrawn_ = true;
                }
            } else {
                if (!v.fullscreen) {
                    rect(vg, {0, 0, Width, area.y}, 0, black);
                    rect(vg, {0, area.bottom(), Width, Height - area.bottom()}, 0, black);
                    rect(vg, {0, area.y, area.x, area.h}, 0, black);
                    rect(vg, {area.right(), area.y, Width - area.right(), area.h}, 0, black);
                }
                videoDrawn_ = true;
            }
            wiliOverlay_.draw(vg, v, theme_, timeMs);
            dirty_ = wasVideo_ = true;
            composition_ = clockUs() - started;
            if (currentReceipt) { currentReceipt->drew = videoDrawn_; currentReceipt->compose = composition_; }
            return;
        }
#endif
#if defined(QDNX_HLS)
        if (v.cloudSwitching) {
            rect(vg, Stage, 0, chrome_.canvas);
            if (v.modal == Modal::PlaybackDiag) diagnosticSurface(vg, v, chrome_, diagAnim_);
            else {
                wili_anim::drawWiliShadow(vg, 462.f, 255.f, 356.f, 226.f, 16.f, 1.f, 20.f, 12.f, 0.28f);
                rect(vg, {462, 255, 356, 226}, 16, chrome_.surface);
                wili_anim::drawWiliSpinner(vg, 640.f, 306.f, 48.f, timeMs, chrome_.accent, 1.f, false);
                const auto speedStr = "加载中  ·  " + wili_anim::formatNetSpeed(wili_anim::effectiveLiveSpeed(v));
                label(vg, 640, 362, 20, chrome_.ink, speedStr, 316, NVG_ALIGN_CENTER);
                label(vg, 640, 396, 15, chrome_.sub, v.mediaTitle, 296, NVG_ALIGN_CENTER);
            }
            if (v.modal == Modal::ExitConfirm) exitConfirmSurface(vg, theme_, chrome_, timeMs, exitAnim_);
            dirty_ = true;
            wasVideo_ = false;
            composition_ = clockUs() - started;
            return;
        }
#endif
        if (isVideo) {
            if (!wasVideo_) movieId_ = 0;
            paintVideo(vg, v, *v.playback, timeMs);
            // Recreate the legacy background after video even if a return-frame was coalesced.
            dirty_ = true;
        } else if (nativeBrowser) {
            // The browser is a separate Borealis view below this overlay. No CPU texture on these pages.
            dirty_ = true;
            browserDialog_.draw(vg, v, theme_, timeMs);
        } else {
            if (dirty_) {
                qdnx::View background = v;
                if (background.modal == Modal::PlaybackDiag || background.modal == Modal::PlayerConfig ||
                    background.modal == Modal::ExitConfirm)
                    background.modal = Modal::None;
                const auto& pixels = legacy_.draw(background, theme_);
                const auto* data = reinterpret_cast<const unsigned char*>(pixels.data());
                if (canvas_ <= 0) canvas_ = nvgCreateImageRGBA(vg, Width, Height, NVG_IMAGE_NEAREST, data);
                else nvgUpdateImage(vg, canvas_, data);
                dirty_ = false;
            }
            rect(vg, Stage, 0, chrome_.canvas);
            image(vg, Stage, canvas_);
        }
        wasVideo_ = isVideo;
        if (v.modal == Modal::VideoOptions) settingSurface(vg, v, chrome_, optAnim_);
        if (v.modal == Modal::PlaybackDiag) diagnosticSurface(vg, v, chrome_, diagAnim_);
#if defined(QDNX_SPEED_DIAG)
        if (v.modal == Modal::NetworkDiag) networkSurface(vg, v, chrome_, timeMs, netAnim_);
#endif
#if defined(QDNX_COMBINED)
        if (v.modal == Modal::PlayerConfig)
            configSurface(vg, v, theme_, chrome_, timeMs, configAnim_, configTabY_, configRowY_);
#endif
        if (v.modal == Modal::ExitConfirm) exitConfirmSurface(vg, theme_, chrome_, timeMs, exitAnim_);
        composition_ = clockUs() - started;
#if defined(QDNX_WILI_CORE)
        if (currentReceipt) { currentReceipt->drew=videoDrawn_; currentReceipt->compose=composition_; }
#endif
    }

private:
    Renderer& legacy_;
    const BorealisCallbacks& app_;
    BrowserDialog browserDialog_;
#if defined(QDNX_WILI_OSD)
    wiliui::Overlay wiliOverlay_;
#endif
    ThemeMode theme_;
    ChromeColors chrome_;
    NVGcontext* vg_ = nullptr;
    std::vector<std::uint32_t> rgb_;
    int canvas_ = 0, movie_ = 0, movieW_ = 0, movieH_ = 0;
    std::uint64_t movieId_ = 0;
    unsigned movieTexture_ = 0;
    Tick composition_ = 0;
    bool dirty_ = true, wasVideo_ = false, videoDrawn_ = false;
    wili_anim::FrameClock modalClock_{};
    float configAnim_ = 0.f, configTabY_ = -1.f, configRowY_ = -1.f;
    float netAnim_ = 0.f, diagAnim_ = 0.f, optAnim_ = 0.f, exitAnim_ = 0.f;

#if defined(QDNX_PDF)
    int paper_ = 0, paperW_ = 0, paperH_ = 0;
    std::uint64_t paperRevision_ = 0;

    void paintPdf(NVGcontext* vg, const qdnx::View& v) {
        const auto& c = chrome_;
        const auto& doc = *v.preview;
        const auto& pixels = doc.image;
        if (paperRevision_ != v.pdfRevision && !pixels.rgba.empty()) {
            const auto* src = reinterpret_cast<const unsigned char*>(pixels.rgba.data());
            if (paper_ > 0 && paperW_ == pixels.width && paperH_ == pixels.height) nvgUpdateImage(vg, paper_, src);
            else {
                if (paper_ > 0) nvgDeleteImage(vg, paper_);
                paper_ = nvgCreateImageRGBA(vg, pixels.width, pixels.height, 0, src);
                paperW_ = pixels.width;
                paperH_ = pixels.height;
            }
            paperRevision_ = v.pdfRevision;
        }
        rect(vg, Stage, 0, c.canvas);
        rect(vg, {0, 0, Width, 66}, 0, c.surface);
        drawQuarkMark(vg, 30, 18, .9f, theme_ == ThemeMode::Dark);
        label(vg, 80, 44, 25, c.ink, BrandName);
        rect(vg, {206, 18, 60, 32}, 7, c.tint);
        label(vg, 236, 40, 16, c.accent, "PDF", 54, NVG_ALIGN_CENTER);
        label(vg, 281, 43, 20, c.ink, v.mediaTitle, 940);

        rect(vg, PdfViewport, 11, c.line);
        const auto paper = pdfPaper(pixels.width, pixels.height, v.pdfCamera);
        nvgSave(vg);
        nvgIntersectScissor(vg, PdfViewport.x + 1, PdfViewport.y + 1, PdfViewport.w - 2, PdfViewport.h - 2);
        if (paper_ > 0) image(vg, paper, paper_);
        else label(vg, PdfViewport.middle(), 365, 19, c.danger, "无法显示 PDF 页纹理", 536, NVG_ALIGN_CENTER);
        nvgRestore(vg);

        rect(vg, {1071, 82, 185, 546}, 11, c.surface);
        label(vg, 1163, 123, 22, c.ink, std::to_string(doc.pdf.request.page + 1) + " / " + std::to_string(doc.pdf.count),
              166, NVG_ALIGN_CENTER);
        rect(vg, {1088, 281, 150, 1}, 0, c.line);
        label(vg, 1163, 311, 19, c.accent, std::to_string(v.pdfCamera.percent()) + "%", 166, NVG_ALIGN_CENTER);
        const auto key = [&](Box box, std::string_view text, bool active) {
            active = active && !v.working;
            rect(vg, box, 8, active ? c.tint : c.canvas);
            label(vg, box.middle(), box.y + 30, 17, active ? c.ink : c.sub, text, box.w - 12, NVG_ALIGN_CENTER);
        };
        key(PdfPrevious, "L   上一页", doc.pdf.request.page > 0);
        key(PdfNext, "R   下一页", doc.pdf.request.page + 1 < doc.pdf.count);
        key(PdfZoomIn, "ZR   放大", v.pdfCamera.level < PdfMaxZoom);
        key(PdfZoomOut, "ZL   缩小", v.pdfCamera.level > 0);
        key(PdfFit, "X   适合页面", v.pdfCamera.level > 0);
        if (v.working) label(vg, 1163, 549, 18, c.accent, "加载中", 143, NVG_ALIGN_CENTER);
        else {
            label(vg, 1163, 552, 15, c.sub, v.pdfCamera.level ? "方向键或拖动查看" : "左右滑动翻页", 163, NVG_ALIGN_CENTER);
            label(vg, 1163, 584, 15, c.sub, "PDF 只读预览", 163, NVG_ALIGN_CENTER);
        }
        if (v.working) label(vg, 48, 650, 16, c.accent,
            v.cancelling ? "正在取消…" : previewLoadLabel(v.previewLoad), 1150);
        else if (!v.previewNotice.empty()) label(vg, 48, 650, 16, c.danger, v.previewNotice, 1150);
        rect(vg, {0, FooterY, Width, Height - FooterY}, 0, c.surface);
        label(vg, 36, 699, 16, c.ink, v.working ? "B   取消读取" : "B   返回网盘");
        label(vg, 1042, 699, 15, c.sub, "按需读取 · 不写入 SD 卡", 330, NVG_ALIGN_RIGHT);
        label(vg, 1244, 699, 15, c.sub, "+   退出应用", 140, NVG_ALIGN_RIGHT);
    }
#endif

    bool upload(NVGcontext* vg, const VideoFrame& frame) {
#if defined(QDNX_USE_GL_UPLOAD)
        if (frame.texture && frame.width > 0 && frame.height > 0) {
            if (movie_ > 0 && movieTexture_ == frame.texture && movieId_ <= frame.serial &&
                movieW_ == frame.width && movieH_ == frame.height) {
                movieId_ = frame.serial;
                return true;
            }
            if (movie_ > 0) nvgDeleteImage(vg, movie_);
            movie_ = nvglCreateImageFromHandleGL3(vg, frame.texture, frame.width, frame.height,
                                                 NVG_IMAGE_NODELETE | NVG_IMAGE_FLIPY);
            movieTexture_ = frame.texture;
            movieId_ = frame.serial;
            movieW_ = frame.width;
            movieH_ = frame.height;
            return movie_ > 0;
        }
        if (movieTexture_) {
            if (movie_ > 0) nvgDeleteImage(vg, movie_);
            movie_ = 0;
            movieTexture_ = 0;
        }
#endif
        if (!frame.pixels || frame.width < 1 || frame.height < 1 || frame.stride < frame.width ||
            frame.width > Width || frame.height > Height) return false;
        if (movie_ > 0 && movieId_ == frame.serial && movieW_ == frame.width && movieH_ == frame.height) return true;
        rgb_.resize(static_cast<std::size_t>(frame.width) * frame.height);
        for (int row = 0; row < frame.height; ++row) {
            const auto* src = frame.pixels + static_cast<std::size_t>(row) * frame.stride;
            auto* dst = rgb_.data() + static_cast<std::size_t>(row) * frame.width;
            std::transform(src, src + frame.width, dst, [](std::uint32_t pixel) { return pixel | 0xff00'0000u; });
        }
        const auto* pixels = reinterpret_cast<const unsigned char*>(rgb_.data());
        if (movie_ > 0 && movieW_ == frame.width && movieH_ == frame.height) nvgUpdateImage(vg, movie_, pixels);
        else {
            if (movie_ > 0) nvgDeleteImage(vg, movie_);
            movie_ = nvgCreateImageRGBA(vg, frame.width, frame.height, 0, pixels);
            movieW_ = frame.width;
            movieH_ = frame.height;
        }
        movieId_ = frame.serial;
        return movie_ > 0;
    }

    void paintVideo(NVGcontext* vg, const qdnx::View& v, const PlaybackStatus& p, std::uint64_t timeMs) {
        const auto& c = chrome_;
        const bool full = v.fullscreen;
        const bool music = p.audioOnly;
        const auto area = full ? Stage : VideoArea;
        const bool direct = app_.drawVideoLayer(music, brls::Application::windowScale);
        if (!direct) {
            rect(vg, Stage, 0, c.canvas);
            rect(vg, area, music ? 20 : 0, music ? c.surface : VideoMatte);
        } else if (!full) {
            // Cover only outside the video viewport; the video is already in the swapchain.
            rect(vg, {0, 0, Width, area.y}, 0, c.canvas);
            rect(vg, {0, area.bottom(), Width, Height - area.bottom()}, 0, c.canvas);
            rect(vg, {0, area.y, area.x, area.h}, 0, c.canvas);
            rect(vg, {area.right(), area.y, Width - area.right(), area.h}, 0, c.canvas);
        }
        if (music) {
            constexpr Box cover{213, 220, 231, 230};
            rect(vg, cover, 22, c.tint);
            label(vg, cover.middle(), 368, 86, c.accent, "♪", cover.w, NVG_ALIGN_CENTER);
            label(vg, 479, 232, 17, c.accent, "音乐播放 · 云端原文件");
            label(vg, 479, 305, 30, c.ink, p.title.empty() ? v.mediaTitle : p.title, 602);
            if (!p.artist.empty()) label(vg, 479, 354, 21, c.sub, p.artist, 602);
            label(vg, 479, 417, 16, c.sub, p.wiliPolicy ? "在线播放 · libmpv" : "在线播放 · 不写入 SD 卡", 602);
        }
        if (direct) videoDrawn_ = true;
        else if (!music && upload(vg, v.video)) {
            image(vg, area, movie_);
            videoDrawn_ = true;
        }
        if (!full) {
            rect(vg, {0, 0, Width, 66}, 0, c.surface);
            drawQuarkMark(vg, 30, 18, .9f, theme_ == ThemeMode::Dark);
            label(vg, 80, 45, 27, c.ink, BrandName);
            label(vg, 220, 43, 20, c.ink, v.mediaTitle, 728);
            label(vg, 1245, 43, 15, c.sub, "云栈", 244, NVG_ALIGN_RIGHT);
            rect(vg, {0, FooterY, Width, Height - FooterY}, 0, c.surface);
            label(vg, 33, 698, 16, c.sub, music ?
                "A 播放 / 暂停    ← → 调进度    L / R 切歌（当前页）   ZL / ZR 倍速    − 诊断    B 返回" :
                "A 播放 / 暂停    ← → 调进度    X 全屏    Y 设置    − 诊断    B 返回");
            label(vg, 1261, 698, 16, c.sub, "+ 退出应用", 124, NVG_ALIGN_RIGHT);
        }
        const auto notice = playbackNotice(p, v.cancelling);
        if (!notice.text.empty()) {
            if (!notice.showError && notice.text == "加载中") {
                const float cx = static_cast<float>(area.middle());
                const float cy = area.y + area.h * 0.5f - 18.f;
                wili_anim::drawWiliSpinner(vg, cx, cy, 76.f, timeMs, nvgRGB(255, 255, 255), 1.f, true);
                const std::string text = "加载中  ·  " + wili_anim::formatNetSpeed(wili_anim::effectiveLiveSpeed(v));
                const Box pill{area.middle() - 120, area.y + area.h / 2 + 34, 240, 34};
                wili_anim::drawWiliShadow(vg, pill.x, pill.y, pill.w, pill.h, 6.f, 1.f, 12.f, 8.f, 0.32f);
                rect(vg, pill, 6, nvgRGBA(48, 48, 48, 178));
                label(vg, pill.middle(), pill.y + 23, 16, nvgRGB(255, 255, 255), text, pill.w - 16, NVG_ALIGN_CENTER);
            } else {
                const int w = notice.showError ? 610 : 184, h = notice.showError ? 84 : 56;
                const Box note{area.middle() - w / 2, area.y + (area.h - h) / 2, w, h};
                wili_anim::drawWiliShadow(vg, note.x, note.y, note.w, note.h, 12.f, 1.f, 14.f, 8.f, 0.3f);
                rect(vg, note, 12, c.surface);
                label(vg, note.middle(), note.y + (notice.showError ? 32 : 36), 21,
                      c.ink, notice.text, note.w - 24, NVG_ALIGN_CENTER);
                if (notice.showError)
                    label(vg, note.middle(), note.y + 62, 15, c.sub, explain(p.error), note.w - 42, NVG_ALIGN_CENTER);
            }
        }
#if defined(QDNX_HLS)
        if (v.cloudFallbackNotice && p.ready() && !p.error) {
            rect(vg, {454, 95, 372, 41}, 9, c.surface);
            label(vg, 640, 121, 17, c.accent, "转码流不可用，已回到原画", 346, NVG_ALIGN_CENTER);
        }
#endif
        if (v.modal != Modal::None || (full && !v.controls)) return;
        if (full) {
            auto plate = c.surface;
            plate.a = .92f;
            rect(vg, FullPanel, 19, plate);
            label(vg, 61, 585, 23, c.ink, v.mediaTitle, 1080);
            label(vg, 239, 657, 17, c.ink, speedLabel(p.speed) +
#if defined(QDNX_HLS)
                  "  ·  " + cloudSourceLabel(v),
#else
                  "  ·  云端原文件",
#endif
                  460);
        } else {
            label(vg, 1143, 396, 15, c.sub, "当前倍速", 110);
            label(vg, 1143, 429, 23, c.accent, speedLabel(p.speed), 110);
#if defined(QDNX_HLS)
            if (!music) {
                label(vg, 1143, 463, 15, c.sub, "当前画质", 110);
                label(vg, 1143, 492, 22, c.accent, hlsLabel(v.cloudSource), 110);
            }
#endif
        }
        progress(vg, v, p, full, c);
    }

    static void progress(NVGcontext* vg, const qdnx::View& v, const PlaybackStatus& p, bool full, const ChromeColors& c) {
        const auto seek = full ? SeekFull : SeekWindow;
        const Box bar{seek.x, full ? 607 : 640, seek.w, 7};
        const auto point = [&](double seconds) {
            return p.duration > 0 && std::isfinite(seconds) ?
                static_cast<int>(std::clamp(seconds / p.duration, 0., 1.) * bar.w) : 0;
        };
        rect(vg, bar, 4, c.track);
        for (std::size_t i = 0; i < p.cached.count; ++i) {
            const auto& range = p.cached.items[i];
            const auto start = point(range.start);
            rect(vg, {bar.x + start, bar.y, point(range.end) - start, bar.h}, 3, c.cached);
        }
        const auto played = point(p.position);
        rect(vg, {bar.x, bar.y, played, bar.h}, 4, c.accent);
        if (p.seekable) rect(vg, {bar.x + played - 5, bar.y - 2, 11, 11}, 6, c.accent);
        label(vg, full ? 61 : VideoArea.x, bar.y + 10, 16, full ? c.ink : c.sub, timeLabel(p.position), 77);
        label(vg, full ? 1216 : VideoArea.right(), bar.y + 10, 16, full ? c.ink : c.sub,
              p.duration > 0 ? timeLabel(p.duration) : "--:--", 77, NVG_ALIGN_RIGHT);
        const bool dragging = v.scrubFraction.has_value() && p.duration > 0.;
        const auto target = dragging ? std::optional<double>(*v.scrubFraction * p.duration) : p.seekTarget;
        if (!target || p.duration <= 0.) return;
        const int x = bar.x + point(*target);
        if (dragging) {
            const Box hint{std::clamp(x - 48, bar.x, bar.right() - 96), full ? 505 : 582, 96, 37};
            rect(vg, hint, 10, c.surface);
            label(vg, hint.middle(), hint.y + 25, 16, c.accent, timeLabel(*target), 72, NVG_ALIGN_CENTER);
        }
        rect(vg, {x - 4, bar.y - 4, 9, 15}, 4, c.ink);
        rect(vg, {x - 2, bar.y - 1, 5, 9}, 2, c.accent);
    }
};

// Actual Borealis Buttons for the new overlays. QDNX's normalized gestures own
// activation so a Switch touch captured by both runtimes cannot send two commands.
class StageView final : public brls::Box {
public:
    StageView(Renderer& renderer, const BorealisCallbacks& callbacks, ThemeMode theme) : theme_(theme) {
        setWidthPercentage(100);
        setHeightPercentage(100);
        // The stage stays alive across every overlay, even when there are no visible buttons.
        setFocusable(true);
        setHideHighlight(true);
        setHideClickAnimation(true);
        browser = new BrowserView(theme);
        layer(browser, Stage);
        surface = new Surface(renderer, callbacks, theme);
        layer(surface, Stage);
        for (int i = 0; i < 6; ++i) speeds[static_cast<std::size_t>(i)] = button(speedBox(i));
        for (int i = 0; i < 3; ++i) qualities[static_cast<std::size_t>(i)] = button(qualityBox(i));
#if defined(QDNX_HLS)
        qualityWaitCancel = button(QualityWaitCancel);
#endif
#if defined(QDNX_COMBINED)
        for (int i = 0; i < 6; ++i) aspects[static_cast<std::size_t>(i)] = button(aspectBox(i));
        for (int i = 0; i < 2; ++i) {
            tracks[static_cast<std::size_t>(i)] = button(trackBox(i));
            decoders[static_cast<std::size_t>(i)] = button(decoderBox(i));
        }
        optionConfig = button(OptionsConfig);
        for (int i = 0; i < 3; ++i) config[i] = button(configBox(i));
        configClose = button(ConfigClose);
#if defined(QDNX_WILI_SETTINGS)
        configDiagnostics = button(ConfigDiagnostics);
#endif
#endif
        optionClose = button(OptionsClose);
        optionDiag = button(OptionsDiag);
        mode = button(DiagMode);
        diagClose = button(DiagClose);
#if defined(QDNX_SPEED_DIAG)
        netClose = button(NetClose);
        netRun = button(NetRun);
#endif
#if defined(QDNX_TRY_HW)
        hw = button(DiagHardware);
#endif
        fullPause = button(FullPause);
        fullSettings = button(FullSettings);
        fullDiag = button(FullDiag);
        fullExit = button(FullExit);
        windowFull = button(VideoFull);
        windowPause = button(VideoPause);
        windowSettings = button(VideoSettings);
        windowBack = button(VideoBack);
        windowDiag = button(VideoDiag);
    }
    Surface* surface = nullptr;

    void setTheme(ThemeMode theme) {
        theme_ = theme;
        browser->setTheme(theme);
        surface->setTheme(theme);
    }

    void bind(const qdnx::View& v, bool changed) {
#if defined(QDNX_WILI_OSD)
        const bool wiliVideo = v.screen == Screen::Video;
        if (wiliVideo && wiliBound_) return; // All player controls are drawn by the fullscreen overlay.
        wiliBound_ = wiliVideo;
#else
        constexpr bool wiliVideo = false;
#endif
#if defined(QDNX_GL_FIX) || defined(QDNX_WILI_CORE)
        // Movie frames and time-pos updates do not change any button in the
        // normal player. Don't format/rebind the hidden settings on every vsync.
        if (v.screen == Screen::Video && v.playback && v.modal == Modal::None && !v.cloudSwitching) {
            const int key = int(v.fullscreen) | int(v.controls)<<1 | int(v.playback->paused)<<2 |
                int(v.playback->audioOnly)<<3 | int(theme_ == ThemeMode::Dark)<<4;
            if (plainControls_ == key) return;
            plainControls_ = key;
        } else plainControls_ = -1;
#endif
        if (changed) browser->bind(v);
        const bool setting = v.screen == Screen::Video && v.modal == Modal::VideoOptions
#if defined(QDNX_HLS)
            && !v.cloudSwitching
#endif
            ;
        for (std::size_t i = 0; i < speeds.size(); ++i)
            bindControl(speeds[i], setting, speedLabel(PlaybackSpeeds[i]), v.speedChoice == static_cast<int>(i),
                 v.optionRow == 0 && v.optionIndex == static_cast<int>(i));
#if defined(QDNX_HLS)
        for (int i = 0; i < static_cast<int>(qualities.size()); ++i) {
            const bool visible = setting && i < v.cloudQualities.options();
            const auto option = v.cloudQualities.at(i);
            bindControl(qualities[i], visible, visible ? hlsLabel(option) : "",
                        v.cloudSource.grade == option.grade, v.optionRow == 1 && v.optionIndex == i);
        }
        bindControl(qualityWaitCancel, !wiliVideo && v.cloudSwitching && v.modal != Modal::PlaybackDiag,
                    v.cancelling ? "正在取消…" : "B  取消");
#else
        constexpr const char* labels[]{"自动适配", "720p 输出", "480p 输出"};
        for (std::size_t i = 0; i < qualities.size(); ++i)
#if defined(QDNX_DEKO3D)
            bindControl(qualities[i], false, labels[i]);
#else
            bindControl(qualities[i], setting, labels[i], static_cast<int>(v.quality) == static_cast<int>(i),
                 v.optionRow == 1 && v.optionIndex == static_cast<int>(i));
#endif
#endif
#if defined(QDNX_COMBINED)
        constexpr const char* aspectLabels[]{"自动适配", "拉伸", "裁切填满", "4:3", "16:9", "水平镜像"};
        for (int i = 0; i < 6; ++i)
            bindControl(aspects[i], setting, aspectLabels[i], i == 5 ? v.mirror : i == static_cast<int>(v.aspect),
                        v.optionRow == 2 && v.optionIndex == i);
        for (int i = 0; i < 2; ++i) {
            bindControl(tracks[i], setting, setting ? trackLabel(v.playback, i == 1) : "",
                        false, v.optionRow == 3 && v.optionIndex == i);
            bindControl(decoders[i], setting, i == 0 ? "自动（优先硬解）" : "仅软解",
                        v.tryHardware == (i == 0), v.optionRow == 4 && v.optionIndex == i);
        }
        bindControl(optionConfig, setting, "L  播放器设置");
        const bool configuring = !wiliVideo && v.modal == Modal::PlayerConfig;
        const int cacheChoice = std::clamp(v.tuning.cacheChoice, 0, cacheChoices(v.nextMode) - 1);
        const auto cache = v.nextMode == PlaybackMode::Wiliwili ?
            (cacheChoice ? std::to_string(v.tuning.forwardMiB(v.nextMode)) + " MiB" : std::string("关闭（0 MiB）")) :
            cacheChoice ? std::to_string(PlaybackCacheMiB[cacheChoice]) + " MiB" :
                "自动（" + std::to_string(v.tuning.forwardMiB(v.nextMode)) + " MiB）";
#if defined(QDNX_WILI_SETTINGS)
        const bool play = v.settingsTab == SettingsTab::Playback;
        const auto focused = [&](int row) { return !v.settingsRail && v.configFocus == row; };
        constexpr const char* themes[]{"跟随主机", "浅色", "深色"};
        bindControl(config[0], configuring, play ? (v.tuning.lowQualityDecode ? "开启" : "关闭") :
                    themes[static_cast<int>(v.themeChoice)], play ? v.tuning.lowQualityDecode : v.themeChoice != ThemeChoice::System, focused(0));
        bindControl(config[1], configuring, play ? (v.tryHardware ? "自动（优先硬解）" : "关闭") :
                    (v.keepVideoControls ? "始终显示" : "自动隐藏"), play ? v.tryHardware : v.keepVideoControls, focused(1));
        bindControl(config[2], configuring, play ? cache : (v.uiSound ? "开启" : "关闭"),
                    play ? (cacheChoice != 0) : v.uiSound, focused(2));
        bindControl(configDiagnostics, configuring,
#if defined(QDNX_SPEED_DIAG)
                    v.screen != Screen::Video ? "Y  网速诊断" :
#endif
                    "Y  播放诊断");
#else
        bindControl(config[0], configuring, v.tuning.lowQualityDecode ? "开启" : "关闭", v.tuning.lowQualityDecode, v.configFocus == 0);
        bindControl(config[1], configuring, v.tryHardware ? "自动（优先硬解）" : "仅软解", v.tryHardware, v.configFocus == 1);
        bindControl(config[2], configuring, cache, cacheChoice != 0, v.configFocus == 2);
#endif
        bindControl(configClose, configuring, "B  返回");
#endif
        bindControl(optionClose, setting, "B  返回");
        bindControl(optionDiag, setting, "−  播放诊断");
        const bool diag = !wiliVideo && v.modal == Modal::PlaybackDiag;
#if defined(QDNX_WILI_CORE)
        bindControl(mode,false,"");
#elif defined(QDNX_PIPELINE_DIAG)
        bindControl(mode, diag && !v.working, v.nextClassicOutput ? "X  下次：B 经典软输出" : "X  下次：A OpenGL", true, true);
#else
        bindControl(mode, diag && !v.working && v.nextMode != PlaybackMode::Wiliwili,
                    std::string("X  下次：") + modeName(v.nextMode), true, true);
#endif
        bindControl(diagClose, diag, "B  关闭");
#if defined(QDNX_SPEED_DIAG)
        const bool net = v.modal == Modal::NetworkDiag;
        const bool canRun = net && !v.working && diagnosticFile(v.page, v.cursor);
        bindControl(netClose, net, v.cancelling ? "正在取消…" : v.working ? "B  取消" : "B  返回");
#if defined(QDNX_RANGE_DIAG)
        bindControl(netRun, canRun, "A  对比单 / 双连接", true, true);
#else
        bindControl(netRun, canRun, v.network.test.bytes ? "A  重新测速" : "A  开始测速", true, true);
#endif
#endif
#if defined(QDNX_COMBINED)
        bindControl(hw, diag && !v.working, "Y  播放设置");
#elif defined(QDNX_TRY_HW)
        bindControl(hw, diag, v.tryHardware ? "Y  下次：尝试硬解" : "Y  下次：仅软解");
#endif
        const bool video = !wiliVideo && v.screen == Screen::Video && v.modal == Modal::None && v.playback
#if defined(QDNX_HLS)
            && !v.cloudSwitching
#endif
            ;
        const bool full = video && v.fullscreen && v.controls;
        const bool window = video && !v.fullscreen;
        const bool pause = v.playback && v.playback->paused;
        const bool music = v.playback && v.playback->audioOnly;
        bindControl(fullPause, full, pause ? "A  继续播放" : "A  暂停", true, true);
        bindControl(fullSettings, full, "Y  设置");
        bindControl(fullDiag, full, "−  诊断");
        bindControl(fullExit, full, "X  退出全屏");
        bindControl(windowFull, window, music ? "L  上一首" : "X  全屏", true, true);
        bindControl(windowPause, window, pause ? "A  继续" : "A  暂停");
        bindControl(windowSettings, window, music ? "R  下一首" : "Y  设置");
        bindControl(windowBack, window, "B  返回");
        bindControl(windowDiag, window, "−  诊断");
    }

private:
#if defined(QDNX_WILI_OSD)
    bool wiliBound_ = false;
#endif
#if defined(QDNX_GL_FIX) || defined(QDNX_WILI_CORE)
    int plainControls_ = -1;
#endif
    ThemeMode theme_;
    BrowserView* browser = nullptr;
    struct Control {
        brls::Button* view = nullptr;
        std::string label;
        bool visible = false, selected = false, focus = false;
        ThemeMode paintedMode = ThemeMode::Light;
    };
    std::array<Control, 6> speeds;
    std::array<Control, 3> qualities;
#if defined(QDNX_HLS)
    Control qualityWaitCancel;
#endif
#if defined(QDNX_COMBINED)
    std::array<Control, 6> aspects;
    std::array<Control, 2> tracks, decoders;
    std::array<Control, 3> config;
    Control configClose, optionConfig;
#if defined(QDNX_WILI_SETTINGS)
    Control configDiagnostics;
#endif
#endif
    Control optionClose, optionDiag, mode, diagClose, fullPause, fullSettings, fullDiag, fullExit;
#if defined(QDNX_SPEED_DIAG)
    Control netClose, netRun;
#endif
    Control windowFull, windowPause, windowSettings, windowBack, windowDiag;
#if defined(QDNX_TRY_HW)
    Control hw;
#endif

    void layer(brls::View* view, qdnx::Box b) {
        view->setPositionType(brls::PositionType::ABSOLUTE);
        view->setPositionLeft(b.x);
        view->setPositionTop(b.y);
        view->setDimensions(b.w, b.h);
        addView(view);
    }

    Control button(qdnx::Box b) {
        auto* view = new brls::Button();
        view->setStyle(&buttonStyles().front());
        view->setCornerRadius(7);
        view->setPadding(0);
        view->setFontSize(16);
        view->setFocusable(false);
        view->setHideClickAnimation(true);
        view->setHideHighlight(true);
        view->setVisibility(brls::Visibility::INVISIBLE);
        layer(view, b);
        return {view, {}, false, false, false, theme_};
    }

    void bindControl(Control& c, bool visible, std::string text, bool selected = false, bool focus = false) {
        if (visible != c.visible) {
            c.view->setVisibility(visible ? brls::Visibility::VISIBLE : brls::Visibility::INVISIBLE);
            c.visible = visible;
        }
        if (!visible) return;
        if (c.paintedMode == theme_ && c.label == text && c.selected == selected && c.focus == focus) return;
        c.paintedMode = theme_;
        c.selected = selected;
        c.focus = focus;
        c.label = std::move(text);
        c.view->setText(c.label);
        // Button::setTextColor calls applyStyle and resets the background. Apply one complete style.
        c.view->setStyle(&buttonStyles()[buttonPaletteIndex(selected, focus)]);
        c.view->setBorderThickness(focus ? 2.5f : 1.f);
    }
};

}

int runBorealis(Renderer& legacy, const BorealisCallbacks& app) {
    brls::Logger::setLogLevel(brls::LogLevel::LOG_ERROR);
    if (!brls::Application::init()) return 1;
    // Strategy A: keep Switch system shared Chinese font on real consoles with firmware
    // (zero extra RAM); automatically fall back to bundled NotoSansSC in RomFS when
    // system Simplified Chinese glyphs are absent (e.g., emulators without firmware).
    const bool useBundledFont = !switchSharedChineseAvailable() && access(BundledChineseFontPath, F_OK) == 0;
    if (useBundledFont) {
        brls::FontLoader::USER_FONT_PATH = BundledChineseFontPath;
    }
    brls::Application::createWindow("云栈");
    if (useBundledFont) {
        if (NVGcontext* vg = brls::Application::getNVGContext()) {
            int zhId = brls::Application::getFont(brls::FONT_CHINESE_SIMPLIFIED);
            if (zhId < 0) {
                brls::Application::loadFontFromFile(brls::FONT_CHINESE_SIMPLIFIED, BundledChineseFontPath);
                zhId = brls::Application::getFont(brls::FONT_CHINESE_SIMPLIFIED);
            }
            int regId = brls::Application::getFont(brls::FONT_REGULAR);
            if (regId < 0 && zhId >= 0) {
                brls::Application::loadFontFromFile(brls::FONT_REGULAR, BundledChineseFontPath);
                regId = brls::Application::getFont(brls::FONT_REGULAR);
            }
            if (zhId >= 0) {
                if (regId >= 0 && regId != zhId) {
                    nvgAddFallbackFontId(vg, zhId, regId);
                    nvgAddFallbackFontId(vg, regId, zhId);
                }
                const int fallbacks[]{
                    brls::Application::getFont(brls::FONT_CHINESE_SIMPLIFIED_EXT),
                    brls::Application::getFont(brls::FONT_CHINESE_TRADITIONAL),
                    brls::Application::getFont(brls::FONT_KOREAN_REGULAR),
                    brls::Application::getFont(brls::FONT_SWITCH_ICONS),
                    brls::Application::getFont(brls::FONT_MATERIAL_ICONS),
                };
                for (int fb : fallbacks) {
                    if (fb >= 0 && fb != zhId) nvgAddFallbackFontId(vg, zhId, fb);
                    if (fb >= 0 && regId >= 0 && fb != regId) nvgAddFallbackFontId(vg, regId, fb);
                }
            }
        }
    }
    UiSoundEngine uiSound;
    uiSound.setEnabled(app.view().uiSound);
    HostTheme hostTheme;
    const auto hostInitial = hostTheme.get(armTicksToNs(armGetSystemTick()) / 1'000'000);
    auto theme =
#if defined(QDNX_WILI_SETTINGS)
        selectedTheme(app.view().themeChoice, hostInitial);
#else
        hostInitial;
#endif
    applyPlatformTheme(theme);
    brls::Application::setGlobalQuit(false);
    brls::Application::getWindowShouldCloseEvent()->subscribe([&app] {
        if (app.closing) app.closing();
    });
    // Use one Borealis/OpenGL window. HID input is consumed by QDNX's existing command
    // model to preserve the old bindings and precisely match the controls' layout.
    PadState pad{};
    padInitializeAny(&pad);
    hidInitializeTouchScreen();
    TouchInput touch;
    auto* stage = new StageView(legacy, app, theme);
    brls::Application::pushActivity(new brls::Activity(stage), brls::TransitionAnimation::NONE);
    // QDNX owns HID and gesture routing. Prevent Borealis from dispatching the same frame twice
    // or entering its touch-to-gamepad focus path while QDNX is switching overlays.
    brls::Application::blockInputs(true);
    bool initial = true;
    bool mediaActive = false;
    for (;;) {
        const bool keepAwake = app.view().screen == Screen::Video && app.view().playback &&
            !app.view().playback->paused && !app.view().playback->ended && !app.view().playback->error;
        if (keepAwake != mediaActive) {
            mediaActive = keepAwake;
            appletSetMediaPlaybackState(mediaActive);
        }
        const auto now = armTicksToNs(armGetSystemTick()) / 1'000'000;
        const auto nextTheme =
#if defined(QDNX_WILI_SETTINGS)
            selectedTheme(app.view().themeChoice, hostTheme.get(now
#if defined(QDNX_GL_FIX) || defined(QDNX_WILI_CORE)
                , app.view().screen != Screen::Video
#endif
                ));
#else
            hostTheme.get(now);
#endif
        const bool themeChanged = nextTheme != theme;
        if (themeChanged) {
            theme = nextTheme;
            applyPlatformTheme(theme);
            stage->setTheme(theme);
        }
        padUpdate(&pad);
        const auto down = padGetButtonsDown(&pad);
        HidTouchScreenState state{};
        unsigned fingers = 0;
        Point p;
        if (hidGetTouchScreenStates(&state, 1) && state.count > 0) {
            fingers = static_cast<unsigned>(state.count);
            p = {static_cast<int>(state.touches[0].x), static_cast<int>(state.touches[0].y)};
        }
        const auto input = down ? touch.interrupt(fingers) : touch.update(app.view(), fingers, p);
        // A previously held direction must not move selection between a tap and its confirm.
        const auto held = !down && (fingers || input.command != TouchCommand::None) ? 0 : padGetButtons(&pad);
        const auto audioBefore = UiAudioSnapshot::capture(app.view());
        bool nameScrolled = false;
        if (showsFileNameDialog(app.view()) && !app.view().working) {
            constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
            constexpr auto dn = HidNpadButton_Down | HidNpadButton_StickLDown;
            const int lines = input.command == TouchCommand::FileNameScroll ? input.value :
                              (down & dn ? 1 : 0) - (down & up ? 1 : 0);
            if (lines) {
                stage->surface->scrollName(app.view().modal, lines);
                nameScrolled = true;
            }
        }
        bool changed = app.tick(down, held, now, input);
        if (app.view().exitRequested) {
            uiSound.play(brls::SOUND_BACK);
            brls::Application::quit();
        } else {
            dispatchUiSound(uiSound, audioBefore, UiAudioSnapshot::capture(app.view()),
                            down, held, input, changed, now, nameScrolled);
        }
        if (changed) stage->surface->dirty();
        stage->bind(app.view(), changed || initial || themeChanged);
        initial = false;
        const auto beforeDraw = clockUs();
#if defined(QDNX_WILI_CORE)
        WindowReceipt receipt{app,beforeDraw}; currentReceipt=&receipt;
        const bool running=brls::Application::mainLoop();
        currentReceipt=nullptr;
        if (!running) break;
#else
        if (!brls::Application::mainLoop()) break; // Owns and destroys stage and its textures.
        if (stage->surface->videoDrawn()) {
            const auto drawn = stage->surface->composition();
            const auto afterDraw = clockUs();
            // The residual includes Borealis frame and swap work, not just the driver submit.
            app.presented(afterDraw, drawn, afterDraw - beforeDraw > drawn ? afterDraw - beforeDraw - drawn : 0);
        }
#endif
    }
    if (mediaActive) appletSetMediaPlaybackState(false);
    return 0;
}

}
