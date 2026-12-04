// Per-session glue around the imported MPVCore Switch/OpenGL methods. GPL-3.0.
#include "qdnx_wili_core.hpp"
#include "qdnx_wili_video.hpp"
#include "qdnx_playstats.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <string>
#include <utility>
#include <mpv/render_gl.h>
#ifdef QDNX_NATIVE_NET
#include "qdnx_native_http.hpp"
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
#include "qdnx_sync_lab.hpp"
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT) || defined(QDNX_WINDOW_SWAP)
#include <atomic>
#endif
#if defined(QDNX_WINDOW_SWAP)
#include <chrono>
#include <condition_variable>
#include <mutex>
#endif

#if defined(QDNX_HEADLESS_GL)
#define GL_GLEXT_PROTOTYPES
#define BOREALIS_USE_OPENGL 1
#include <GL/gl.h>
#include <EGL/egl.h>
#include <mutex>
#include <vector>
// Only the headless harness supplies window geometry and the sync queue. It
// compiles the same shaders, FBO, callbacks and draw methods as the device.
namespace qdnx::upstream::brls {
struct Rect {
    float x{}, y{}, w{}, h{};
    float getWidth() const { return w; } float getHeight() const { return h; }
    float getMinX() const { return x; } float getMinY() const { return y; }
    float getMaxX() const { return x+w; } float getMaxY() const { return y+h; }
    bool operator==(Rect b) const { return x==b.x && y==b.y && w==b.w && h==b.h; }
};
struct Application {
    static inline int contentWidth=1280, contentHeight=720, windowWidth=1280, windowHeight=720;
    static inline float windowScale=1;
};
struct Logger {
    template<class... Args> static void debug(const char*, Args&&...) {}
    template<class... Args> static void error(const char*, Args&&...) {}
};
std::mutex mutex;
std::vector<std::function<void()>> tasks;
void sync(std::function<void()> f) { std::lock_guard<std::mutex> l(mutex); tasks.push_back(std::move(f)); }
}
void qdnx::wiliTestEndFrame() {
    std::vector<std::function<void()>> batch;
    { std::lock_guard<std::mutex> l(upstream::brls::mutex); batch.swap(upstream::brls::tasks); }
    for (auto& f : batch) f();
}
#else
#include <borealis/core/application.hpp>
#include <borealis/core/thread.hpp>
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

namespace qdnx::upstream {
namespace {
void* proc(void*, const char* name) {
#if defined(QDNX_HEADLESS_GL)
    return reinterpret_cast<void*>(eglGetProcAddress(name));
#else
    return reinterpret_cast<void*>(glfwGetProcAddress(name));
#endif
}
struct GLShader { GLuint prog{}, vbo{}, ebo{}, vao{}; };
}

// Unlike the Bilibili app's singleton, each file/quality has a bounded
// lifetime. Queued tasks refer to *that* generation, never to its successor.
class MPVCore : public std::enable_shared_from_this<MPVCore> {
public:
    mpv_handle* mpv{};
    mpv_render_context* mpv_context{};
    brls::Rect rect{};
    GLint default_framebuffer=0, alphaID=-1;
#include "../upstream/wiliwili/mpv_gl_fields.hpp"
    bool live=false, visible=false, inUpdate=false;
#if defined(QDNX_WINDOW_SWAP)
    std::mutex wakeLock;
    std::condition_variable wakeCv;
    Tick renderWake=0;
    bool framePending=false, awaitingNextFrame=false, drawnSinceTail=false, fromDrawUpdate=false, consumedWake=false;
    std::uint64_t renderedTexture=0, composedTexture=0, reportedTexture=0;

    // The upstream reports after drawing to an FBO, not after presenting it.
    void deferFboSwap(mpv_render_context*) {}

    std::uint64_t pollUpdate(mpv_render_context* ctx) {
        if (consumedWake) {
            const auto flags=mpv_render_context_update(ctx);
            if (flags & MPV_RENDER_UPDATE_FRAME) framePending=true;
        }
        if (!framePending) return 0;
        if (fromDrawUpdate && visible) {
            mpv_render_frame_info info{};
            const bool known=mpv_render_context_get_info(ctx,{MPV_RENDER_PARAM_NEXT_FRAME_INFO,&info})>=0;
            // With video-timing-offset = 2 refreshes (33.3 ms), mpv queues frames
            // up to 2 VSyncs ahead so render work finishes before VSync. Render now
            // only if the frame belongs to the upcoming VSync (within ~1.5 refreshes);
            // otherwise hold framePending until the matching refresh.
            if (known && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) &&
                !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW)) {
                const auto nowMpv=mpv_get_time_us(mpv);
                if (info.target_time - nowMpv > 24600) return 0;
            }
        }
        framePending=false;
        return MPV_RENDER_UPDATE_FRAME;
    }

    void consumeRenderWake(bool fromDraw) {
        Tick at=0;
        {
            std::unique_lock<std::mutex> lock(wakeLock);
            if (fromDraw && awaitingNextFrame && !renderWake && !framePending && live) {
                // After windowSwapped() calls mpv_render_context_report_swap(), mpv's
                // vo_thread may take ~0.3–1.5 ms to unblock and submit the next frame.
                // A bounded 2 ms wait avoids missing an entire 16.67 ms VSync on 50/60 fps.
                wakeCv.wait_for(lock,std::chrono::microseconds(2000),[&] {
                    return renderWake!=0 || !live;
                });
            }
            at=std::exchange(renderWake,0);
        }
        if (fromDraw) awaitingNextFrame=false;
        if (!live || (!at && !framePending)) return;
        wakeUs=at ? clockUs()-at : 0;
        consumedWake=at!=0;
        fromDrawUpdate=fromDraw;
        inUpdate=true; onUpdate(); inUpdate=false;
        fromDrawUpdate=false;
        consumedWake=false;
        wakeUs=0;
    }

    void consumeTailWake() {
        if (visible && drawnSinceTail) {
            // Normal playback: draw() will consume renderWake right before the next
            // frame instead of overwriting the FBO before composition. Re-post a
            // fallback sync in case the video layer becomes hidden next frame.
            drawnSinceTail=false;
            bool hasPending=framePending;
            {
                std::lock_guard<std::mutex> lock(wakeLock);
                hasPending=hasPending || renderWake!=0;
            }
            if (hasPending) {
                auto weak=weak_from_this();
                brls::sync([weak] {
                    if (auto owner=weak.lock(); owner && owner->live) owner->consumeTailWake();
                });
            }
            return;
        }
        drawnSinceTail=false;
        consumeRenderWake(false);
    }

    void windowSwapped() {
        const auto shown=std::exchange(composedTexture,0);
        if (!shown || shown==reportedTexture) return;
        reportedTexture=shown;
        awaitingNextFrame=true;
        mpv_render_context_report_swap(mpv_context);
    }
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    std::atomic<syncbench::I64> pendingWake{0};
    syncbench::I64 callbackAt=0, texturePlan=0, composedPlan=0, justRenderedPlan=0;
    bool reportOnSwap=false, lastFixed=true;
    static inline std::weak_ptr<MPVCore> displayOwner; // UI-thread only
    void swapNote(mpv_render_context* ctx) {
        if (syncbench::fixed()) {reportOnSwap=true;return;}
        syncbench::reported(justRenderedPlan,syncbench::now());
        mpv_render_context_report_swap(ctx);
    }
    void displaySwap(){
        auto at=syncbench::now();
        syncbench::swapped(composedPlan,at);
        if(reportOnSwap){
            reportOnSwap=false;mpv_render_context_report_swap(mpv_context);
            syncbench::reported(composedPlan,at);
        }
    }
    void beforeDraw(){
        bool fixed=syncbench::fixed();
        if(fixed!=lastFixed){
            // Switch display refreshes at 60 Hz. Allow one refresh to get from
            // the render callback to this window's actual swap, not a packet cache.
            double lead=fixed?1./60.:0.;
            mpv_set_property_async(mpv,0,"video-timing-offset",MPV_FORMAT_DOUBLE,&lead);
            lastFixed=fixed;
        }
        if(auto at=pendingWake.exchange(0,std::memory_order_acq_rel)){
            callbackAt=at;wakeUs=syncbench::now()-at;inUpdate=true;onUpdate();inUpdate=false;wakeUs=0;callbackAt=0;
        }
    }
#endif
    float lastScale=0;
    Tick wakeUs=0;
    std::function<void()> events;
    std::function<void(const WiliCore::Picture&)> picture;
    mpv_render_context* getContext() const { return mpv_context; }
    void initializeVideo();
    void uninitializeVideo();
    void setFrameSize(brls::Rect);
    void draw(brls::Rect, float);
    void onUpdate();
    bool isValid();

    static void post(void* ptr, bool render) {
        auto weak=static_cast<MPVCore*>(ptr)->weak_from_this();
        const auto at=clockUs();
#if defined(QDNX_WINDOW_SWAP)
        if (render) {
            auto* self=static_cast<MPVCore*>(ptr);
            bool schedule=false;
            {
                std::lock_guard<std::mutex> lock(self->wakeLock);
                if (!self->renderWake) {
                    self->renderWake=at;
                    schedule=true;
                }
            }
            self->wakeCv.notify_one();
            if (schedule) {
                // Most updates are consumed just before composition. Keep the
                // original tail callback as a fallback while the layer is hidden,
                // so advanced-control tasks are serviced during load/stop as well.
                brls::sync([weak] {
                    if (auto owner=weak.lock(); owner && owner->live) owner->consumeTailWake();
                });
            }
            return;
        }
        brls::sync([weak] { if (auto owner=weak.lock(); owner && owner->live) owner->events(); });
#else
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
        const auto mpAt=render?syncbench::now():0;
        if(render && syncbench::fixed()){
            auto* self=static_cast<MPVCore*>(ptr);
            syncbench::I64 zero=0;self->pendingWake.compare_exchange_strong(zero,mpAt,std::memory_order_release);
            return;
        }
        brls::sync([weak,at,render,mpAt] {
#else
        brls::sync([weak,at,render] {
#endif
            if (auto self=weak.lock(); self && self->live) {
                if (render) {
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
                    self->callbackAt=mpAt;
#endif
                    self->wakeUs=clockUs()-at;
                    self->inUpdate=true;
                    self->onUpdate();
                    self->inUpdate=false;
                    self->wakeUs=0;
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
                    self->callbackAt=0;
#endif
                } else self->events();
            }
        });
#endif
    }
    static void on_update(void* self) { post(self,true); }
    static void on_wakeup(void* self) { post(self,false); }

    int observeRender(mpv_render_context* ctx, mpv_render_param* params) {
        // Frame information is observational; it must never gate the draw.
        // Only the selected presentation policy decides when to signal the swap.
        mpv_render_frame_info info{};
        const bool known=mpv_render_context_get_info(ctx,{MPV_RENDER_PARAM_NEXT_FRAME_INFO,&info})>=0;
        const auto start=clockUs();
#if defined(QDNX_WINDOW_SWAP)
        // The window swap provides the presentation timing. Do not wait for a
        // future target on the UI thread before this texture can be submitted.
        int block=0;
        mpv_render_param immediate[]{params[0],params[1],{MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,&block},{}};
        const int rc=mpv_render_context_render(ctx,immediate);
        if (rc>=0) ++renderedTexture;
#elif defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
        const auto timedStart=syncbench::now();
        // mpv_gl_fields.hpp: FBO, FLIP_Y, sentinel. Do not block the only UI
        // thread for a display deadline BEFORE we have swapped this texture.
        int block=0;
        mpv_render_param immediate[]{params[0],params[1],{MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,&block},{}};
        const int rc=mpv_render_context_render(ctx,syncbench::fixed()?immediate:params);
        justRenderedPlan=0;
        if(rc>=0 && newMoviePicture(true,known,info)){
            justRenderedPlan=texturePlan=info.target_time;
            syncbench::rendered(texturePlan,callbackAt,timedStart,syncbench::now());
        }
#else
        const int rc=mpv_render_context_render(ctx,params);
#endif
        const auto elapsed=clockUs()-start;
        // Missing optional frame statistics must not hide the upstream
        // picture. A geometry-only repaint is not a first video update.
        if (rc>=0 && (known ? (info.flags & MPV_RENDER_FRAME_INFO_PRESENT)!=0 : inUpdate)) visible=true;
        picture({rc,mpv_fbo.w,mpv_fbo.h,media_texture,visible,newMoviePicture(true,known,info),elapsed,wakeUs});
        return rc;
    }
};

#define MPV_USE_FB
#define MPV_USE_VAO
#if defined(QDNX_WINDOW_SWAP)
#define mpvRenderContextUpdate pollUpdate
#else
#define mpvRenderContextUpdate mpv_render_context_update
#endif
#define mpvRenderContextRender observeRender
#if defined(QDNX_WINDOW_SWAP)
#define mpvRenderContextReportSwap deferFboSwap
#elif defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
#define mpvRenderContextReportSwap swapNote
#else
#define mpvRenderContextReportSwap mpv_render_context_report_swap
#endif
#include "../upstream/wiliwili/mpv_gl_methods.hpp"
#include "../upstream/wiliwili/mpv_video_open.hpp"
#undef mpvRenderContextReportSwap
#undef mpvRenderContextRender
#undef mpvRenderContextUpdate
}

namespace qdnx {
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
void syncbench::afterDisplaySwap(){
    if(auto c=upstream::MPVCore::displayOwner.lock();c && c->live && c->mpv_context)c->displaySwap();
}
#endif
WiliCore::~WiliCore() { detach(); }

int WiliCore::configureVideo(mpv_handle* handle, bool hardware, bool lowQuality) {
    int rc=0;
    upstream::videoOptions([&](const char* key,const char* value) {
        if (rc>=0) rc=mpv_set_option_string(handle,key,value);
    },mpv_client_api_version(),lowQuality,hardware);
    // The presentation FBO texture is 8-bit GL_RGBA; avoid 64-bpp rgba16f
    // intermediate FBO passes on the 307 MHz Switch GPU.
    if (rc>=0) rc=mpv_set_option_string(handle,"fbo-format","rgba8");
#if defined(QDNX_WINDOW_SWAP)
    // Reserve two 60 Hz refreshes (33.3 ms) so mpv queues frames ahead of the
    // draw window and FBO rendering finishes before VSync instead of racing it.
    if (rc>=0) rc=mpv_set_option_string(handle,"video-timing-offset","0.033333");
#elif defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    if (rc>=0) rc=mpv_set_option_string(handle,"video-timing-offset","0.016667");
#endif
    return rc;
}

int WiliCore::loadAuthorized(const char* uri) {
    if (!core_ || !uri) return MPV_ERROR_INVALID_PARAMETER;
    if (std::string_view(uri).find("qdnxmem://")!=0
#ifdef QDNX_NATIVE_NET
        && !nativehttp::isOpaque(uri)
#endif
       ) return MPV_ERROR_INVALID_PARAMETER;
    int rc=MPV_ERROR_COMMAND;
    // setUrl sees only our opaque handle. Never pass a cloud URL, cookie or
    // global HTTP headers to the player. Reply 1 belongs to this file open.
    upstream::setUrl([&](const auto&... args) {
        std::array<const char*,sizeof...(args)+1> argv{std::string_view(args).data()...,nullptr};
        rc=mpv_command_async(core_->mpv,1,argv.data());
    },mpv_client_api_version(),uri,{},"replace");
    return rc;
}

int WiliCore::attach(mpv_handle* handle, bool video, std::function<void()> events,
                     std::function<void(const Picture&)> picture) {
    if (!handle || core_) return MPV_ERROR_INVALID_PARAMETER;
    auto c=std::make_shared<upstream::MPVCore>();
    c->mpv=handle; c->events=std::move(events); c->picture=std::move(picture);
    if (video) {
#if defined(QDNX_HEADLESS_GL)
        if (eglGetCurrentContext()==EGL_NO_CONTEXT) return MPV_ERROR_VO_INIT_FAILED;
        GLint viewport[4]; glGetIntegerv(GL_VIEWPORT,viewport);
        upstream::brls::Application::windowWidth=viewport[2]; upstream::brls::Application::windowHeight=viewport[3];
#else
        if (!glfwGetCurrentContext()) return MPV_ERROR_VO_INIT_FAILED;
#endif
        int advanced=1;
        mpv_opengl_init_params loader{upstream::proc,nullptr};
        mpv_render_param params[]{{MPV_RENDER_PARAM_API_TYPE,const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
            {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS,&loader},{MPV_RENDER_PARAM_ADVANCED_CONTROL,&advanced},{}};
        const int rc=mpv_render_context_create(&c->mpv_context,handle,params);
        if (rc<0) return rc;
        c->initializeVideo();
        glBindFramebuffer(GL_FRAMEBUFFER,c->default_framebuffer);
        if (!c->mpv_fbo.fbo || !c->shader.prog || !c->shader.vao) {
            c->uninitializeVideo(); mpv_render_context_free(c->mpv_context); return MPV_ERROR_VO_INIT_FAILED;
        }
#if defined(QDNX_HEADLESS_GL)
        c->mpv_fbo.w=upstream::brls::Application::windowWidth; c->mpv_fbo.h=upstream::brls::Application::windowHeight;
#else
        c->mpv_fbo.w=brls::Application::windowWidth; c->mpv_fbo.h=brls::Application::windowHeight;
#endif
    }
    core_=c; c->live=true;
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    if(video)upstream::MPVCore::displayOwner=c;
#endif
    mpv_set_wakeup_callback(handle,upstream::MPVCore::on_wakeup,c.get());
    if (video) mpv_render_context_set_update_callback(c->mpv_context,upstream::MPVCore::on_update,c.get());
    return 0;
}

bool WiliCore::draw(int x,int y,int w,int h,float scale) {
#if defined(QDNX_WINDOW_SWAP)
    if (core_) core_->composedTexture=0;
#endif
    if (!core_ || !core_->isValid() || w<=0 || h<=0 || !std::isfinite(scale) || scale<=0) return false;
#if defined(QDNX_HEADLESS_GL)
    upstream::brls::Application::windowScale=scale;
    GLint viewport[4]; glGetIntegerv(GL_VIEWPORT,viewport);
    upstream::brls::Application::windowWidth=viewport[2]; upstream::brls::Application::windowHeight=viewport[3];
    using Rect=upstream::brls::Rect;
#else
    using Rect=brls::Rect;
#endif
    Rect area{float(x),float(y),float(w),float(h)};
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    core_->beforeDraw();
#endif
#if defined(QDNX_WINDOW_SWAP)
    core_->drawnSinceTail=true;
    core_->consumeRenderWake(true);
#endif
    // Dock/undock can change physical pixels without changing the logical rectangle.
    if (core_->lastScale!=scale && core_->rect==area) core_->setFrameSize(area);
    core_->lastScale=scale;
    glActiveTexture(GL_TEXTURE0);
    core_->draw(area,1.f);
#if defined(QDNX_WINDOW_SWAP)
    if (core_->visible) core_->composedTexture=core_->renderedTexture;
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    core_->composedPlan=core_->visible?core_->texturePlan:0;
#endif
    return core_->visible;
}

#if defined(QDNX_WINDOW_SWAP)
void WiliCore::windowSwapped() {
    if (core_ && core_->live && core_->mpv_context) core_->windowSwapped();
}
#endif

void WiliCore::detach() {
    auto c=std::move(core_);
    if (!c) return;
#if defined(QDNX_WINDOW_SWAP)
    {
        std::lock_guard<std::mutex> lock(c->wakeLock);
        c->live=false;
    }
    c->wakeCv.notify_all();
#else
    c->live=false;
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
    if(upstream::MPVCore::displayOwner.lock()==c){
        syncbench::detach();upstream::MPVCore::displayOwner.reset();
    }
#endif
    mpv_set_wakeup_callback(c->mpv,nullptr,nullptr);
    if (c->mpv_context) {
        mpv_render_context_set_update_callback(c->mpv_context,nullptr,nullptr);
        c->uninitializeVideo();
        mpv_render_context_free(c->mpv_context);
    }
}
}
