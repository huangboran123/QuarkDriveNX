#ifdef NDEBUG
#undef NDEBUG
#endif
#include "qdnx_usb_live.hpp"
#include <cassert>
int main(){
    using namespace qdnx;
    using namespace usbtrace;
    static_assert(sizeof(Packet)==64);
    std::array<ControlDirection,2> directions{}; std::array<std::size_t,2> bytes{};
    unsigned calls=0; auto step=[&](ControlDirection dir,std::size_t n){
        assert(calls<2);directions[calls]=dir;bytes[calls++]=n;return true;
    };
    assert(controlRead(27,step) && calls==2 && directions[0]==ControlDirection::In && bytes[0]==27);
    assert(directions[1]==ControlDirection::Out && bytes[1]==0);
    calls=0;assert(controlAck(step) && calls==1 && directions[0]==ControlDirection::In && bytes[0]==0);
    calls=0;assert(!controlRead(64,[&](auto,auto){++calls;return false;}) && calls==1);
    calls=0;assert(!controlRead(64,[&](auto,auto){return ++calls==1;}) && calls==2);
    auto read=[](const Packet& p,int i){return unsigned(p[i])+(unsigned(p[i+1])<<8);};
    const auto a=packet(0x12345678,1,1024);
    assert(a[0]==1 && a[4]=='1' && a[6]==0 && a[12]==0x78 && read(a,34)==Missing);
    PlaybackStatus s{};s.hasFrame=true;s.buffering=false;s.position=14.250;
    PlaybackReport r{};r.backend=RenderBackend::OpenGL;r.formats.video="hevc";r.formats.hardware="nvtegra-copy";
    r.width=3840;r.height=2160;r.sourceFps=30;r.requestedHardware=true;r.sessionCodec.tegra=11;
    PipelineWindow w{};w.duration=2000000;w.shown=50;w.codec.frames=60;w.codecObserved=true;w.gap=165000;
    r.pipeline.latest=w;r.io.liveMBps=12.35;
    auto p=packet(2,1,2100,&s,&r);
    assert(p[6]==2 && p[7]==2 && p[8]==2 && p[9]==1 && p[11]==1);
    assert(read(p,28)==3840 && read(p,34)==3000 && read(p,36)==2500 && read(p,38)==165 && read(p,56)==1235);
    s.paused=true;r.formats.hardware="no";p=packet(3,1,3100,&s,&r);
    assert(p[6]==4 && p[7]==1 && !p[11] && read(p,34)==Missing);
    assert(metric(NAN)==Missing && metric(1000000)==65534);
}
