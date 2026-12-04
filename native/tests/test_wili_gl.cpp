#include "hls_memory_origin.hpp"
#include "qdnx_playback.hpp"
#if defined(QDNX_WILI_CORE)
#include "qdnx_wili_core.hpp"
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <array>
#include <cmath>

using namespace qdnx;
using namespace std::chrono_literals;
namespace {
constexpr int W = 640, H = 360;
using Pixel = std::array<unsigned char, 4>;
Pixel pixel(int x, int y) {
    Pixel color{}; glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, color.data()); return color;
}
struct Screen {
    EGLDisplay display;
    EGLSurface surface;
    bool full = false;
    float scale = .5f;
    Player* submitted = nullptr;
    bool draw(Player& p) {
        p.pulse();
        glViewport(0, 0, W, H);
        glClearColor(0.f, 1.f, 0.f, 1.f); glClear(GL_COLOR_BUFFER_BIT);
        const bool drew = p.drawWiliGl(full, scale);
        submitted = drew ? &p : nullptr;
        return drew;
    }
    void flip() {
        REQUIRE(glGetError() == GL_NO_ERROR && eglSwapBuffers(display, surface));
        if (submitted) submitted->presented(clockUs(), 0, 0);
        submitted = nullptr;
#if defined(QDNX_WILI_CORE)
        wiliTestEndFrame();
#endif
    }
    template<class F> void until(Player& p, F condition, std::chrono::milliseconds max = 6s) {
        const auto until = std::chrono::steady_clock::now() + max;
        do {
            bool drew = draw(p);
            const bool ok = condition(drew);
            // Take the predicate and the terminal state from the same tick.
            // In MPVCore, flip() dispatches even the asynchronous STOP reply.
            if (!ok && (p.status().error || p.status().ended)) {
                std::cerr << "Premature end: kind=" << int(p.status().error.kind) << " pos="
                          << p.status().position << " paused=" << p.status().paused << '\n';
                REQUIRE(false);
            }
            flip();
            if (ok) return;
            std::this_thread::sleep_for(14ms);
        } while (std::chrono::steady_clock::now() < until);
        std::cerr << "GL timeout: pos=" << p.status().position << " loaded=" << p.status().loaded
                  << " ready=" << p.status().hasFrame << " paused=" << p.status().paused << '\n';
        REQUIRE(false);
    }
    void stop(Player& p) {
        p.requestStop();
        until(p, [&](bool){return p.status().ended;});
    }
};
}
int main(int argc, char** argv) {
    REQUIRE(argc == 3);
    MemoryOrigin raw;
    std::ifstream input(argv[1], std::ios::binary);
    raw.file.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    REQUIRE(!raw.file.empty());
    Client original(raw, requestId);
    Entry file{"test-file", "方向与暂停.mp4", raw.file.size(), false};
    std::atomic_bool cancel{false};
    const auto mode = PlaybackMode::Wiliwili;
    const auto tuning = defaultPlaybackTuning(mode);
    {
        auto src = prepareVideo(original, file, cancel, {mode});
        REQUIRE(src);
        Player p(original);
#if defined(QDNX_WILI_CORE)
        REQUIRE(p.start(std::move(src.value),VideoDecoder::PreferHardware,tuning).kind==Error::VideoOutput);
#else
        REQUIRE(!p.start(std::move(src.value), VideoDecoder::PreferHardware, tuning));
        REQUIRE(p.report().backend == RenderBackend::Cpu && p.report().gpuFallback);
#endif
        REQUIRE(!p.drawWiliGl(true, 1.f)); // no GL context; not a disguised Deko3D fallback
        p.requestStop();
    }
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    REQUIRE(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API));
    const EGLint cfg[]{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLint count; EGLConfig config{};
    REQUIRE(eglChooseConfig(display, cfg, &config, 1, &count) && count == 1);
    const EGLint dims[]{EGL_WIDTH,W,EGL_HEIGHT,H,EGL_NONE}, version[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_NONE};
    const auto surface = eglCreatePbufferSurface(display, config, dims);
    const auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    REQUIRE(context != EGL_NO_CONTEXT && surface != EGL_NO_SURFACE && eglMakeCurrent(display,surface,surface,context));
    Screen screen{display,surface};
    PlaybackStart selection;
    {
        auto src = prepareVideo(original, file, cancel, {mode});
        REQUIRE(src);
        Player p(original);
        REQUIRE(!p.start(std::move(src.value), VideoDecoder::Software, tuning));
        REQUIRE(p.report().backend == RenderBackend::OpenGL && !p.report().gpuFallback);
        screen.until(p, [&](bool drew){ return drew && p.frame().width == 480 && p.frame().height == 270 && p.status().position > .1; });
        REQUIRE(!p.frame().pixels && p.frame().texture != 0);
        // The window is at (80,41) top-left on the 640x360 test display.
        // With glReadPixels' bottom-left origin, red is at y=300 and blue at y=60.
        REQUIRE(screen.draw(p));
        const auto top = pixel(320,300), bottom = pixel(320,60), outside = pixel(4,4);
        screen.flip();
        std::cerr << "RGB orientation top/bottom: " << int(top[0]) << '/' << int(top[2]) << " "
                  << int(bottom[0]) << '/' << int(bottom[2]) << '\n';
        REQUIRE(top[0] > 180 && top[2] < 45 && bottom[2] > 160 && bottom[0] < 45 && outside[1] > 240);
        screen.until(p, [&](bool){
            const auto report = p.report();
            return report.pictures && report.sourceFps && std::abs(*report.sourceFps - 30.) < 1. &&
                   report.pictures->fps >= 18. && report.pictures->fps <= 31.;
        });
        REQUIRE(p.setSpeed(1.5) && p.togglePause());
        screen.until(p,[&](bool drew){return drew && p.status().paused && p.status().speed == 1.5;});
        screen.full = true;
        screen.scale = 1.5f; // dock-size FBO, with no new movie frames arriving
        p.setDisplay(DisplayQuality::Automatic, true);
        screen.until(p,[&](bool drew){return drew && p.frame().width == 1920 && p.frame().height == 1080;});
        REQUIRE(screen.draw(p));
        const auto red = pixel(5,H-12), blue = pixel(5,10);
        screen.flip();
        REQUIRE(red[0] > 180 && blue[2] > 160);
        for (int i = 0; i < 5; ++i) { REQUIRE(screen.draw(p)); REQUIRE(pixel(5,H-12) == red); screen.flip(); }
        REQUIRE(p.seekTo(.52));
        screen.until(p,[&](bool drew){return drew && !p.status().seekTarget && p.status().position > 4.;});
        REQUIRE(p.status().paused && !p.report().pictures);
        selection = {p.status().position, p.status().speed, p.status().paused};
        screen.stop(p);
    }
    fixtures::MemoryHls hls;
    hls.install(argv[2], "high"); hls.install(argv[2], "super"); hls.rangeForSuper = true;
    Client cloud(hls, requestId);
    const Entry episode{fixtures::Fid, "云端档位.mp4", {}, false};
    auto catalog = cloud.discoverHls(fixtures::Fid, cancel);
    REQUIRE(catalog && catalog.value.options() == 3);
    screen.scale = .5f;
    for (const auto quality : {fixtures::High, fixtures::Super}) {
        auto src = prepareHlsVideo(cloud, episode, quality, selection.position, cancel, {mode});
        REQUIRE(src);
        Player p(cloud);
        REQUIRE(!p.start(std::move(src.value), VideoDecoder::Software, tuning, selection));
        screen.until(p,[&](bool drew){
            return drew && p.status().paused && p.status().sourceHeight == quality.height &&
                std::abs(p.status().position - selection.position) < .4;
        });
        REQUIRE(p.report().backend == RenderBackend::OpenGL && p.status().speed == selection.speed && !p.frame().pixels);
        REQUIRE(screen.draw(p));
        const auto sample = pixel(W/2,H/2);
        screen.flip();
        REQUIRE(!(sample[0] == 0 && sample[1] == 255 && sample[2] == 0));
        REQUIRE(p.togglePause());
        screen.until(p,[&](bool drew){return drew && p.status().position > selection.position + .2;});
        screen.stop(p);
    }
    REQUIRE(hls.rangedPayloads > 0);
    REQUIRE(eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    REQUIRE(eglDestroyContext(display,context) && eglDestroySurface(display,surface) && eglTerminate(display));
}
