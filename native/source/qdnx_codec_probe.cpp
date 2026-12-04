#include "qdnx_codec_probe.hpp"
#include "qdnx_playback.hpp"
#include <atomic>
#include <cerrno>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}
#if defined(QDNX_HOST_HLS_INTERPOSE)
#include <dlfcn.h>
#endif

namespace {
using namespace qdnx;
std::atomic<bool> active{};
using Counter = std::atomic<std::uint64_t>;
Counter ordinary{}, otherHw{}, tegra{}, copies{}, callsUs{}, copyUs{};
constexpr auto relaxed = std::memory_order_relaxed;
bool selected(const AVCodecContext* c) {
    // Only the playback decoder has one of these explicit vd-lavc-o=max_pixels
    // values. Exclude audio, image loaders and libavformat's stream-info probes.
    return c && c->codec_type == AVMEDIA_TYPE_VIDEO && (c->max_pixels == SoftwarePixels || c->max_pixels == HardwarePixels)
        && active.load(relaxed);
}
bool hardwareFrame(const AVFrame* f) {
    if (!f) return false;
    if (f->hw_frames_ctx) return true;
    const auto* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(f->format));
    return desc && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL);
}
template<class F> int receive(F real, AVCodecContext* c, AVFrame* f) {
    if (!selected(c)) return real(c,f);
    const auto t = clockUs();
    const int rc = real(c,f);
    callsUs.fetch_add(clockUs() - t, relaxed);
    if (rc == 0 && f) {
#if defined(__SWITCH__)
        if (f->format == AV_PIX_FMT_NVTEGRA) tegra.fetch_add(1, relaxed);
        else
#endif
        if (hardwareFrame(f)) otherHw.fetch_add(1, relaxed);
        else ordinary.fetch_add(1, relaxed);
    }
    return rc;
}
template<class F> int sendPacket(F real, AVCodecContext* c, const AVPacket* p) {
    if (!selected(c)) return real(c,p);
    const auto t = clockUs();
    const int rc = real(c,p);
    callsUs.fetch_add(clockUs() - t, relaxed);
    return rc;
}
template<class F> int transfer(F real, AVFrame* dst, const AVFrame* src, int flags) {
    if (!active.load(relaxed) || !src || !dst || !src->hw_frames_ctx || dst->hw_frames_ctx) return real(dst,src,flags);
    const auto t = clockUs();
    const int rc = real(dst,src,flags);
    if (rc == 0 && !hardwareFrame(dst)) {
        copyUs.fetch_add(clockUs() - t, relaxed);
        copies.fetch_add(1, relaxed);
    }
    return rc;
}
}
namespace qdnx {
void beginCodecProbe() {
    ordinary.store(0,relaxed); otherHw.store(0,relaxed); tegra.store(0,relaxed); copies.store(0,relaxed);
    callsUs.store(0,relaxed); copyUs.store(0,relaxed); active.store(true,std::memory_order_release);
}
void endCodecProbe() { active.store(false,std::memory_order_release); }
CodecCounts readCodecProbe() {
    const auto t = tegra.load(relaxed), h = otherHw.load(relaxed) + t;
    return {ordinary.load(relaxed) + h, h, t, copies.load(relaxed), callsUs.load(relaxed), copyUs.load(relaxed)};
}
}
#if defined(QDNX_HOST_HLS_INTERPOSE)
// On the desktop libmpv is a shared library. The Switch uses the static calls below.
extern "C" int avcodec_receive_frame(AVCodecContext* c, AVFrame* f) {
    static const auto real = reinterpret_cast<decltype(&avcodec_receive_frame)>(dlsym(RTLD_NEXT,"avcodec_receive_frame"));
    return real ? receive(real,c,f) : AVERROR(ENOSYS);
}
extern "C" int avcodec_send_packet(AVCodecContext* c, const AVPacket* p) {
    static const auto real = reinterpret_cast<decltype(&avcodec_send_packet)>(dlsym(RTLD_NEXT,"avcodec_send_packet"));
    return real ? sendPacket(real,c,p) : AVERROR(ENOSYS);
}
extern "C" int av_hwframe_transfer_data(AVFrame* d, const AVFrame* s, int flags) {
    static const auto real = reinterpret_cast<decltype(&av_hwframe_transfer_data)>(dlsym(RTLD_NEXT,"av_hwframe_transfer_data"));
    return real ? transfer(real,d,s,flags) : AVERROR(ENOSYS);
}
#else
extern "C" int __real_avcodec_receive_frame(AVCodecContext*, AVFrame*);
extern "C" int __real_avcodec_send_packet(AVCodecContext*, const AVPacket*);
extern "C" int __real_av_hwframe_transfer_data(AVFrame*, const AVFrame*, int);
extern "C" int __wrap_avcodec_receive_frame(AVCodecContext* c, AVFrame* f) { return receive(__real_avcodec_receive_frame,c,f); }
extern "C" int __wrap_avcodec_send_packet(AVCodecContext* c, const AVPacket* p) { return sendPacket(__real_avcodec_send_packet,c,p); }
extern "C" int __wrap_av_hwframe_transfer_data(AVFrame* d, const AVFrame* s, int flags) { return transfer(__real_av_hwframe_transfer_data,d,s,flags); }
#endif
