#include "qdnx_gl_worker.hpp"
#include "qdnx_wili_gl.hpp"
#include "qdnx_wili_video.hpp"
#include "qdnx_playstats.hpp"

#if defined(QDNX_HEADLESS_GL)
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#else
#include <glad/glad.h>
#endif
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <mpv/render_gl.h>
#include <pthread.h>
#include <array>
#include <condition_variable>
#include <mutex>
#include <utility>

namespace qdnx {
namespace {
void* proc(void*, const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); }
}

struct GlMovieWorker::Impl {
    enum State { Free, Writing, Ready, Front, Retired };
    struct Slot {
        WiliGlSurface surface; // only touched by the producer; FBOs aren't shareable
        State state = Free;
        GLsync fence = nullptr; // Ready: producer->window. Retired: window->producer.
        Frame frame;
        std::uint64_t seq = 0;
    };
    std::array<Slot, 3> slots{};
    std::mutex m;
    std::condition_variable cv;
    pthread_t thread{};
    mpv_handle* handle;
    EGLDisplay display;
    EGLContext parent;
    EGLConfig config{};
    GLuint witness = 0, producerProbeTex = 0;
    GLsync shareProbe = nullptr;
    int w, h, front = -1;
    bool started = false, usable = false, broken = false, quit = false, resized = false;
    Tick wake = 0;

    Impl(mpv_handle* mpv, int width, int height)
        : handle(mpv), display(eglGetCurrentDisplay()), parent(eglGetCurrentContext()), w(width), h(height) {}

    bool open() {
        EGLint id = 0, count = 0;
        if (display == EGL_NO_DISPLAY || parent == EGL_NO_CONTEXT ||
            !eglQueryContext(display, parent, EGL_CONFIG_ID, &id)) return false;
        const EGLint attrs[]{EGL_CONFIG_ID,id,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_SURFACE_TYPE,EGL_DONT_CARE,EGL_NONE};
        if (!eglChooseConfig(display, attrs, &config, 1, &count) || count != 1) return false;
        // Verify actual object sharing, not just a successful eglCreateContext.
        GLint previous = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        glGenTextures(1, &witness); glBindTexture(GL_TEXTURE_2D, witness);
        glBindTexture(GL_TEXTURE_2D, previous); glFlush();
        pthread_attr_t attr;
        bool made = false;
        if (witness && !pthread_attr_init(&attr)) {
            made = !pthread_attr_setstacksize(&attr, 1024 * 1024) &&
                   !pthread_create(&thread, &attr, [](void* p) -> void* { static_cast<Impl*>(p)->run(); return nullptr; }, this);
            pthread_attr_destroy(&attr);
        }
        if (made) {
            std::unique_lock<std::mutex> l(m);
            cv.wait(l, [&]{return started;});
        }
        if (witness) glDeleteTextures(1, &witness);
        if (made && usable && (!glIsSync(shareProbe) || !glIsTexture(producerProbeTex))) {
            // Partial sharing must be detected before loadfile, not as a black
            // first video. Let the caller build the existing single-context VO.
            { std::lock_guard<std::mutex> l(m); quit = true; cv.notify_one(); }
            pthread_join(thread,nullptr);
            return false;
        }
        if (made && !usable) pthread_join(thread, nullptr);
        return made && usable;
    }

    static void notify(void* p) {
        auto& me = *static_cast<Impl*>(p);
        std::lock_guard<std::mutex> l(me.m);
        if (!me.wake) me.wake = clockUs();
        me.cv.notify_one();
    }

    // Only the producer calls these mpv_render_* APIs. Never hold the mailbox
    // mutex during mpv calls, conversion/upload, target-time waits or GL cleanup.
    void run() {
        EGLContext ctx = EGL_NO_CONTEXT;
        EGLSurface pbuffer = EGL_NO_SURFACE;
        mpv_render_context* render = nullptr;
        const EGLint version[]{EGL_CONTEXT_MAJOR_VERSION_KHR,3,EGL_CONTEXT_MINOR_VERSION_KHR,3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,EGL_NONE};
        if (eglBindAPI(EGL_OPENGL_API)) ctx = eglCreateContext(display, config, parent, version);
        bool current = false;
        if (ctx != EGL_NO_CONTEXT) {
            current = eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
            if (!current) {
                const EGLint one[]{EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
                pbuffer = eglCreatePbufferSurface(display, config, one);
                current = pbuffer != EGL_NO_SURFACE && eglMakeCurrent(display, pbuffer, pbuffer, ctx);
            }
        }
        if (current && glIsTexture(witness) && slots[0].surface.prepare(w,h,false))
            shareProbe = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        if (shareProbe) {
            producerProbeTex = slots[0].surface.texture();
            glFlush();
            mpv_opengl_init_params init{proc,nullptr};
            int advanced = 1;
            mpv_render_param params[]{{MPV_RENDER_PARAM_API_TYPE,const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS,&init},{MPV_RENDER_PARAM_ADVANCED_CONTROL,&advanced},{}};
            if (mpv_render_context_create(&render,handle,params) >= 0)
                mpv_render_context_set_update_callback(render,notify,this);
        }
        {
            std::lock_guard<std::mutex> l(m);
            usable = render != nullptr; started = true; cv.notify_one();
        }
        std::uint64_t seq = 0, picture = 0;
        bool valid = false;
        while (render) {
            int width, height;
            Tick at;
            bool resize;
            {
                std::unique_lock<std::mutex> l(m);
                cv.wait(l,[&]{return quit || wake || resized || broken;});
                if (quit || broken) break;
                at = std::exchange(wake,0); resize = std::exchange(resized,false);
                width = w; height = h;
            }
            const Tick serviced = clockUs();
            const bool pending = at && (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME);
            if (!pending && !(valid && resize)) continue;
            mpv_render_frame_info info{};
            const bool known = pending && mpv_render_context_get_info(render,{MPV_RENDER_PARAM_NEXT_FRAME_INFO,&info}) >= 0;
            const bool fresh = newMoviePicture(pending,known,info);
            Slot* s = nullptr;
            GLsync fence;
            bool returned;
            {
                std::lock_guard<std::mutex> l(m);
                // Never draw into the window's front texture. Replace the OLDEST
                // unclaimed ready picture if the UI was covered or briefly late.
                for (auto& slot : slots) if (slot.state == Free) { s = &slot; break; }
                if (!s) for (auto& slot : slots) if (slot.state == Retired) { s = &slot; break; }
                if (!s) for (auto& slot : slots)
                    if (slot.state == Ready && (!s || slot.seq < s->seq)) s = &slot;
                if (!s) { broken = true; break; } // impossible: only one Front, only one producer
                returned = s->state == Retired; fence = std::exchange(s->fence,nullptr); s->state = Writing;
            }
            if (fence) {
                if (returned) glWaitSync(fence,0,GL_TIMEOUT_IGNORED); // GPU->GPU, never an input-thread wait
                glDeleteSync(fence);
            }
            const auto begin = clockUs();
            // Retain libmpv's/audio's clock on this dedicated thread. A render
            // finishing in an FBO is NOT a screen swap. Swap reports are an
            // optional libmpv API: consistently omit them in this mailbox.
            const bool ok = s->surface.prepare(width,height,false) && s->surface.render(render,1,false) >= 0;
            GLsync done = ok ? glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0) : nullptr;
            if (done) glFlush();
            if (known && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT)) valid = true;
            if (fresh) ++picture;
            {
                std::lock_guard<std::mutex> l(m);
                if (!done) { broken = true; break; }
                s->fence = done;
                s->frame = {s->surface.texture(),width,height,picture,clockUs()-begin,at ? serviced-at : 0};
                s->seq = ++seq; s->state = valid ? Ready : Free;
            }
        }
        // Leave a failed-but-open session's already visible texture alive until
        // the window acknowledges stop; its last draw may still be in flight.
        if (render) {
            std::unique_lock<std::mutex> l(m); cv.wait(l,[&]{return quit;}); l.unlock();
            mpv_render_context_set_update_callback(render,nullptr,nullptr);
            mpv_render_context_free(render);
        }
        if (current) {
            for (auto& s : slots) { if (s.fence) glDeleteSync(s.fence); s.surface.reset(); }
            if (shareProbe) glDeleteSync(shareProbe);
            eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        }
        if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(display,pbuffer);
        if (ctx != EGL_NO_CONTEXT) eglDestroyContext(display,ctx);
        eglReleaseThread(); // never terminate the window's display
    }

    int poll(Frame& out) {
        std::unique_lock<std::mutex> l(m,std::try_to_lock);
        if (!l.owns_lock()) return 0; // even a descheduled publisher must not stall input
        if (broken) return -1;
        int best = -1;
        const auto previous = front < 0 ? 0 : slots[front].seq;
        for (int i=0;i<int(slots.size());++i) {
            auto& s = slots[i];
            if (s.state != Ready || s.seq <= previous || (best >= 0 && s.seq <= slots[best].seq)) continue;
            // Zero timeout is essential. An unfinished upload must never hold HID or NanoVG.
            const auto state = glClientWaitSync(s.fence,0,0);
            if (state == GL_WAIT_FAILED) { broken = true; cv.notify_one(); return -1; }
            if (state != GL_TIMEOUT_EXPIRED) best = i;
        }
        if (best < 0) return 0;
        if (front >= 0) {
            auto& old = slots[front];
            old.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
            if (!old.fence) { broken = true; cv.notify_one(); return -1; }
            glFlush(); old.state = Retired;
        }
        auto& s = slots[best]; glDeleteSync(s.fence); s.fence = nullptr;
        front = best; s.state = Front; out = s.frame; return 1;
    }
};

GlMovieWorker::GlMovieWorker() = default;
GlMovieWorker::~GlMovieWorker() { stop(); }
bool GlMovieWorker::start(mpv_handle* mpv, int w, int h) {
    if (impl_ || !mpv) return false;
    auto impl = std::make_unique<Impl>(mpv,w,h);
    if (!impl->open()) return false;
    impl_ = std::move(impl); return true;
}
int GlMovieWorker::poll(Frame& frame) { return impl_->poll(frame); }
void GlMovieWorker::resize(int w, int h) {
    std::lock_guard<std::mutex> l(impl_->m);
    if (impl_->w != w || impl_->h != h) {
        impl_->w = w; impl_->h = h; impl_->resized = true; impl_->cv.notify_one();
    }
}
void GlMovieWorker::stop() {
    if (!impl_) return;
    {
        std::lock_guard<std::mutex> l(impl_->m); impl_->quit = true; impl_->cv.notify_one();
    }
    pthread_join(impl_->thread,nullptr); impl_.reset();
}
}
