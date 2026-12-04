#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace qdnx {
// Read-only counters from the selected libavcodec video decoder, before mpv's
// copy-back, FBO and UI. No file names, packet data, URLs or frame buffers.
struct CodecCounts {
    std::uint64_t frames{}, hardware{}, tegra{}, copies{}, callsUs{}, copyUs{};
};
struct PipelineWindow {
    std::uint64_t duration{}, shown{}, gap{}, wake{}, render{}, ui{}, submit{};
    CodecCounts codec{};
    std::optional<std::uint64_t> decoderDrops, outputDrops;
    double target{};
    bool codecObserved{};
    double rate(std::uint64_t count) const { return duration ? count * 1e6 / duration : 0.; }
};
struct PipelineReport { std::optional<PipelineWindow> latest, lastStall; };

inline bool pictureStalled(const PipelineWindow& w) {
    if (w.target <= 0.) return w.gap >= 200000;
    return w.rate(w.shown) < .8 * w.target || w.gap >= std::max(95000., 2.8e6 / w.target);
}
// A slow receive rate is NOT necessarily a slow decoder: downstream backpressure
// can make mpv stop requesting frames. Only report the strongest measured evidence.
inline const char* pipelineFinding(const PipelineWindow& w, bool threadedGl = false) {
    if (!pictureStalled(w)) return "本窗口未见持续掉速";
    const double budget = w.target > 0. ? 1e6 / w.target : 0.;
    const auto late = std::max(65000., 1.6 * budget);
    if (w.wake >= late && w.wake >= w.render && w.wake >= w.submit && w.wake >= w.ui)
        return threadedGl ? "视频线程迟取 mpv 更新" : "主线程迟取 mpv 更新";
    if (w.ui >= late && w.ui >= w.render && w.ui >= w.submit) return "界面合成出现长帧";
    if (w.submit >= late && w.submit >= w.render) return "界面帧循环／换帧等待长";
    if (w.render >= late) return "mpv 绘制／同步调用长";
    if (w.codecObserved && w.target > 0.) {
        const double decoded = w.rate(w.codec.frames);
        if (w.codec.copies && w.codec.copyUs >= .65 * w.duration && decoded < .85 * w.target)
            return "硬件帧回读耗时突出";
        if (w.codec.frames && w.codec.callsUs >= .65 * w.duration && decoded < .85 * w.target)
            return "解码调用耗时突出";
        if (decoded >= .9 * w.target && w.rate(w.shown) < .8 * w.target)
            return "解码出帧足，显示侧落后";
    }
    return "画面有停顿，证据不足";
}

// Same wall-clock interval for decoder, FBO and presentation. At most two
// small snapshots survive; the user can open the overlay *after* the freeze.
class PipelineMeter {
    using Time = std::uint64_t;
    using Drops = std::optional<Time>;
    static Drops delta(Drops a, Drops b) { return a && b && *b >= *a ? Drops(*b - *a) : std::nullopt; }
    Time start_{}, lastShown_{};
    bool active_ = false;
    double target_{};
    CodecCounts base_{};
    Drops decoderBase_, outputBase_;
    PipelineWindow working_{};
    PipelineReport report_{};
public:
    template<class Snapshot>
    void tick(Time now, bool playing, double target, Drops dec, Drops out, Snapshot read) {
        if (!playing) { active_ = false; return; }
        if (!active_ || now < start_ || std::abs(target_ - target) > .1) {
            active_ = true; start_ = lastShown_ = now; target_ = target; base_ = read();
            working_ = {}; decoderBase_ = dec; outputBase_ = out;
            return;
        }
        if (now - start_ < 2000000) return;
        const auto end = read();
        auto w = working_;
        w.target = target_; w.duration = now - start_;
        w.gap = std::max(w.gap, now - lastShown_);
        w.codec = {end.frames - base_.frames, end.hardware - base_.hardware, end.tegra - base_.tegra,
                   end.copies - base_.copies, end.callsUs - base_.callsUs, end.copyUs - base_.copyUs};
        w.codecObserved = end.frames != 0;
        w.decoderDrops = delta(decoderBase_, dec); w.outputDrops = delta(outputBase_, out);
        report_.latest = w;
        if (pictureStalled(w)) report_.lastStall = w;
        // Preserve the previous presentation time: a freeze can straddle a
        // window boundary. Don't split a 160 ms gap into two innocuous 80s.
        start_ = now; base_ = end; decoderBase_ = dec; outputBase_ = out; working_ = {};
    }
    void renderTime(Time us) { if (active_) working_.render = std::max(working_.render, us); }
    void wakeDelay(Time us) { if (active_) working_.wake = std::max(working_.wake, us); }
    void present(Time now, bool fresh, Time compose, Time submit) {
        if (!active_ || now < lastShown_) return;
        working_.ui = std::max(working_.ui, compose);
        working_.submit = std::max(working_.submit, submit);
        if (fresh) {
            ++working_.shown; working_.gap = std::max(working_.gap, now - lastShown_); lastShown_ = now;
        }
    }
    const PipelineReport& report() const { return report_; }
};
}
