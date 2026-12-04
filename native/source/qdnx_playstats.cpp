#include "qdnx_playstats.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace qdnx {

void PlaybackLoadingWatchdog::begin(Tick now) {
    began_ = now;
    outputIdle_.reset();
    resync_.reset();
    lastPosition_ = 0.;
}

PlaybackStall PlaybackLoadingWatchdog::sample(Tick now, const PlaybackLoadingSample& s) {
    const auto elapsed = [now](Tick since, Tick limit) { return now >= since && now - since >= limit; };
    if (!s.ready) {
        resync_.reset();
        if (s.loaded && s.gpu && !s.reading && !s.buffering && !s.seeking) {
            if (!outputIdle_) outputIdle_ = now;
            if (elapsed(*outputIdle_, limits_.outputIdleUs)) return {{Error::VideoFirstFrame}, PlaybackStage::Output};
        } else outputIdle_.reset();
        if (elapsed(began_, limits_.startupUs)) {
            const auto stage = s.reading || (s.loaded && s.buffering) ? PlaybackStage::Read :
                !s.loaded ? PlaybackStage::Container : s.gpu ? PlaybackStage::Output : PlaybackStage::Decode;
            return {{stage == PlaybackStage::Output && !s.seeking ? Error::VideoFirstFrame : Error::PlaybackLoading},
                    stage};
        }
        return {};
    }
    outputIdle_.reset();
    if (!s.seeking && (!s.buffering || s.paused)) {
        resync_.reset();
        return {};
    }
    if (!resync_ || std::abs(s.position - lastPosition_) >= .125) {
        resync_ = now;
        lastPosition_ = s.position;
    }
    return elapsed(*resync_, limits_.resyncUs) ?
        PlaybackStall{{Error::PlaybackLoading}, PlaybackStage::Read} : PlaybackStall{};
}

const char* renderBackendName(RenderBackend backend) {
    switch (backend) {
        case RenderBackend::Cpu: return "CPU";
        case RenderBackend::OpenGL: return "OpenGL";
        case RenderBackend::Deko3D: return "Deko3D";
        case RenderBackend::AudioOnly: return "无视频输出";
        default: return "未初始化";
    }
}

std::string actualDecoderLabel(bool audioOnly, const PlaybackFormats& formats) {
    if (audioOnly) return "纯音频";
    if (formats.hardware.empty()) return "未确认";
    if (formats.hardware == "no") return "软件解码";
    return "硬件解码 · " + formats.hardware;
}

std::string recentPlaybackLabel(const PlaybackEvidence& e) {
    if (!e.active) return "未在连续播放";
    std::string text;
    const auto add = [&](const char* signal) {
        if (!text.empty()) text += " · ";
        text += signal;
    };
    if (e.cacheWait) add("等缓存");
    if (e.decoderDrop) add("解码丢帧");
    if (e.outputDrop) add("输出丢帧");
    return !text.empty() ? text : e.dropsKnown ? "未见等缓存或丢帧" : "未见等缓存 · 丢帧数据不全";
}

const char* playbackStageName(PlaybackStage stage) {
    switch (stage) {
    case PlaybackStage::Authorize: return "获取播放授权";
    case PlaybackStage::Read: return "分段读取";
    case PlaybackStage::Container: return "识别容器";
    case PlaybackStage::Decode: return "解码音视频";
    case PlaybackStage::Output: return "输出音画";
    case PlaybackStage::Playing: return "播放";
    case PlaybackStage::None: return "—";
    }
    return "—";
}

void PlaybackIo::stage(PlaybackStage phase) {
    std::lock_guard<std::mutex> lock(mutex_);
    data_.stage = phase;
}

Tick clockUs() {
    return static_cast<Tick>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void PlaybackIo::authorization(Tick elapsed) {
    const std::lock_guard<std::mutex> lock(mutex_);
    data_.authorizationUs = elapsed;
}

void PlaybackIo::prefix(Tick elapsed, std::size_t bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    data_.prefixUs = elapsed;
    data_.prefixBytes = bytes;
}

void PlaybackIo::miss(Tick elapsed) {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++data_.misses;
    data_.missTime += elapsed;
}

void PlaybackIo::readActive(bool active, Tick now) {
    const std::lock_guard<std::mutex> lock(mutex_);
    data_.reading = active;
    if (active && !firstRead_) firstRead_ = now;
}

void PlaybackIo::receive(std::size_t bytes, Tick now) {
    if (!bytes) return;
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto slot = now / RateStep;
    auto& bucket = rate_[slot % RateSlots];
    if (bucket.slot != slot) bucket = {slot, 0};
    bucket.bytes += bytes;
}

void PlaybackIo::range(std::uint64_t offset, std::size_t size, RangeResult result, long status, TransferTiming timing) {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++data_.requests;
    data_.lastStatus = status;
    data_.last = timing;
    data_.wireBytes += timing.received;
    data_.connected += timing.newConnections;
    if (timing.connected && !timing.newConnections) ++data_.reused;
    if (result == RangeResult::Redirected) { ++data_.redirected; return; }
    if (result == RangeResult::Failed) { ++data_.failed; return; }
    if (!data_.accepted) data_.firstData = timing;
    ++data_.accepted;
    data_.verifiedBytes += size;
    data_.acceptTime += timing.elapsed;

    // Union clipped intersections to avoid double counting repeated reads of the same page.
    const auto end = offset + size;
    auto overlaps = recent_;
    std::sort(overlaps.begin(), overlaps.end(), [](Interval a, Interval b) { return a.begin < b.begin; });
    auto cursor = offset;
    for (const auto& span : overlaps) {
        const auto start = std::max(cursor, span.begin);
        const auto stop = std::min(end, span.end);
        if (stop > start) { data_.duplicateBytes += stop - start; cursor = stop; }
    }
    recent_[next_] = {offset, end};
    next_ = (next_ + 1) % recent_.size();
}

PlaybackIoReport PlaybackIo::snapshot(Tick now) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto report = data_;
    if (firstRead_) {
        const auto slot = now / RateStep;
        std::uint64_t bytes = 0;
        for (const auto& bucket : rate_) {
            if (bucket.slot <= slot && slot - bucket.slot < RateSlots) bytes += bucket.bytes;
        }
        // Include idle time in the displayed rate. Align to the sampled
        // buckets and avoid a misleading spike during the first 250 ms.
        const auto firstSlot = slot >= RateSlots - 1 ? slot - (RateSlots - 1) : 0;
        const auto since = std::max(firstSlot * RateStep, *firstRead_);
        const auto elapsed = std::max(RateStep, now >= since ? now - since : 0);
        // Bytes/us is decimal MB/s; one byte is eight bits.
        report.liveMBps = static_cast<double>(bytes) / elapsed;
    }
    return report;
}

std::optional<double> PlaybackIo::lastTransferMBps() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!firstRead_) return {};
    std::optional<Tick> newest;
    for (const auto& bucket : rate_)
        if (bucket.bytes && (!newest || bucket.slot > *newest)) newest = bucket.slot;
    if (!newest) return {};
    const auto oldest = *newest >= RateSlots - 1 ? *newest - (RateSlots - 1) : 0;
    std::uint64_t bytes = 0;
    for (const auto& bucket : rate_)
        if (bucket.slot >= oldest && bucket.slot <= *newest) bytes += bucket.bytes;
    const auto end = *newest * RateStep + RateStep; // Count the last bucket at full width.
    const auto begin = std::max(oldest * RateStep, *firstRead_);
    return static_cast<double>(bytes) / (end > begin ? std::max(RateStep, end - begin) : RateStep);
}

void BufferedRanges::add(double start, double end) {
    if (!std::isfinite(start) || !std::isfinite(end) || end <= start || end <= 0.) return;
    start = std::max(0., start);
    std::size_t first = 0, after = 0;
    while (first < count && items[first].end < start) ++first;
    after = first;
    while (after < count && items[after].start <= end) {
        start = std::min(start, items[after].start);
        end = std::max(end, items[after].end);
        ++after;
    }
    if (first == after && count == items.size()) return;
    if (after == first)
        std::move_backward(items.begin() + first, items.begin() + count, items.begin() + count + 1);
    else if (after > first + 1)
        std::move(items.begin() + after, items.begin() + count, items.begin() + first + 1);
    count = count - (after - first) + 1;
    items[first] = {start, end};
}

bool BufferedRanges::contains(double seconds) const {
    for (std::size_t i = 0; i < count; ++i)
        if (seconds >= items[i].start && seconds <= items[i].end) return true;
    return false;
}

void SeekQueue::relative(double step, double base, double duration, Tick now) {
    if (target_) {
        target_->seconds = std::clamp(target_->seconds + step, 0., duration);
        if (target_->relative) ++target_->presses;
        return;
    }
    target_ = SeekTarget{std::clamp(base + step, 0., duration), now, 1, true, true};
    due_ = now + 140'000;
}

void SeekQueue::absolute(double seconds, double duration, Tick now) {
    target_ = SeekTarget{std::clamp(seconds, 0., duration), now, 1, true, false};
    due_ = now;
}

std::optional<SeekTarget> SeekQueue::take(Tick now, double position, const BufferedRanges& cached) {
    if (!target_ || now < due_) return std::nullopt;
    auto next = *target_;
    next.exact = !next.relative || next.presses < 2 || std::abs(next.seconds - position) < 30. ||
                 cached.contains(next.seconds);
    clear();
    return next;
}

void FrameCadence::active(bool playing, Tick now) {
    if (playing && !start_) start_ = now;
    else if (!playing && start_) { start_.reset(); count_ = write_ = 0; }
}

void FrameCadence::shown(Tick now) {
    if (!start_) return;
    times_[write_] = now;
    write_ = (write_ + 1) % times_.size();
    count_ = std::min(count_ + 1, times_.size());
}

std::optional<FrameWindow> FrameCadence::sample(Tick now) const {
    constexpr Tick window = 2'000'000;
    if (!start_ || now < *start_ || now - *start_ < window) return {};
    const Tick begin = now - window;
    Tick last = begin, longest = 0;
    unsigned pictures = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto t = times_[(write_ + times_.size() - count_ + i) % times_.size()];
        if (t <= begin || t > now) continue;
        longest = std::max(longest, t - last);
        ++pictures;
        last = t;
    }
    return FrameWindow{pictures * 1'000'000. / window, std::max(longest, now - last)};
}

void FrameTiming::add(Tick us) {
    last = us;
    peak = std::max(peak, us);
    total += us;
    ++count;
}

void PlaybackTrace::begin(PlaybackMode mode, Tick started) {
    data = {};
    data.mode = mode;
    started_ = since_ = started;
    state_ = State::Idle;
    hadPlayback_ = false;
    lastWait_.reset();
    lastDecoderDrop_.reset();
    lastOutputDrop_.reset();
    previousDecoder_.reset();
    previousOutput_.reset();
}

void PlaybackTrace::activity(Tick now, bool eligible, bool buffering) {
    if (!eligible || !data.firstFrameUs) hadPlayback_ = false;
    else if (!buffering) hadPlayback_ = true;
    const auto next = !hadPlayback_ ? State::Idle :
                      buffering ? State::Buffering : State::Playing;
    if (data.mode == PlaybackMode::Wiliwili) {
        const auto track = [&](std::optional<std::uint64_t> count, std::optional<std::uint64_t>& previous,
                               std::optional<Tick>& last) {
            if (next == State::Idle || !count) { previous.reset(); last.reset(); return; }
            if (previous && *count > *previous) last = now;
            else if (previous && *count < *previous) last.reset(); // mpv reset its counter
            previous = count;
        };
        track(data.decoderDrops, previousDecoder_, lastDecoderDrop_);
        track(data.outputDrops, previousOutput_, lastOutputDrop_);
        if (next == State::Idle) lastWait_.reset();
        else if (next == State::Buffering) lastWait_ = now;
    }
    if (next == state_ || now < since_) return;
    if (state_ == State::Playing) data.playingUs += now - since_;
    if (state_ == State::Buffering) data.rebufferUs += now - since_;
    if (next == State::Buffering) ++data.rebufferCount;
    state_ = next;
    since_ = now;
}

PlaybackReport PlaybackTrace::snapshot(Tick now) const {
    auto result = data;
    if (data.mode == PlaybackMode::Wiliwili && state_ != State::Idle) {
        const auto recent = [now](const std::optional<Tick>& t) {
            return t && now >= *t && now - *t < 3'000'000;
        };
        result.recent = {true, state_ == State::Buffering || recent(lastWait_), recent(lastDecoderDrop_),
                         recent(lastOutputDrop_), previousDecoder_.has_value() && previousOutput_.has_value()};
    }
    if (now >= since_) {
        if (state_ == State::Playing) result.playingUs += now - since_;
        if (state_ == State::Buffering) result.rebufferUs += now - since_;
    }
    return result;
}

}
