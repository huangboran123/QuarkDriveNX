#include "memory_origin.hpp"
#include "qdnx_playback.hpp"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <mpv/render.h>
#include <algorithm>
#include <fstream>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;
namespace {
std::atomic_bool arm{}, rejectShare{}, chargeRender{};
std::atomic<Tick> enter{}, leave{};
std::atomic_uint blocking{}, nonblocking{};
}
// Test executable only: stall INSIDE the real render call's entry point.
// No stalls in the UI loop or the NRO; no live account, socket or server.
extern "C" int __real_mpv_render_context_render(mpv_render_context*,mpv_render_param*);
extern "C" int __wrap_mpv_render_context_render(mpv_render_context* ctx,mpv_render_param* args) {
    int block=1;
    for (auto* p=args;p->type!=MPV_RENDER_PARAM_INVALID;++p)
        if (p->type==MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME) block=*static_cast<int*>(p->data);
    (block?blocking:nonblocking).fetch_add(1);
    if (chargeRender) std::this_thread::sleep_for(10ms);
    if (arm.exchange(false)) {
        enter.store(clockUs());
        std::this_thread::sleep_for(180ms);
        leave.store(clockUs());
    }
    return __real_mpv_render_context_render(ctx,args);
}
extern "C" EGLContext __real_eglCreateContext(EGLDisplay,EGLConfig,EGLContext,const EGLint*);
extern "C" EGLContext __wrap_eglCreateContext(EGLDisplay d,EGLConfig c,EGLContext share,const EGLint* attr) {
    if (rejectShare && share!=EGL_NO_CONTEXT) return EGL_NO_CONTEXT;
    return __real_eglCreateContext(d,c,share,attr);
}
int main(int argc,char** argv) {
    REQUIRE(argc==3);
    const std::string mode=argv[2];
    const bool cost=mode=="worker-cost" || mode=="baseline-cost";
    const bool threaded=mode=="worker" || mode=="worker-cost", fallback=mode=="fallback";
    rejectShare=fallback;
    auto d=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
    REQUIRE(d!=EGL_NO_DISPLAY && eglInitialize(d,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API));
    EGLConfig cfg{}; EGLint n{};
    const EGLint config[]{EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
    REQUIRE(eglChooseConfig(d,config,&cfg,1,&n) && n==1);
    const EGLint size[]{EGL_WIDTH,640,EGL_HEIGHT,360,EGL_NONE},ver[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_NONE};
    auto s=eglCreatePbufferSurface(d,cfg,size); auto ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ver);
    REQUIRE(s!=EGL_NO_SURFACE && ctx!=EGL_NO_CONTEXT && eglMakeCurrent(d,s,s,ctx));
    {
        std::ifstream in(argv[1],std::ios::binary); MemoryOrigin origin;
        origin.file.assign(std::istreambuf_iterator<char>(in),{}); REQUIRE(!origin.file.empty());
        Client client(origin,requestId); std::atomic_bool cancel{};
        constexpr auto policy=PlaybackMode::Wiliwili;
        auto src=prepareVideo(client,{"test-file","原画.mp4",origin.file.size(),false},cancel,{policy}); REQUIRE(src);
        Player p(client); REQUIRE(!p.start(std::move(src.value),VideoDecoder::Software,defaultPlaybackTuning(policy)));
        REQUIRE(p.report().threadedGl==threaded && p.report().backend==RenderBackend::OpenGL);
        auto frame=[&] {
            p.pulse(false); glViewport(0,0,640,360);
            glClearColor(0,1,0,1); glClear(GL_COLOR_BUFFER_BIT);
            const auto start=clockUs();
            const bool drawn=p.drawWiliGl(true,.5f);
            if (chargeRender) std::this_thread::sleep_for(9ms); // fixed test compositor workload
            const auto compose=clockUs();
            REQUIRE(eglSwapBuffers(d,s) && glGetError()==GL_NO_ERROR);
            if (drawn) p.presented(clockUs(),compose-start,0);
            return drawn;
        };
        // 60 Hz UI, actual 30 fps decoder, picture time and rendered pixels;
        // the pbuffer has no hardware vsync so pace the test clock explicitly.
        auto next=std::chrono::steady_clock::now();
        auto vblank=[&] {
            do { next+=std::chrono::microseconds(16667); } while(next < std::chrono::steady_clock::now());
            std::this_thread::sleep_until(next);
        };
        const auto deadline=clockUs()+12000000;
        while (p.status().position<.5 || !p.frame().texture) { frame(); REQUIRE(clockUs()<deadline && !p.status().error); vblank(); }
        chargeRender=cost;
        Tick began=clockUs(); unsigned fresh=0; auto serial=p.frame().serial;
        while (clockUs()-began<2000000) {
            REQUIRE(frame()); const auto f=p.frame();
            if (f.serial!=serial) { ++fresh; serial=f.serial; }
            vblank();
        }
        std::cout<<mode<<" output_pictures="<<fresh<<" in "<<(clockUs()-began)/1e6<<"s"<<std::endl;
        if (cost) {
            REQUIRE(fresh > (threaded ? 90u : 40u) && fresh <= (threaded ? 123u : 76u));
        } else REQUIRE(fresh>=46 && fresh<=64);
        chargeRender=false;
        unsigned char rgb[4]{}; glReadPixels(320,312,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgb);
        REQUIRE(rgb[0]>180 && rgb[2]<45);
        unsigned polls=0; Tick lag=0; bool paused=false;
        if (!fallback && !cost) {
            arm=true;
            for (;;) {
                const auto now=clockUs(), start=enter.load();
                if (start && !leave.load()) ++polls;
                if (!paused && start && now>=start+25000) {
                    REQUIRE(p.togglePause()); lag=clockUs()-(start+25000); paused=true;
                }
                frame(); REQUIRE(clockUs()<deadline && !p.status().error);
                if (paused && leave && p.status().paused) break;
                vblank();
            }
            if (threaded) { REQUIRE(polls>=4 && lag<90000); }
            else { REQUIRE(polls==0 && lag>=130000); }
            REQUIRE(p.togglePause());
            do { frame(); REQUIRE(clockUs()<deadline); vblank(); } while (p.status().paused || p.frame().serial==serial);
        }
        if (fallback) REQUIRE(nonblocking>25 && blocking==0);
        else REQUIRE(blocking>25);
        std::cout<<mode<<" steady_pictures="<<fresh<<"/2s, renderer_hold_ms="<<(leave.load()-enter.load())/1000.
                 <<" ui_ticks_during_hold="<<polls<<" pause_dispatch_late_ms="<<lag/1000.<<std::endl;
        p.requestStop();
        do { frame(); REQUIRE(clockUs()<deadline); vblank(); } while (!p.status().ended);
    }
    REQUIRE(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT) && eglDestroyContext(d,ctx)
        && eglDestroySurface(d,s) && eglTerminate(d));
}
