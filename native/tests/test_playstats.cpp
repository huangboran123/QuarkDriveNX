#include "qdnx_playstats.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>

#define CHECK(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; return 1; } } while (0)

int main() {
    using namespace qdnx;
    {
        FrameCadence clock;
        clock.active(true, 0);
        for (Tick t = 40'000; t <= 3'000'000; t += 40'000) clock.shown(t);
        CHECK(!clock.sample(1'999'999));
        const auto normal = clock.sample(3'000'000);
        CHECK(normal && normal->fps == 25 && normal->longestGap == 40'000);
        CHECK(clock.sample(4'000'000)->fps == 12.5 && clock.sample(4'000'000)->longestGap == 1'000'000);
        CHECK(clock.sample(5'000'000)->fps == 0 && clock.sample(5'000'000)->longestGap == 2'000'000);
        clock.active(false, 5'000'001);
        clock.shown(5'000'002);
        clock.active(true, 6'000'000);
        CHECK(!clock.sample(7'000'000));
        for (unsigned i = 1; i <= 300; ++i) clock.shown(6'000'000 + i * 1'000'000ULL / 60);
        CHECK(clock.sample(11'000'000)->fps == 60);
    }
    PlaybackFormats formats;
    CHECK(actualDecoderLabel(false, formats) == "未确认");
    formats.hardware = "no";
    CHECK(actualDecoderLabel(false, formats) == "软件解码");
    formats.hardware = "nvtegra";
    CHECK(actualDecoderLabel(false, formats) == "硬件解码 · nvtegra");
    CHECK(actualDecoderLabel(true, formats) == "纯音频");
    CHECK(std::string_view(renderBackendName(RenderBackend::Deko3D)) == "Deko3D");
    CHECK(std::string_view(renderBackendName(RenderBackend::OpenGL)) == "OpenGL");
    {
        PlaybackIo throughput;
        CHECK(!throughput.snapshot(1'000'000).liveMBps);
        throughput.readActive(true, 1'000'000);
        CHECK(throughput.snapshot(1'100'000).reading && throughput.snapshot(1'100'000).liveMbps() == 0.);
        throughput.receive(500'000, 1'250'000);
        const auto active = throughput.snapshot(1'500'000);
        CHECK(active.liveMBps == 1. && active.liveMbps() == 8. && active.accepted == 0);
        throughput.readActive(false, 1'600'000);
        CHECK(!throughput.snapshot(1'750'000).reading && throughput.snapshot(1'750'000).liveMBps > 0.);
        CHECK(throughput.snapshot(3'250'000).liveMBps == 0.);
        throughput.readActive(true, 3'250'000);
        throughput.receive(250'000, 3'300'000); // Overwrites the old ring slot.
        CHECK(throughput.snapshot(3'500'000).liveMBps == 250'000. / 1'750'000.);
    }
    CHECK(firstReadBytes(PlaybackMode::Optimized) == 256 * 1024);
    CHECK(firstReadBytes(PlaybackMode::Reference) == 1024 * 1024);
    CHECK(firstReadBytes(PlaybackMode::Wiliwili) == 0);
    CHECK(firstReadBytes(PlaybackMode::Trial512) == 512 * 1024);

    {
        PlaybackLoadingWatchdog guard({10'000, 3'000, 5'000});
        guard.begin(1'000);
        PlaybackLoadingSample state;
        state.reading = true;
        CHECK(!guard.sample(10'999, state).problem);
        const auto transport = guard.sample(11'000, state);
        CHECK(transport.problem.kind == Error::PlaybackLoading && transport.stage == PlaybackStage::Read);

        guard.begin(1'000);
        state = {};
        state.loaded = state.gpu = true;
        CHECK(!guard.sample(2'000, state).problem);
        state.reading = true; // Returning I/O resets the idle-output timeout.
        CHECK(!guard.sample(4'999, state).problem);
        state.reading = false;
        CHECK(!guard.sample(5'000, state).problem);
        CHECK(!guard.sample(7'999, state).problem);
        const auto output = guard.sample(8'000, state);
        CHECK(output.problem.kind == Error::VideoFirstFrame && output.stage == PlaybackStage::Output);

        guard.begin(1'000);
        state.ready = state.buffering = state.paused = true;
        CHECK(!guard.sample(11'000, state).problem);
        CHECK(!guard.sample(111'000, state).problem); // User pause is not a stall.
        state.seeking = true;
        CHECK(!guard.sample(111'100, state).problem);
        state.position = 12.; // An actual new timeline position resets the time.
        CHECK(!guard.sample(116'500, state).problem);
        CHECK(!guard.sample(121'499, state).problem);
        CHECK(guard.sample(121'500, state).problem.kind == Error::PlaybackLoading);
        state.seeking = state.paused = state.buffering = false;
        CHECK(!guard.sample(130'000, state).problem);
    }

    BufferedRanges r;
    r.add(10., 13.); r.add(2., 5.); r.add(7., 9.); r.add(4., 11.);
    r.add(20., 25.); r.add(-1., 1.);
    r.add(27., std::numeric_limits<double>::infinity());
    CHECK(r.count == 3 && r.contains(0.) && r.contains(12.) && !r.contains(16.));

    SeekQueue q;
    q.relative(10., 3., 120., 20'000);
    q.relative(10., 4., 120., 80'000);
    q.relative(10., 6., 120., 150'000);
    CHECK(!q.take(159'999, 2., r));
    const auto far = q.take(160'000, 2., r);
    CHECK(far && far->seconds == 33. && far->presses == 3 && !far->exact && far->requested == 20'000);
    q.relative(10., 2., 120., 240'000);
    q.relative(10., 30., 120., 270'000);
    const auto cached = q.take(380'000, 0., r);
    CHECK(cached && cached->seconds == 22. && cached->exact);
    q.relative(60., 5., 120., 480'000);
    q.absolute(150., 120., 500'000);
    const auto touch = q.take(500'000, 1., {});
    CHECK(touch && touch->seconds == 120. && touch->exact && !q.pending());

    PlaybackIo io;
    io.authorization(30);
    io.prefix(160, 20);
    io.range(10, 20, RangeResult::Accepted, 206, {});
    io.range(25, 10, RangeResult::Accepted, 206, {});
    io.range(15, 16, RangeResult::Accepted, 206, {});
    io.range(0, 20, RangeResult::Redirected, 302, {});
    io.range(0, 20, RangeResult::Failed, 403, {});
    io.miss(50);
    const auto m = io.snapshot();
    CHECK(m.requests == 5 && m.accepted == 3 && m.failed == 1 && m.redirected == 1 && m.duplicateBytes == 21);
    CHECK(m.verifiedBytes == 46 && m.misses == 1 && m.missTime == 50 && m.lastStatus == 403);
    CHECK(m.authorizationUs == 30 && m.prefixBytes == 20);

    PlaybackTrace trace;
    trace.begin(PlaybackMode::Optimized, 1000);
    trace.activity(1100, true, true); // Startup never counts.
    CHECK(trace.snapshot(1200).rebufferCount == 0 && trace.snapshot(1200).rebufferUs == 0);
    trace.data.firstFrameUs = 250;
    trace.activity(1240, true, true); // A decoded startup frame alone is not proof that playback began.
    CHECK(trace.snapshot(1245).rebufferCount == 0);
    trace.activity(1250, true, false);
    trace.activity(1500, true, true);
    CHECK(trace.snapshot(1700).rebufferCount == 1 && trace.snapshot(1700).rebufferUs == 200);
    trace.activity(1800, false, true); // Manual pause / seek starts.
    trace.activity(2500, false, true);
    trace.activity(2800, true, false);
    CHECK(trace.snapshot(3000).rebufferUs == 300 && trace.snapshot(3000).playingUs == 450);

    trace.begin(PlaybackMode::Wiliwili, 0);
    trace.activity(1, true, true);
    CHECK(!trace.snapshot(2).recent.active); // Initial loading is not stutter.
    trace.data.firstFrameUs = 20;
    trace.activity(30, true, false);
    CHECK(recentPlaybackLabel(trace.snapshot(30).recent) == "未见等缓存 · 丢帧数据不全");
    trace.data.decoderDrops = 2;
    trace.data.outputDrops = 8;
    trace.activity(50, true, false);
    CHECK(recentPlaybackLabel(trace.snapshot(50).recent) == "未见等缓存或丢帧"); // Baseline, not increments.
    trace.data.decoderDrops = 3;
    trace.activity(100, true, true);
    trace.data.outputDrops = 9;
    trace.activity(200, true, false);
    CHECK(recentPlaybackLabel(trace.snapshot(201).recent) == "等缓存 · 解码丢帧 · 输出丢帧");
    CHECK(recentPlaybackLabel(trace.snapshot(3'000'101).recent) == "输出丢帧");
    trace.activity(3'000'102, false, true); // Pause/seek clears historic signals and counter baselines.
    CHECK(!trace.snapshot(3'000'103).recent.active);
    trace.data.outputDrops = 14;
    trace.activity(3'000'110, true, false);
    CHECK(recentPlaybackLabel(trace.snapshot(3'000'111).recent) == "未见等缓存或丢帧");
    trace.data.outputDrops = 15;
    trace.activity(3'000'120, true, false);
    trace.data.outputDrops = 0;
    trace.activity(3'000'121, true, false);
    CHECK(!trace.snapshot(3'000'121).recent.outputDrop);
    std::cout << "Byte metrics, buffered ranges, seek batching and playback-only stall accounting passed\n";
}
