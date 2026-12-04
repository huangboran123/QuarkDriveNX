#include "memory_origin.hpp"
#include "qdnx_playback.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;

int main(int argc, char** argv) {
    REQUIRE(argc == 2);
    MemoryOrigin origin;
    std::ifstream movie(argv[1], std::ios::binary);
    origin.file.assign(std::istreambuf_iterator<char>(movie), std::istreambuf_iterator<char>());
    REQUIRE(!origin.file.empty());
    Client client(origin, requestId);
    std::atomic_bool cancel{false};
    const Entry entry{"test-file", "样片.mp4", origin.file.size(), false};
    const auto pump = [](Player& player, auto predicate, auto limit, EGLDisplay display, EGLSurface surface) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        do {
            player.pulse();
            if (player.frame().pixels || player.frame().texture) {
                if (display != EGL_NO_DISPLAY) REQUIRE(eglSwapBuffers(display, surface) == EGL_TRUE);
                player.presented(clockUs(), 0, 0);
            }
            if (predicate()) return true;
            if (player.status().error || player.status().ended) break;
            std::this_thread::sleep_for(8ms);
        } while (std::chrono::steady_clock::now() < deadline);
        const auto report = player.report();
        std::cerr << "stage=" << static_cast<int>(report.stage)
                  << " error=" << static_cast<int>(report.failure.kind)
                  << " mpv=" << report.failure.service << " loaded=" << player.status().loaded
                  << " position=" << player.status().position << " seekable=" << player.status().seekable << '\n';
        return false;
    };
    {
        std::cerr << "Checking CPU output fallback without an OpenGL context\n";
        auto source = prepareVideo(client, entry, cancel);
        REQUIRE(source);
        Player player(client);
        const auto start = player.start(std::move(source.value), VideoDecoder::Software);
        if (start) std::cerr << "MPV fallback initialization failed: " << start.service << '\n';
        REQUIRE(!start);
        REQUIRE(player.report().gpuFallback && !player.report().gpuOutput);
        REQUIRE(player.report().backend == RenderBackend::Cpu);
        REQUIRE(pump(player, [&] { return player.frame().pixels != nullptr; }, 10s, EGL_NO_DISPLAY, EGL_NO_SURFACE));
        player.requestStop();
        REQUIRE(pump(player, [&] { return player.status().ended; }, 3s, EGL_NO_DISPLAY, EGL_NO_SURFACE));
    }
    std::cerr << "Creating a headless OpenGL context\n";
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    REQUIRE(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr));
    REQUIRE(eglBindAPI(EGL_OPENGL_API));
    const EGLint cfg[]{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLint count = 0;
    EGLConfig config{};
    REQUIRE(eglChooseConfig(display, cfg, &config, 1, &count) && count == 1);
    const EGLint dims[]{EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE};
    const auto surface = eglCreatePbufferSurface(display, config, dims);
    const EGLint attrs[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_NONE};
    const auto context = eglCreateContext(display, config, EGL_NO_CONTEXT, attrs);
    REQUIRE(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    {
        std::cerr << "Checking advanced FBO output and seek\n";
        auto source = prepareVideo(client, entry, cancel);
        REQUIRE(source);
        Player player(client);
        const auto start = player.start(std::move(source.value), VideoDecoder::Software, {true, 2});
        if (start) std::cerr << "MPV OpenGL initialization failed: " << start.service << '\n';
        REQUIRE(!start);
        std::cerr << "Waiting for first GL frame\n";
        REQUIRE(player.report().gpuOutput && !player.report().gpuFallback);
        REQUIRE(player.report().backend == RenderBackend::OpenGL);
        const auto& status = player.status();
        REQUIRE(pump(player, [&] { return player.frame().texture && status.seekable && status.duration > 6.; }, 10s, display, surface));
        REQUIRE(!player.frame().pixels && player.report().firstFrameUs && player.report().cacheMiB == 16);
        std::cerr << "Checking FBO resize and seek\n";
        player.setDisplay(DisplayQuality::Economy, true);
        REQUIRE(pump(player, [&] { return player.frame().width == 854 && player.frame().height == 480; }, 2s, display, surface));
        REQUIRE(player.seekTo(.55));
        REQUIRE(pump(player, [&] { return !status.seekTarget && status.position > 5.; }, 5s, display, surface));
        player.requestStop();
        REQUIRE(pump(player, [&] { return status.ended; }, 3s, display, surface));
        std::cerr << "Closing OpenGL player\n";
    }
    REQUIRE(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    REQUIRE(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
}
