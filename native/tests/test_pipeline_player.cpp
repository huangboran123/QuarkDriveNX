#include "qdnx_playback.hpp"
#include "memory_origin.hpp"
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fstream>
#include <iterator>
#include <cmath>
using namespace qdnx;
using namespace std::chrono_literals;

namespace {
// Actual RGBA upload and present for the classic CPU output. Host adapter only,
// replacing Borealis/NanoVG's texture upload; this is not a Switch GPU benchmark.
struct CpuDisplay {
    GLuint tex{}, fb{};
    int w{}, h{};
    std::uint64_t serial{};
    ~CpuDisplay() { glDeleteTextures(1,&tex); glDeleteFramebuffers(1,&fb); }
    bool draw(const VideoFrame& f) {
        if (!f.pixels) return false;
        if (!tex) { glGenTextures(1,&tex); glGenFramebuffers(1,&fb); }
        glBindTexture(GL_TEXTURE_2D,tex);
        if (f.width != w || f.height != h) {
            w = f.width; h = f.height;
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            glBindFramebuffer(GL_READ_FRAMEBUFFER,fb);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
            REQUIRE(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
        }
        if (serial != f.serial) {
            glPixelStorei(GL_UNPACK_ROW_LENGTH,f.stride);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,f.pixels);
            glPixelStorei(GL_UNPACK_ROW_LENGTH,0); serial=f.serial;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER,fb); glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        glBlitFramebuffer(0,h,w,0,0,0,320,180,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
        return true;
    }
};
void play(EGLDisplay display, EGLSurface surface, const char* path, std::string_view codec, bool classic, bool inject) {
    std::ifstream input(path,std::ios::binary);
    MemoryOrigin origin;
    origin.file.assign(std::istreambuf_iterator<char>(input), {});
    REQUIRE(!origin.file.empty());
    Client client(origin,requestId); std::atomic_bool cancel{};
    constexpr auto mode=PlaybackMode::Wiliwili;
    auto source=prepareVideo(client,{"test-file","对照.mp4",origin.file.size(),false},cancel,{mode});
    REQUIRE(source);
    CpuDisplay cpu;
    Player p(client);
    REQUIRE(!p.start(std::move(source.value),classic?VideoDecoder::ClassicOutput:VideoDecoder::Software,defaultPlaybackTuning(mode)));
    const auto stop=clockUs()+13000000;
    bool clean=false, injected=false, detected=false, pixels=false;
    unsigned loop=0;
    do {
        p.pulse(false);
        REQUIRE(!p.status().error && !p.status().ended);
        glViewport(0,0,320,180); glClearColor(0,1,0,1); glClear(GL_COLOR_BUFFER_BIT);
        const auto start=clockUs();
        bool drawn=classic?cpu.draw(p.frame()):p.drawWiliGl(true,.25f);
        if (drawn && !pixels && p.status().position>.12) {
            unsigned char color[4]{};
            glReadPixels(40,158,1,1,GL_RGBA,GL_UNSIGNED_BYTE,color);
            pixels=color[0]>3 || color[2]>3 || color[1]<249;
        }
        const auto composed=clockUs();
        if (inject && clean && !injected) { std::this_thread::sleep_for(210ms); injected=true; }
        REQUIRE(eglSwapBuffers(display,surface) && glGetError()==GL_NO_ERROR);
        if (drawn) { const auto at=clockUs(); p.presented(at,composed-start,at-composed); }
        // The diagnostic reads normally take place 4 times/second, not on every rendered frame.
        if (loop++ % 8 == 0) {
            const auto r=p.report();
            if (r.pipeline.latest && !clean) {
                const auto& w=*r.pipeline.latest;
                std::cout<<codec<<" "<<(classic?"classic":"OpenGL")<<" decoder="<<r.formats.hardware
                         <<" decoded/s="<<w.rate(w.codec.frames)<<" shown/s="<<w.rate(w.shown)
                         <<" hw="<<w.codec.hardware<<" copy="<<w.codec.copies<<" gap_ms="<<w.gap/1000.<<std::endl;
                REQUIRE(w.codecObserved && w.codec.frames>15 && w.shown>15 && w.codec.callsUs>0);
                REQUIRE(w.codec.hardware==0 && w.codec.tegra==0 && w.codec.copies==0 && pixels);
                REQUIRE(r.formats.video == codec && r.formats.hardware=="no" && !r.requestedHardware &&
                    r.classicOutput==classic && !r.gpuFallback && r.cacheMiB==10);
                REQUIRE(r.backend==(classic?RenderBackend::Cpu:RenderBackend::OpenGL));
                clean=true;
            }
            if (injected && r.pipeline.lastStall && r.pipeline.lastStall->submit>=180000) {
                const auto& s=*r.pipeline.lastStall;
                REQUIRE(s.gap>=140000 && s.codecObserved);
                std::cout<<"injected UI: submit_ms="<<s.submit/1000.<<" gap_ms="<<s.gap/1000.
                         <<" finding="<<pipelineFinding(s)<<std::endl;
                detected=true;
            }
            if (clean && (!inject || detected)) break;
        }
        std::this_thread::sleep_for(8ms);
    } while (clockUs()<stop);
    REQUIRE(clean && (!inject || detected));
    p.requestStop();
}
// Exercise the same high-resolution request used after the normal pixel guard.
// The desk has no NVTEGRA. A request must never be reported as an actual hardware frame.
void highRequest(EGLDisplay d, EGLSurface s, const char* path) {
    std::ifstream input(path,std::ios::binary); MemoryOrigin origin;
    origin.file.assign(std::istreambuf_iterator<char>(input),{}); REQUIRE(!origin.file.empty());
    Client client(origin,requestId); std::atomic_bool cancel{};
    constexpr auto mode=PlaybackMode::Wiliwili;
    auto src=prepareVideo(client,{"test-file","原画.mp4",origin.file.size(),false},cancel,{mode}); REQUIRE(src);
    Player p(client); REQUIRE(!p.start(std::move(src.value),VideoDecoder::LargeHardware,defaultPlaybackTuning(mode)));
    bool observed=false;
    const auto until=clockUs()+12000000;
    while (clockUs()<until) {
        p.pulse(false);
        glViewport(0,0,320,180);
        bool drawn=p.drawWiliGl(true,.25f);
        REQUIRE(eglSwapBuffers(d,s));
        if (drawn) p.presented(clockUs(),0,0);
        const auto r=p.report();
        REQUIRE(r.requestedHardware && r.strictHardware && r.backend==RenderBackend::OpenGL);
        if (r.pipeline.latest && r.pipeline.latest->codecObserved && !r.formats.hardware.empty()) {
            const auto& w=*r.pipeline.latest;
            REQUIRE(r.formats.video=="hevc" && r.width==3840 && r.height==2160 && w.codec.frames>0 && w.codec.tegra==0);
            if (r.formats.hardware=="no") REQUIRE(w.codec.hardware==0 && w.codec.copies==0);
            if (r.formats.hardware=="nvdec-copy") REQUIRE(w.codec.hardware>0 && w.codec.copies>0 && w.codec.copyUs>0);
            std::cout<<"4K HEVC hwdec=auto (high-resolution attempt), actual="<<r.formats.hardware
                     <<" decoded/s="<<w.rate(w.codec.frames)<<" shown/s="<<w.rate(w.shown)
                     <<" hw-frames="<<w.codec.hardware<<" copy-frames="<<w.codec.copies<<" copy-us="<<w.codec.copyUs
                     <<" tegra="<<w.codec.tegra<<std::endl;
            observed=true; break;
        }
        if (p.status().error) {
            REQUIRE(r.failure.kind==Error::VideoCodec || r.failure.kind==Error::VideoOutput || r.failure.kind==Error::NoVideoTrack);
            REQUIRE(!drawn && !r.pipeline.latest);
            std::cout<<"4K HEVC: requested hardware, rejected by desktop decoder, no hardware evidence"<<std::endl;
            observed=true; break;
        }
        std::this_thread::sleep_for(6ms);
    }
    REQUIRE(observed); p.requestStop();
}
}
int main(int argc,char** argv) {
    REQUIRE(argc==4);
    const auto d=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
    REQUIRE(d!=EGL_NO_DISPLAY && eglInitialize(d,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API));
    EGLConfig c{}; EGLint n{};
    const EGLint cfg[]{EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
    REQUIRE(eglChooseConfig(d,cfg,&c,1,&n) && n==1);
    const EGLint dims[]{EGL_WIDTH,320,EGL_HEIGHT,180,EGL_NONE}, ver[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_NONE};
    auto s=eglCreatePbufferSurface(d,c,dims); auto ctx=eglCreateContext(d,c,EGL_NO_CONTEXT,ver);
    REQUIRE(s!=EGL_NO_SURFACE && ctx!=EGL_NO_CONTEXT && eglMakeCurrent(d,s,s,ctx));
    play(d,s,argv[1],"h264",false,true); play(d,s,argv[1],"h264",true,false);
    play(d,s,argv[2],"hevc",true,false); play(d,s,argv[2],"hevc",false,false);
    highRequest(d,s,argv[3]);
    REQUIRE(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT) && eglDestroyContext(d,ctx)
        && eglDestroySurface(d,s) && eglTerminate(d));
}
