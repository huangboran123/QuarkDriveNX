#include "memory_origin.hpp"
#include "qdnx_playback.hpp"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <iomanip>
#if defined(QDNX_WILI_CORE)
#include "qdnx_wili_core.hpp"
#include <mpv/render_gl.h>
#endif
using namespace qdnx;
namespace {
enum class Phase { Idle, Pulse, Draw, Tail, Presented };
Phase phase=Phase::Idle;
}

#if defined(QDNX_WILI_CORE)
namespace {
const auto owner=std::this_thread::get_id();
unsigned renders{}, swaps{}, updates{}, drains{}, fboName{};
#if defined(QDNX_WINDOW_SWAP)
unsigned windowFlips{}, lastReportedFlip{};
#else
bool awaitSwap=false;
#endif
}
extern "C" int __real_mpv_render_context_render(mpv_render_context*,mpv_render_param*);
extern "C" int __wrap_mpv_render_context_render(mpv_render_context* ctx,mpv_render_param* p) {
    REQUIRE(std::this_thread::get_id()==owner && (phase==Phase::Tail || phase==Phase::Draw));
    REQUIRE(p[0].type==MPV_RENDER_PARAM_OPENGL_FBO && p[1].type==MPV_RENDER_PARAM_FLIP_Y &&
        *static_cast<int*>(p[1].data)==1);
#if defined(QDNX_WINDOW_SWAP)
    REQUIRE(p[2].type==MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME && *static_cast<int*>(p[2].data)==0 &&
            p[3].type==MPV_RENDER_PARAM_INVALID);
#else
    REQUIRE(!awaitSwap && p[2].type==MPV_RENDER_PARAM_INVALID);
    awaitSwap=true;
#endif
    auto name=static_cast<unsigned>(static_cast<mpv_opengl_fbo*>(p[0].data)->fbo);
    REQUIRE(name && (!fboName || name==fboName)); fboName=name; ++renders;
    return __real_mpv_render_context_render(ctx,p);
}
extern "C" void __real_mpv_render_context_report_swap(mpv_render_context*);
extern "C" void __wrap_mpv_render_context_report_swap(mpv_render_context* ctx) {
    REQUIRE(std::this_thread::get_id()==owner);
#if defined(QDNX_WINDOW_SWAP)
    REQUIRE(phase==Phase::Presented && windowFlips>lastReportedFlip && renders>swaps);
    lastReportedFlip=windowFlips;
#else
    REQUIRE(awaitSwap);
    awaitSwap=false;
#endif
    GLint fb=-1; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fb); REQUIRE(fb==0);
    ++swaps; __real_mpv_render_context_report_swap(ctx);
}
extern "C" uint64_t __real_mpv_render_context_update(mpv_render_context*);
extern "C" uint64_t __wrap_mpv_render_context_update(mpv_render_context* ctx) {
#if defined(QDNX_WINDOW_SWAP)
    REQUIRE(std::this_thread::get_id()==owner && (phase==Phase::Draw || phase==Phase::Tail));
#else
    REQUIRE(std::this_thread::get_id()==owner && phase==Phase::Tail);
#endif
    ++updates; return __real_mpv_render_context_update(ctx);
}
extern "C" mpv_event* __real_mpv_wait_event(mpv_handle*, double);
extern "C" mpv_event* __wrap_mpv_wait_event(mpv_handle* ctx,double timeout) {
    REQUIRE(std::this_thread::get_id()==owner && phase==Phase::Tail && timeout==0.);
    ++drains; return __real_mpv_wait_event(ctx,timeout);
}
#endif

namespace {
void tail() {
    phase=Phase::Tail;
#if defined(QDNX_WILI_CORE)
    wiliTestEndFrame();
#endif
    phase=Phase::Idle;
}

Tick flip(EGLDisplay display, EGLSurface surface, Player& p, bool drew, Tick before, Tick compose) {
    REQUIRE(eglSwapBuffers(display,surface) && glGetError()==GL_NO_ERROR);
    const auto at=clockUs();
    if (drew) {
        phase=Phase::Presented;
#if defined(QDNX_WINDOW_SWAP)
        ++windowFlips;
#endif
        p.presented(at,compose,at-before-compose);
        phase=Phase::Idle;
    }
    return at;
}

#if defined(QDNX_WINDOW_SWAP)
void receipt(EGLDisplay display, EGLSurface surface, const char* movie) {
    const auto mode=PlaybackMode::Wiliwili;
    std::ifstream file(movie,std::ios::binary);
    MemoryOrigin origin;
    origin.file.assign(std::istreambuf_iterator<char>(file),{});
    REQUIRE(!origin.file.empty());
    Client client(origin,requestId);
    std::atomic_bool cancel{};
    auto src=prepareVideo(client,{"test-file","视频.mp4",origin.file.size(),false},cancel,{mode});
    REQUIRE(src);
    {
        Player p(client);
        REQUIRE(!p.start(std::move(src.value),VideoDecoder::Software,defaultPlaybackTuning(mode)));
        glViewport(0,0,640,360);
        const auto deadline=clockUs()+5000000;
        do {
            phase=Phase::Pulse; p.pulse(false);
            flip(display,surface,p,false,clockUs(),0); // The UI swaps, but there is no video layer yet.
            tail();
            REQUIRE(!p.status().error && !p.status().ended && !swaps && clockUs()<deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        } while(!p.status().hasFrame);
        REQUIRE(renders>0 && !swaps); // FBO-only rendering didn't report a presentation.
        phase=Phase::Draw;
        const auto before=clockUs();
        REQUIRE(p.drawWiliGl(true,.5f) && !swaps); // Compositing is not a swap either.
        const auto at=flip(display,surface,p,true,before,0);
        REQUIRE(swaps==1);
        phase=Phase::Presented;
        p.presented(at,0,0); // An already-consumed receipt must not acknowledge another frame.
        REQUIRE(swaps==1);
        phase=Phase::Idle;
    }
    tail();
    REQUIRE(swaps==1);
    std::cout<<"No swap notification on FBO rendering or composition; exactly one after EGL swap"<<std::endl;
}
#endif
#if defined(QDNX_WILI_CORE)
void lifecycle(const char* movie,const char* song) {
    const auto mode=PlaybackMode::Wiliwili;
    const auto settings=defaultPlaybackTuning(mode);
    std::atomic_bool cancel{};
    MemoryOrigin origin;
    Client client(origin,requestId);
    auto setFile=[&](const char* path){
        std::ifstream input(path,std::ios::binary);
        origin.file.assign(std::istreambuf_iterator<char>(input),{}); REQUIRE(!origin.file.empty());
    };
    setFile(movie);
    for (unsigned i=0;i<3;++i) {
        auto src=prepareVideo(client,{"test-file","电影.mp4",origin.file.size(),false},cancel,{mode});
        REQUIRE(src); Player p(client);
        REQUIRE(!p.start(std::move(src.value),VideoDecoder::Software,settings));
        // Destroy the owner while its registered mpv wake/update tasks are
        // still queued; do not drain the queue between successive owners.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    tail(); REQUIRE(updates==0 && drains==0 && renders==0);
    setFile(song);
    auto src=prepareVideo(client,{"test-file","音乐.mp3",origin.file.size(),false},cancel,{mode});
    REQUIRE(src && src.value.audioOnly);
    Player p(client);
    REQUIRE(!p.start(std::move(src.value),VideoDecoder::Software,settings));
    auto until=[&](auto pred) {
        const auto deadline=clockUs()+5000000;
        do {
            phase=Phase::Pulse; p.pulse(false); tail();
            if (pred()) return;
            REQUIRE(!p.status().error && !p.status().ended && clockUs()<deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        } while(true);
    };
    until([&]{return p.status().ready() && p.status().position>.15;});
    REQUIRE(p.togglePause()); until([&]{return p.status().paused;});
    REQUIRE(p.setSpeed(1.5)); until([&]{return p.status().speed==1.5;});
    p.requestStop(); until([&]{return p.status().ended;});
    REQUIRE(drains>0 && updates==0 && renders==0 && swaps==0);
    std::cout<<"three unopened video queues discarded; audio-only play, pause, speed and stop use wake events without a video renderer"<<std::endl;
}
#endif
void play(EGLDisplay d,EGLSurface s,const char* path,int target,VideoDecoder decoder,Tick interval=2300000) {
    constexpr auto policy=PlaybackMode::Wiliwili;
    std::ifstream file(path,std::ios::binary); MemoryOrigin origin;
    origin.file.assign(std::istreambuf_iterator<char>(file),{}); REQUIRE(!origin.file.empty());
    Client client(origin,requestId); std::atomic_bool cancel{};
    auto source=prepareVideo(client,{"test-file","视频.mp4",origin.file.size(),false},cancel,{policy});
    REQUIRE(source);
    Player p(client);
#if defined(QDNX_WILI_CORE)
    fboName=0;
#endif
    REQUIRE(!p.start(std::move(source.value),decoder,defaultPlaybackTuning(policy)));
    auto next=std::chrono::steady_clock::now();
    std::vector<Tick> gaps;
    Tick last=0,start=0; unsigned stalls=0;
    std::uint64_t serial=0;
    const auto deadline=clockUs()+interval+15000000;
    bool pixels=false;
    for (;;) {
        phase=Phase::Pulse; p.pulse(false);
        if (p.status().error && decoder==VideoDecoder::LargeHardware && !p.status().hasFrame) {
            REQUIRE(p.status().error.kind==Error::VideoCodec || p.status().error.kind==Error::VideoOutput ||
                    p.status().error.kind==Error::NoVideoTrack);
            std::cout<<"4K: no hardware playback on this host, not counted"<<std::endl; break;
        }
        REQUIRE(!p.status().error && !p.status().ended && clockUs()<deadline);
        phase=Phase::Draw;
        glViewport(0,0,640,360); glClearColor(0,1,0,1); glClear(GL_COLOR_BUFFER_BIT);
        const auto before=clockUs(); const bool drew=p.drawWiliGl(true,.5f);
        const auto compose=clockUs()-before; const auto id=p.frame().serial;
        if (drew && !pixels && p.status().position>.2) {
            unsigned char rgba[4]{}; glReadPixels(320,180,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
            pixels=(rgba[0] || rgba[2] || rgba[1]!=255) && (rgba[0] || rgba[1] || rgba[2]);
        }
        do { next+=std::chrono::microseconds(16667); } while(next<std::chrono::steady_clock::now());
        std::this_thread::sleep_until(next);
        const auto at=flip(d,s,p,drew,before,compose);
        if (drew && id!=serial && p.status().position>.4) {
            if (last) { gaps.push_back(at-last); stalls+=at-last>=100000; }
            else start=at;
            last=at; serial=id;
        }
        tail();
        if (start && at-start>=interval) {
            REQUIRE(!gaps.empty() && pixels);
            std::sort(gaps.begin(),gaps.end());
            const auto p95=gaps[(gaps.size()*95+99)/100-1];
            const auto r=p.report();
            REQUIRE(r.backend==RenderBackend::OpenGL && r.sourceFps && r.pipeline.latest);
            REQUIRE(!r.formats.hardware.empty() && (decoder!=VideoDecoder::Software || r.formats.hardware=="no"));
            const double fps=gaps.size()*1e6/(last-start);
            std::cout<<std::fixed<<std::setprecision(1)<<"cadence src="<<target
                <<" sample_s="<<(at-start)/1e6<<" output_fps="<<fps<<" p95_ms="<<p95/1000.<<" max_ms="<<gaps.back()/1000.
                <<" gaps_ge_100ms="<<stalls<<" actual="<<r.formats.hardware<<" codec="<<r.formats.video
                <<" size="<<r.width<<"x"<<r.height<<" io_failed="<<r.io.failed<<std::endl;
            REQUIRE(r.io.failed==0 && fps>target*.70 && p95<100000);
            break;
        }
    }
    p.requestStop();
    // No second consumer, and closing must also work with outstanding callback work.
    for (unsigned i=0;i<180 && !p.status().ended;++i) {
        phase=Phase::Pulse; p.pulse(false); tail(); std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    REQUIRE(p.status().ended);
}
}
int main(int argc,char** argv) {
    const bool lives=argc==4 && std::string_view(argv[1])=="--lifecycle";
    const bool steady=argc==3 && std::string_view(argv[1])=="--steady";
#if defined(QDNX_WINDOW_SWAP)
    const bool receipts=argc==3 && std::string_view(argv[1])=="--receipt";
#else
    constexpr bool receipts=false;
#endif
    REQUIRE(argc==5 || lives || steady || receipts);
    auto d=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
    REQUIRE(d!=EGL_NO_DISPLAY && eglInitialize(d,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API));
    EGLConfig c{}; EGLint n{};
    const EGLint cfg[]{EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
    REQUIRE(eglChooseConfig(d,cfg,&c,1,&n) && n==1);
    const EGLint dims[]{EGL_WIDTH,640,EGL_HEIGHT,360,EGL_NONE}, ver[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_NONE};
    auto s=eglCreatePbufferSurface(d,c,dims); auto ctx=eglCreateContext(d,c,EGL_NO_CONTEXT,ver);
    REQUIRE(s!=EGL_NO_SURFACE && ctx!=EGL_NO_CONTEXT && eglMakeCurrent(d,s,s,ctx));
    if (receipts) {
#if defined(QDNX_WINDOW_SWAP)
        receipt(d,s,argv[2]);
#endif
    } else if (lives) {
#if defined(QDNX_WILI_CORE)
        lifecycle(argv[2],argv[3]);
#else
        REQUIRE(false);
#endif
    } else {
        if (steady) play(d,s,argv[2],24,VideoDecoder::Software,60000000);
        else {
            play(d,s,argv[1],30,VideoDecoder::Software);
            play(d,s,argv[2],60,VideoDecoder::Software);
            play(d,s,argv[3],24,VideoDecoder::Software);
            play(d,s,argv[3],24,VideoDecoder::PreferHardware);
            play(d,s,argv[4],30,VideoDecoder::LargeHardware);
        }
        tail(); // stale pending closures are no-ops, never bound to the next session.
#if defined(QDNX_WILI_CORE)
#if defined(QDNX_WINDOW_SWAP)
        REQUIRE(renders>=swaps && swaps>175 && updates>100 && drains>0);
#else
        REQUIRE(renders>175 && updates>100 && renders==swaps && !awaitSwap && drains>0);
#endif
        std::cout<<"upstream path verified: FBO renders="<<renders<<" report_swap="<<swaps<<" updates="<<updates<<std::endl;
#endif
    }
    REQUIRE(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT) && eglDestroyContext(d,ctx)
            && eglDestroySurface(d,s) && eglTerminate(d));
}
