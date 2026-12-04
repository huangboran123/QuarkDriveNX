#pragma once
#include "qdnx_playback.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace qdnx::usbtrace {
// Lab-only USB HID, never a keyboard, mouse, storage device or debugger.
// 1209:0001 is pid.codes' private, non-unique test PID. Never ship on a product.
inline constexpr unsigned Vendor=0x1209, Product=0x0001, Page=0xff61, Usage=0x31;
#ifdef QDNX_SYNC_LAB
inline constexpr char ProductName[]="QuarkDriveNX GL Sync 2";
#else
inline constexpr char ProductName[]="QuarkDriveNX USB Live 2";
#endif
using Packet=std::array<std::uint8_t,64>;
inline constexpr auto Missing=std::uint16_t{0xffff};
// Endpoint zero has a status stage in the opposite direction to its data.
// libnx does NOT queue this second transfer for the application.
enum class ControlDirection { In, Out };
template<class Transfer>
bool controlRead(std::size_t bytes, Transfer&& transfer) {
    return transfer(ControlDirection::In,bytes) && transfer(ControlDirection::Out,0);
}
template<class Transfer>
bool controlAck(Transfer&& transfer) { return transfer(ControlDirection::In,0); }
inline std::uint16_t metric(double value,double scale=1) {
    if (!std::isfinite(value) || value<0) return Missing;
    return static_cast<std::uint16_t>(std::min(65534.,std::round(value*scale)));
}
inline void put16(Packet& p,unsigned o,std::uint16_t v){p[o]=v&255;p[o+1]=v>>8;}
inline void put32(Packet& p,unsigned o,std::uint32_t v){put16(p,o,v&65535);put16(p,o+2,v>>16);}
inline unsigned codec(std::string_view name) {
    constexpr std::string_view names[]{"h264","hevc","vp9","av1","mpeg2video","vp8","mpeg4"};
    for(unsigned i=0;i<sizeof(names)/sizeof(*names);++i) if(name==names[i])return i+1;
    return 0;
}
// One fixed-length, little-endian numeric report. No strings from the player
// are copied: file names, URLs, accounts, cookies and media cannot cross USB.
inline Packet packet(std::uint32_t seq,std::uint32_t session,std::uint32_t now,
                     const PlaybackStatus* s=nullptr,const PlaybackReport* r=nullptr) {
    Packet p{}; p.fill(255);p[0]=1;p[1]='Q';p[2]='D';p[3]='U';p[4]='1';p[5]=1;
    p[6]=0;p[7]=0;p[8]=0;p[9]=0;p[10]=0;p[11]=0;
    put32(p,12,seq);put32(p,16,session);put32(p,20,now);
    if(!s || !r) return p;
    p[6]=s->error ? 7 : s->ended ? 6 : s->seeking||s->seekTarget ? 5 :
         s->paused ? 4 : !s->ready() ? 1 : s->buffering ? 3 : 2;
    const auto& hw=r->formats.hardware;
    p[7]=hw=="no" ? 1 : hw=="nvtegra"||hw=="nvtegra-copy" ? 2 : hw.empty() ? 0 : 3;
    p[8]=codec(r->formats.video);p[9]=r->backend==RenderBackend::OpenGL ? 1 : r->backend==RenderBackend::AudioOnly ? 2 : 0;
    p[10]=(r->requestedHardware?1:0)|(r->io.reading?2:0)|(r->sessionCodec.tegra?4:0);
    if(std::isfinite(s->position)&&s->position>=0)
        put32(p,24,static_cast<std::uint32_t>(std::min(4294967294.,std::round(s->position*1000.))));
    put16(p,28,metric(r->width));put16(p,30,metric(r->height));
    if(r->sourceFps) put16(p,32,metric(*r->sourceFps,100));
    // Window numbers describe the last complete continuous-play window, not
    // the current buffering/paused instant. Unknowns are distinct from zero.
    if (auto& w=r->pipeline.latest; w && p[6]==2) {
        p[11]=1;
        if(w->codecObserved)put16(p,34,metric(w->rate(w->codec.frames),100));
        put16(p,36,metric(w->rate(w->shown),100));put16(p,38,metric(w->gap,.001));
        put16(p,40,metric(w->render,.001));put16(p,42,metric(w->ui,.001));put16(p,44,metric(w->submit,.001));
        put16(p,46,metric(w->wake,.001));if(w->codecObserved)put16(p,48,metric(w->codec.tegra));
        if(w->decoderDrops)put16(p,50,metric(*w->decoderDrops));
        if(w->outputDrops)put16(p,52,metric(*w->outputDrops));
        if(w->codec.copies)put16(p,54,metric(double(w->codec.copyUs)/w->codec.copies,.001));
    }
    if(r->io.liveMBps)put16(p,56,metric(*r->io.liveMBps,100));
    if(s->cacheSeconds)put16(p,58,metric(*s->cacheSeconds,100));
    put16(p,60,metric(s->speed,100));put16(p,62,metric(r->rebufferCount));return p;
}
#ifdef __SWITCH__
void start(); void stop(); void publish(const Packet& sample);
#endif
}
