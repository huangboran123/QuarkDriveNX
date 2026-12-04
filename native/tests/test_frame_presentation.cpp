// Real local media and libmpv, no sockets, account, mock clock or Switch GPU.
// Compare .5's default and upstream's legacy fast path. Both passes draw
// directly every nominal 60 Hz refresh, through the same libmpv / Mesa route.
#include "qdnx_playback.hpp"
#include "qdnx_wili_video.hpp"
#include "qdnx_wili_gl.hpp"
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace qdnx;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr int W = 640, H = 360;
void check(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); }
}
void wake(void* p) { static_cast<std::atomic_bool*>(p)->store(true); }
struct Stats {
    unsigned refreshes = 0, flagged = 0, unique = 0, blanks = 0;
    std::int64_t decoderDrops = -1, outputDrops = -1;
    double fps = 0., maxGap = 0., firstMs = 0.;
};

void* glProc(void*, const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); }
Stats play(const char* path, bool fast, EGLDisplay display, EGLSurface surface, bool useWiliFbo = false) {
    Stats s;
    auto* player = mpv_create();
    check(player, "mpv_create");
    for (const auto& [k, v] : {std::pair{"config","no"}, {"terminal","no"}, {"load-scripts","no"},
             {"vo","libmpv"}, {"ao","null"}, {"hwdec","no"}, {"keep-open","yes"}, {"cache","no"},
             {"video-timing-offset","0"}, {"vd-lavc-threads","4"}, {"osd-level","0"}, {"pause","yes"}})
        check(mpv_set_option_string(player, k, v) >= 0, k);
    const auto set = [&](const char* k, const char* v) { return mpv_set_option_string(player, k, v); };
    if (fast) check(wiliFastOutput(mpv_client_api_version(), set) >= 0, "apply upstream GPU options");
    check(set("vd-lavc-fast", fast ? "yes" : "no") >= 0 &&
          set("vd-lavc-skiploopfilter", fast ? "all" : "default") >= 0, "decoder options");
    check(mpv_initialize(player) >= 0, "initialize");
    if (fast && mpv_client_api_version() < MPV_MAKE_VERSION(2,2)) {
        for (const auto& [k, v] : {std::pair{"options/dscale","bilinear"}, {"options/hdr-compute-peak","no"},
                                  {"options/correct-downscaling","no"}, {"options/vd-lavc-fast","yes"}}) {
            char* value = mpv_get_property_string(player, k);
            check(value && std::string_view(value) == v, k);
            mpv_free(value);
        }
    }
    for (const auto& [id, name] : {std::pair{1,"eof-reached"}, {2,"decoder-frame-drop-count"}, {3,"frame-drop-count"}})
        check(mpv_observe_property(player, id, name, id == 1 ? MPV_FORMAT_FLAG : MPV_FORMAT_INT64) >= 0, name);
    int advanced = 1;
    mpv_opengl_init_params loader{}; loader.get_proc_address = glProc;
    mpv_render_param init[]{{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
                            {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &loader},
                            {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced}, {}};
    mpv_render_context* render = nullptr;
    check(mpv_render_context_create(&render, player, init) >= 0, "create headless GL render context");
    std::atomic_bool dirty{false};
    mpv_render_context_set_update_callback(render, wake, &dirty);
    const char* cmd[]{"loadfile", path, nullptr};
    check(mpv_command_async(player, 10, cmd) >= 0, "load local movie");
    std::vector<std::uint32_t> screen(W * H);
    mpv_opengl_fbo fbo{0, W, H, GL_RGBA8};
    WiliGlSurface video;
    if (useWiliFbo) check(video.prepare(W, H), "create release FBO and quad");
    mpv_render_param params[]{{MPV_RENDER_PARAM_OPENGL_FBO, &fbo}, {}};
    const auto start = Clock::now();
    auto next = start, first = start, last = start, resume = start;
    std::uint64_t previousHash = 0;
    bool eof = false, resumed = false;
    unsigned finalPaints = 0;
    do {
        for (;;) {
            const auto* e = mpv_wait_event(player, 0);
            if (e->event_id == MPV_EVENT_NONE) break;
            if (e->event_id == MPV_EVENT_END_FILE) {
                const auto* end = static_cast<const mpv_event_end_file*>(e->data);
                check(end && end->error >= 0, "end file error");
            }
            if (e->event_id != MPV_EVENT_PROPERTY_CHANGE) continue;
            const auto* p = static_cast<const mpv_event_property*>(e->data);
            if (!p || !p->data) continue;
            if (e->reply_userdata == 1 && p->format == MPV_FORMAT_FLAG) eof = *static_cast<int*>(p->data);
            if (e->reply_userdata == 2 && p->format == MPV_FORMAT_INT64) s.decoderDrops = *static_cast<std::int64_t*>(p->data);
            if (e->reply_userdata == 3 && p->format == MPV_FORMAT_INT64) s.outputDrops = *static_cast<std::int64_t*>(p->data);
        }
        const bool pending = dirty.exchange(false) && (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME);
        ++s.refreshes;
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        mpv_render_frame_info info{};
        const bool known = pending &&
            mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) >= 0;
        if (newMoviePicture(pending, known, info)) ++s.flagged;
        if (useWiliFbo) {
            if (pending) check(video.render(render) >= 0, "render mpv update to release FBO");
            video.draw(-1, -1, 1, 1);
        } else {
            check(mpv_render_context_render(render, params) >= 0, "render local movie");
            mpv_render_context_report_swap(render);
        }
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, screen.data());
        check(glGetError() == GL_NO_ERROR && eglSwapBuffers(display, surface), "read / submit visible frame");
        // Independently inspect *visible pixel values*, not just callbacks or time-pos.
        std::uint64_t hash = 14695981039346656037ULL;
        std::uint32_t color = 0;
        for (std::size_t i = 0; i < screen.size(); i += 13) {
            auto rgb = screen[i] & 0xffffff;
            hash = (hash ^ rgb) * 1099511628211ULL;
            color |= rgb;
        }
        const auto now = Clock::now();
        if (!color && s.unique) ++s.blanks;
        if (color && (!s.unique || previousHash != hash)) {
            if (!s.unique) {
                first = now;
                s.firstMs = std::chrono::duration<double,std::milli>(first-start).count();
            } else if (resumed) {
                s.maxGap = std::max(s.maxGap, std::chrono::duration<double,std::milli>(now-last).count());
            }
            last = now; previousHash = hash; ++s.unique;
        }
        // Pre-roll to the first visible picture. Don't count shader compilation
        // and cold file startup as a mid-movie stall, or the controlled pause in the FPS.
        if (s.unique && !resumed && now - first >= 250ms) {
            int unpause = 0;
            check(mpv_set_property_async(player, 11, "pause", MPV_FORMAT_FLAG, &unpause) >= 0, "resume");
            resume = last = now;
            resumed = true;
        }
        if (eof && ++finalPaints == 2) break; // let the last pending picture reach the framebuffer
        // No catch-up burst if the host missed a refresh deadline.
        do { next += 16667us; } while (next <= now);
        std::this_thread::sleep_until(next);
    } while (Clock::now() - start < 21s);
    if (resumed && s.unique > 1 && last > resume)
        s.fps = (s.unique - 1) / std::chrono::duration<double>(last - resume).count();
    mpv_render_context_set_update_callback(render, nullptr, nullptr);
    mpv_render_context_free(render);
    video.reset();
    mpv_terminate_destroy(player);
    std::printf("%s: screen=%u flagged=%u distinct_pixels=%u fps=%.2f "
        "first_ms=%.1f max_gap_ms=%.1f decoder_drop=%lld vo_drop=%lld blank_after_start=%u\n",
        useWiliFbo ? "opengl-fbo30" : fast ? "upstream-fast" : "previous-default", s.refreshes, s.flagged, s.unique, s.fps, s.firstMs, s.maxGap,
        static_cast<long long>(s.decoderDrops), static_cast<long long>(s.outputDrops), s.blanks);
    check(eof, "must reach natural EOF");
    return s;
}
}

int main(int argc, char** argv) {
    const bool reverse = argc == 3 && std::string_view(argv[2]) == "--reverse";
    const bool fbo30 = argc == 3 && std::string_view(argv[2]) == "--wili-fbo30";
    check(argc == 2 || reverse || fbo30, "local HEVC fixture [--reverse | --wili-fbo30] required");
    mpv_render_frame_info f{};
    f.flags = MPV_RENDER_FRAME_INFO_PRESENT | MPV_RENDER_FRAME_INFO_REPEAT;
    check(!newMoviePicture(true, true, f), "repeated picture isn't new");
    f.flags = MPV_RENDER_FRAME_INFO_PRESENT | MPV_RENDER_FRAME_INFO_REDRAW;
    check(!newMoviePicture(true, true, f), "redraw isn't new");
    check(defaultPlaybackTuning(PlaybackMode::Wiliwili).lowQualityDecode &&
          !defaultPlaybackTuning(PlaybackMode::Optimized).lowQualityDecode, "only change wili edition's default");
    unsigned calls = 0;
    check(wiliFastOutput(MPV_MAKE_VERSION(2, 2), [&](const char* k, const char* v) {
        ++calls; return std::string_view(k) == "profile" && std::string_view(v) == "fast" ? 0 : -1;
    }) == 0 && calls == 1, "upstream API 2.2+ profile");
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    check(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "init EGL");
    const EGLint cfg[]{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLint n = 0; EGLConfig config{};
    check(eglChooseConfig(display, cfg, &config, 1, &n) && n == 1, "select config");
    const EGLint dims[]{EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_NONE};
    const auto surface = eglCreatePbufferSurface(display, config, dims);
    const auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    check(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT &&
          eglMakeCurrent(display, surface, surface, context), "make EGL current");
    const auto first = play(argv[1], reverse || fbo30, display, surface, fbo30);
    const auto second = fbo30 ? first : play(argv[1], !reverse, display, surface);
    const auto& a = reverse ? second : first;
    const auto& b = reverse ? first : second;
    check(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) &&
          eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display), "close EGL");
    if (fbo30) {
        check(first.unique > 60 && first.unique <= 120 && !first.blanks, "4K30 produced real pictures without a blank refresh");
        check(std::abs(int(first.flagged) - int(first.unique)) <= 2, "release FBO distinct picture count");
        return 0;
    }
    // Wall-clock throughput depends on the host. Check both modes decoded real changing images;
    // record actual FPS/drops/gaps rather than declaring Switch smoothness from this test.
    check(a.unique > 48 && b.unique > 48 && b.unique <= 144, "moving pictures in both runs");
    if (b.outputDrops >= 0 && b.decoderDrops >= 0)
        check(b.unique + b.outputDrops + b.decoderDrops >= 141, "missing movie pictures should be accounted for");
    check(std::abs(int(b.flagged) - int(b.unique)) <= 2, "new-picture reports match independent pixel changes");
    check(!b.blanks, "no blank redraws after first picture");
}
