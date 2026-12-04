#include "qdnx_pipeline.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>
using namespace qdnx;
#define CHECK(t) do { if (!(t)) { std::cerr << __LINE__ << ": " #t "\n"; return 1; } } while (0)
int main() {
    CodecCounts c{};
    auto read = [&]{ return c; };
    PipelineMeter m;
    m.tick(1,true,25,7,10,read);
    for (unsigned i=1; i<=50; ++i) {
        ++c.frames; c.callsUs += 4300;
        m.present(i*40000+1,true,1200,16000);
    }
    m.tick(2000001,true,25,7,10,read);
    CHECK(m.report().latest && !m.report().lastStall);
    const auto& s = *m.report().latest;
    CHECK(s.codecObserved && s.codec.frames == 50 && s.shown == 50 && s.codec.hardware == 0 && s.gap == 40000);
    CHECK(s.decoderDrops == 0 && s.outputDrops == 0 && !pictureStalled(s));
    c.frames += 50; c.hardware += 50; c.tegra += 50;
    for (unsigned i=1; i<=20; ++i) m.present(2000001+i*90000,true,3000,8000);
    m.tick(4000001,true,25,8,17,read);
    const auto w = *m.report().lastStall;
    CHECK(w.codec.tegra == 50 && w.codec.frames == 50 && w.shown == 20 && w.outputDrops == 7 && w.decoderDrops == 1);
    CHECK(std::string_view(pipelineFinding(w)) == "解码出帧足，显示侧落后");
    PipelineWindow p = w;
    p.codec.frames = 23; p.codec.callsUs = 1700000;
    CHECK(std::string_view(pipelineFinding(p)) == "解码调用耗时突出");
    p.codec.copies = 23; p.codec.copyUs = 1350000;
    CHECK(std::string_view(pipelineFinding(p)) == "硬件帧回读耗时突出");
    p.wake = 154000;
    CHECK(std::string_view(pipelineFinding(p)) == "主线程迟取 mpv 更新");
    p.render = 220000;
    CHECK(std::string_view(pipelineFinding(p)) == "mpv 绘制／同步调用长");
    p.submit = 300000;
    CHECK(std::string_view(pipelineFinding(p)) == "界面帧循环／换帧等待长");
    p.ui = 400000;
    CHECK(std::string_view(pipelineFinding(p)) == "界面合成出现长帧");
    p = w; p.codecObserved = false;
    CHECK(std::string_view(pipelineFinding(p)) == "画面有停顿，证据不足");
    // Pause/seek/rebuffer never form a synthetic stall. Prior evidence is retained.
    m.tick(4010000,false,25,8,17,read); m.present(9000000,true,999999,999999);
    m.tick(9100000,true,25,8,17,read); m.tick(9300000,true,50,8,17,read);
    CHECK(m.report().latest->shown == 20 && m.report().lastStall->target == 25);
    for (unsigned i=1; i<=100; ++i) { ++c.frames; m.present(9300000+i*20000,true,1000,15000); }
    m.tick(11300000,true,50,0,{},read);
    CHECK(m.report().latest->shown == 100 && !m.report().latest->decoderDrops && !m.report().latest->outputDrops);
    CHECK(m.report().lastStall->shown == 20);
}
