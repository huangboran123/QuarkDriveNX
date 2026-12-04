#include "qdnx_ui_sound.hpp"

#if defined(QDNX_WILI_OSD)
#include "qdnx_wili_osd.hpp"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__SWITCH__)
#include <malloc.h>
#include <switch.h>
#include <pulsar.h>
#endif

namespace qdnx {
namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr int kMaxVoices = 8;
constexpr std::size_t kBufferFrames = 480; // 10 ms at 48 kHz for crisp tactile response
constexpr std::size_t kChannels = 2;
constexpr std::size_t kBufferBytes = kBufferFrames * kChannels * sizeof(std::int16_t);
constexpr std::size_t kAlignedBufferSize = (kBufferBytes + 0xFFFu) & ~std::size_t{0xFFFu}; // 0x1000 aligned

struct PcmClip {
    std::vector<std::int16_t> samples; // Interleaved stereo Int16 at outputRate
    std::size_t frames() const { return samples.size() / kChannels; }
    bool valid() const { return samples.size() >= kChannels; }
};

inline std::int16_t clampSample(double v) {
    return static_cast<std::int16_t>(std::clamp(v, -32767.0, 32767.0));
}

// Resample mono or dual-channel float/int16 PCM into interleaved stereo Int16 at targetRate.
PcmClip resampleToStereo(const std::vector<std::int16_t>& left,
                         const std::vector<std::int16_t>& right,
                         std::uint32_t srcRate,
                         std::uint32_t dstRate,
                         float gain = 0.65f) {
    PcmClip out;
    if (left.empty() || !srcRate || !dstRate) return out;
    const auto srcFrames = left.size();
    const bool stereo = right.size() == srcFrames;
    const auto dstFrames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::llround(static_cast<double>(srcFrames) * dstRate / srcRate)));
    // Cap any single UI clip to 1.2s so malformed archives cannot blow RAM.
    const auto capped = std::min<std::size_t>(dstFrames, static_cast<std::size_t>(dstRate) * 6 / 5);
    out.samples.resize(capped * kChannels);
    const double step = static_cast<double>(srcRate) / static_cast<double>(dstRate);
    for (std::size_t i = 0; i < capped; ++i) {
        const double pos = i * step;
        const auto idx = static_cast<std::size_t>(pos);
        const auto next = std::min(idx + 1, srcFrames - 1);
        const double frac = pos - static_cast<double>(idx);
        const double l = (left[idx] * (1.0 - frac) + left[next] * frac) * gain;
        const double r = stereo ? (right[idx] * (1.0 - frac) + right[next] * frac) * gain : l;
        out.samples[i * 2] = clampSample(l);
        out.samples[i * 2 + 1] = clampSample(r);
    }
    return out;
}

// Tasteful Switch-inspired procedural UI sound fallback when qlaunch.bfsar is unavailable
// (e.g., emulators without dumped Horizon OS qlaunch title).
PcmClip synthesizeFallback(brls::Sound sound, std::uint32_t rate) {
    if (sound == brls::SOUND_NONE || !rate) return {};
    auto makeTone = [&](double durSec, auto sampleFn) -> PcmClip {
        const auto frames = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(durSec * rate)));
        PcmClip clip;
        clip.samples.resize(frames * kChannels);
        for (std::size_t i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(rate);
            const double envFade = (i < 48) ? (static_cast<double>(i) / 48.0) :
                                   (frames - i < 96) ? (static_cast<double>(frames - i) / 96.0) : 1.0;
            const double v = sampleFn(t, durSec) * envFade * 11500.0;
            const auto s = clampSample(v);
            clip.samples[i * 2] = s;
            clip.samples[i * 2 + 1] = s;
        }
        return clip;
    };

    switch (sound) {
        case brls::SOUND_FOCUS_CHANGE:
            // Crisp, warm Switch cursor tick (26 ms)
            return makeTone(0.026, [](double t, double) {
                const double env = std::exp(-t * 145.0);
                const double f = 1120.0 * std::exp(-t * 28.0) + 520.0;
                return env * (0.75 * std::sin(kTwoPi * f * t) + 0.25 * std::sin(kTwoPi * (f * 2.0) * t)) * 0.65;
            });
        case brls::SOUND_FOCUS_SIDEBAR:
            // Slightly deeper rounded navigation tick (32 ms)
            return makeTone(0.032, [](double t, double) {
                const double env = std::exp(-t * 115.0);
                const double f = 820.0 * std::exp(-t * 24.0) + 420.0;
                return env * (0.80 * std::sin(kTwoPi * f * t) + 0.20 * std::sin(kTwoPi * (f * 1.5) * t)) * 0.70;
            });
        case brls::SOUND_CLICK:
            // Crisp two-stage Switch confirm pop (78 ms)
            return makeTone(0.078, [](double t, double) {
                const double body = std::exp(-t * 58.0) * std::sin(kTwoPi * (740.0 + 380.0 * t) * t);
                const double chime = std::exp(-t * 42.0) * std::sin(kTwoPi * 1480.0 * t) * 0.45;
                const double snap = std::exp(-t * 260.0) * std::sin(kTwoPi * 2200.0 * t) * 0.30;
                return (body * 0.65 + chime + snap) * 0.78;
            });
        case brls::SOUND_CLICK_SIDEBAR:
            // Smooth ascending Switch sidebar select chime (70 ms)
            return makeTone(0.070, [](double t, double) {
                const double env = std::exp(-t * 50.0);
                const double f = t < 0.022 ? 660.0 : 990.0;
                return env * (0.78 * std::sin(kTwoPi * f * t) + 0.22 * std::sin(kTwoPi * (f * 2.0) * t)) * 0.72;
            });
        case brls::SOUND_BACK:
            // Gentle descending Switch back sweep (80 ms)
            return makeTone(0.080, [](double t, double) {
                const double env = std::exp(-t * 46.0);
                const double f = 860.0 - 4200.0 * t;
                const double clampedF = std::max(420.0, f);
                return env * (0.82 * std::sin(kTwoPi * clampedF * t) + 0.18 * std::sin(kTwoPi * (clampedF * 1.5) * t)) * 0.72;
            });
        case brls::SOUND_FOCUS_ERROR:
            // Muted tactile low boundary double-thud (92 ms)
            return makeTone(0.092, [](double t, double) {
                const double p1 = std::exp(-t * 95.0) * std::sin(kTwoPi * 240.0 * t);
                const double p2 = t > 0.040 ? std::exp(-(t - 0.040) * 95.0) * std::sin(kTwoPi * 196.0 * (t - 0.040)) : 0.0;
                return (p1 + p2 * 0.85) * 0.68;
            });
        case brls::SOUND_CLICK_ERROR:
            // Soft muted error double-tone (115 ms)
            return makeTone(0.115, [](double t, double) {
                const double p1 = std::exp(-t * 72.0) * (0.7 * std::sin(kTwoPi * 310.0 * t) + 0.3 * std::sin(kTwoPi * 465.0 * t));
                const double p2 = t > 0.048 ? std::exp(-(t - 0.048) * 68.0) *
                    (0.7 * std::sin(kTwoPi * 235.0 * (t - 0.048)) + 0.3 * std::sin(kTwoPi * 352.0 * (t - 0.048))) : 0.0;
                return (p1 + p2 * 0.90) * 0.70;
            });
        case brls::SOUND_HONK:
            // Crisp Switch lock/unlock dual snap (110 ms)
            return makeTone(0.110, [](double t, double) {
                const double p1 = std::exp(-t * 85.0) * std::sin(kTwoPi * 1046.5 * t);
                const double p2 = t > 0.036 ? std::exp(-(t - 0.036) * 52.0) * std::sin(kTwoPi * 1568.0 * (t - 0.036)) : 0.0;
                return (p1 * 0.7 + p2 * 0.85) * 0.72;
            });
        case brls::SOUND_TOUCH:
            // Ultra-light glassy finger tap (22 ms)
            return makeTone(0.022, [](double t, double) {
                const double env = std::exp(-t * 170.0);
                const double f = 1340.0 * std::exp(-t * 25.0) + 640.0;
                return env * std::sin(kTwoPi * f * t) * 0.55;
            });
        case brls::SOUND_TOUCH_UNFOCUS:
            // Soft muted release tap (26 ms)
            return makeTone(0.026, [](double t, double) {
                const double env = std::exp(-t * 145.0);
                const double f = 680.0 * std::exp(-t * 20.0) + 340.0;
                return env * std::sin(kTwoPi * f * t) * 0.50;
            });
        case brls::SOUND_SLIDER_TICK:
            // Micro crisp slider tick (16 ms)
            return makeTone(0.016, [](double t, double) {
                const double env = std::exp(-t * 230.0);
                return env * std::sin(kTwoPi * 1680.0 * t) * 0.45;
            });
        case brls::SOUND_SLIDER_RELEASE:
            // Clean settling slider release chime (54 ms)
            return makeTone(0.054, [](double t, double) {
                const double env = std::exp(-t * 68.0);
                const double f = 940.0 + 4800.0 * t;
                return env * std::sin(kTwoPi * std::min(1320.0, f) * t) * 0.62;
            });
        default:
            return {};
    }
}

#if defined(__SWITCH__)
// Official Borealis / wiliwili qlaunch.bfsar sound names (borealis/platforms/switch/switch_audio.cpp).
constexpr std::array<const char*, brls::_SOUND_MAX> kQlaunchNames = {
    "",                     // SOUND_NONE
    "SeBtnFocus",           // SOUND_FOCUS_CHANGE
    "SeKeyErrorCursor",     // SOUND_FOCUS_ERROR
    "SeBtnDecide",          // SOUND_CLICK
    "SeFooterDecideFinish", // SOUND_BACK
    "SeNaviFocus",          // SOUND_FOCUS_SIDEBAR
    "SeKeyError",           // SOUND_CLICK_ERROR
    "SeUnlockKeyZR",        // SOUND_HONK
    "SeNaviDecide",         // SOUND_CLICK_SIDEBAR
    "SeTouchUnfocus",       // SOUND_TOUCH_UNFOCUS
    "SeTouch",              // SOUND_TOUCH
    "SeSliderTickOver",     // SOUND_SLIDER_TICK
    "SeSliderRelease",      // SOUND_SLIDER_RELEASE
};

std::vector<std::int16_t> decodeDspAdpcm(const std::uint8_t* src,
                                         std::size_t srcBytes,
                                         std::uint32_t sampleCount,
                                         const PLSR_BFWAVAdpcmInfo& adpcm) {
    std::vector<std::int16_t> out;
    out.reserve(sampleCount);
    std::int16_t yn1 = adpcm.main.yn1;
    std::int16_t yn2 = adpcm.main.yn2;
    std::size_t offset = 0;
    std::uint32_t decoded = 0;
    while (decoded < sampleCount && offset < srcBytes) {
        const std::uint8_t header = src[offset++];
        const int pred = std::min<int>((header >> 4) & 0x0F, 7);
        const int scale = 1 << (header & 0x0F);
        const int c1 = static_cast<std::int16_t>(adpcm.coeffs[pred * 2]);
        const int c2 = static_cast<std::int16_t>(adpcm.coeffs[pred * 2 + 1]);
        for (int n = 0; n < 14 && decoded < sampleCount; ++n) {
            const std::size_t byteIdx = offset + static_cast<std::size_t>(n / 2);
            if (byteIdx >= srcBytes) break;
            const int raw = (n & 1) ? (src[byteIdx] & 0x0F) : ((src[byteIdx] >> 4) & 0x0F);
            const int nibble = raw >= 8 ? (raw - 16) : raw;
            int sample = ((nibble * scale) << 11) + 1024 + (c1 * yn1 + c2 * yn2);
            sample >>= 11;
            const auto clamped = static_cast<std::int16_t>(std::clamp(sample, -32768, 32767));
            yn2 = yn1;
            yn1 = clamped;
            out.push_back(clamped);
            ++decoded;
        }
        offset += 7;
    }
    return out;
}

bool decodeBfwavClip(const PLSR_BFWAV* bfwav, std::uint32_t dstRate, PcmClip& clipOut) {
    PLSR_BFWAVInfo info{};
    if (PLSR_RC_FAILED(plsrBFWAVReadInfo(bfwav, &info))) return false;
    if (!info.sampleCount || !info.sampleRate || !info.channelInfoTable.info.count) return false;
    // Cap decoded sample count to 1.5s to stay safe & lightweight.
    const std::uint32_t maxSamples = std::min<std::uint32_t>(info.sampleCount, info.sampleRate * 3 / 2);

    std::size_t dataSize = 0;
    switch (info.format) {
        case PLSR_BFWAVFormat_PCM_8:
            dataSize = maxSamples;
            break;
        case PLSR_BFWAVFormat_PCM_16:
            dataSize = static_cast<std::size_t>(maxSamples) * 2;
            break;
        case PLSR_BFWAVFormat_DSP_ADPCM: {
            const std::uint32_t fullFrames = maxSamples / 14;
            const std::uint32_t rem = maxSamples % 14;
            dataSize = static_cast<std::size_t>(fullFrames) * 8 + (rem ? (1 + (rem + 1) / 2) : 0);
            break;
        }
        default:
            return false;
    }
    if (!dataSize || dataSize > 512 * 1024) return false;

    const std::uint32_t chCount = std::min<std::uint32_t>(info.channelInfoTable.info.count, 2);
    std::vector<std::int16_t> channels[2];
    std::vector<std::uint8_t> raw(dataSize);
    for (std::uint32_t ch = 0; ch < chCount; ++ch) {
        PLSR_BFWAVChannelInfo chInfo{};
        if (PLSR_RC_FAILED(plsrBFWAVReadChannelInfo(bfwav, &info.channelInfoTable, ch, &chInfo))) return false;
        if (PLSR_RC_FAILED(plsrArchiveReadAt(&bfwav->ar, chInfo.dataOffset, raw.data(), dataSize))) return false;
        if (info.format == PLSR_BFWAVFormat_PCM_8) {
            channels[ch].resize(maxSamples);
            for (std::uint32_t i = 0; i < maxSamples; ++i)
                channels[ch][i] = static_cast<std::int16_t>(static_cast<std::int8_t>(raw[i]) << 8);
        } else if (info.format == PLSR_BFWAVFormat_PCM_16) {
            channels[ch].resize(maxSamples);
            std::memcpy(channels[ch].data(), raw.data(), static_cast<std::size_t>(maxSamples) * 2);
        } else {
            channels[ch] = decodeDspAdpcm(raw.data(), dataSize, maxSamples, chInfo.adpcmInfo);
        }
    }
    if (channels[0].empty()) return false;
    clipOut = resampleToStereo(channels[0], chCount > 1 ? channels[1] : std::vector<std::int16_t>{},
                               info.sampleRate, dstRate, 0.70f);
    return clipOut.valid();
}

bool loadQlaunchSoundByName(const PLSR_BFSAR* bfsar, const char* name, std::uint32_t dstRate, PcmClip& out) {
    if (!name || !*name) return false;
    PLSR_BFSARStringSearchInfo search{};
    if (PLSR_RC_FAILED(plsrBFSARStringSearch(bfsar, name, &search))) return false;
    if (search.itemId.type != PLSR_BFSARItemType_Sound) return false;

    PLSR_BFSARSoundInfo soundInfo{};
    if (PLSR_RC_FAILED(plsrBFSARSoundGet(bfsar, search.itemId.index, &soundInfo))) return false;
    if (soundInfo.type != PLSR_BFSARSoundType_Wave) return false;

    PLSR_BFSARFileInfo fileInfo{};
    if (PLSR_RC_FAILED(plsrBFSARFileScan(bfsar, soundInfo.fileIndex, &fileInfo))) return false;

    PLSR_BFWSD bfwsd{};
    PLSR_RC rc = PLSR_ResultType_Unsupported;
    if (fileInfo.type == PLSR_BFSARFileInfoType_Internal)
        rc = plsrBFWSDOpenInside(&bfsar->ar, fileInfo.internal.offset, &bfwsd);
    else if (fileInfo.type == PLSR_BFSARFileInfoType_External)
        rc = plsrBFWSDOpen(fileInfo.external.path, &bfwsd);
    if (PLSR_RC_FAILED(rc)) return false;

    bool ok = false;
    PLSR_BFWSDSoundDataInfo sdInfo{};
    PLSR_BFWSDNoteInfo noteInfo{};
    PLSR_BFWSDWaveId waveId{};
    if (PLSR_RC_SUCCEEDED(plsrBFWSDSoundDataGet(&bfwsd, soundInfo.wave.index, &sdInfo)) &&
        PLSR_RC_SUCCEEDED(plsrBFWSDSoundDataNoteGet(&bfwsd, &sdInfo.noteInfoTable, 0, &noteInfo)) &&
        PLSR_RC_SUCCEEDED(plsrBFWSDWaveIdListGetEntry(&bfwsd, noteInfo.waveIdIndex, &waveId)) &&
        waveId.archiveItemId.type == PLSR_BFSARItemType_WaveArchive) {
        PLSR_BFSARWaveArchiveInfo warInfo{};
        PLSR_BFWAR bfwar{};
        if (PLSR_RC_SUCCEEDED(plsrBFSARWaveArchiveGet(bfsar, waveId.archiveItemId.index, &warInfo)) &&
            PLSR_RC_SUCCEEDED(plsrBFSARWaveArchiveOpen(bfsar, &warInfo, &bfwar))) {
            PLSR_BFWARFileInfo wfInfo{};
            PLSR_BFWAV bfwav{};
            if (PLSR_RC_SUCCEEDED(plsrBFWARFileGet(&bfwar, waveId.index, &wfInfo)) &&
                PLSR_RC_SUCCEEDED(plsrBFWAVOpenInside(&bfwar.ar, wfInfo.offset, &bfwav))) {
                ok = decodeBfwavClip(&bfwav, dstRate, out);
                plsrBFWAVClose(&bfwav);
            }
            plsrBFWARClose(&bfwar);
        }
    }
    plsrBFWSDClose(&bfwsd);
    return ok;
}
#endif

} // namespace

struct UiSoundEngine::Impl {
    struct Voice {
        brls::Sound sound = brls::SOUND_NONE;
        double pos = 0.0;
        double step = 1.0;
        std::uint64_t seq = 0;
        bool active = false;
    };

    std::array<PcmClip, brls::_SOUND_MAX> clips{};
    std::array<Voice, kMaxVoices> voices{};
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic_bool enabled{true};
    bool stop = false;
    std::uint64_t nextSeq = 1;
    std::uint32_t sampleRate = 48000;
    bool ready = false;
    std::thread worker;

    Impl() {
#if defined(__SWITCH__)
        if (R_FAILED(audoutInitialize())) return;
        if (R_FAILED(audoutStartAudioOut())) {
            audoutExit();
            return;
        }
        const auto rate = audoutGetSampleRate();
        if (rate >= 8000 && rate <= 96000) sampleRate = rate;
        loadAllClips();
        ready = true;
        worker = std::thread([this] { run(); });
#endif
    }

    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
#if defined(__SWITCH__)
        if (ready) {
            audoutStopAudioOut();
            audoutExit();
        }
#endif
    }

    void loadAllClips() {
#if defined(__SWITCH__)
        // First attempt authentic Horizon OS qlaunch.bfsar (same 12 cues as Borealis/wiliwili).
        constexpr u64 kQlaunchPid = 0x0100000000001000ULL;
        u64 programId = 0;
        svcGetInfo(&programId, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
        bool mounted = false;
        const char* bfsarPath = nullptr;
        if (programId == kQlaunchPid) {
            bfsarPath = "romfs:/sound/qlaunch.bfsar";
        } else if (R_SUCCEEDED(romfsMountDataStorageFromProgram(kQlaunchPid, "qlaunch"))) {
            mounted = true;
            bfsarPath = "qlaunch:/sound/qlaunch.bfsar";
        }
        if (bfsarPath) {
            PLSR_BFSAR bfsar{};
            if (PLSR_RC_SUCCEEDED(plsrBFSAROpen(bfsarPath, &bfsar))) {
                for (int s = 1; s < brls::_SOUND_MAX; ++s) {
                    loadQlaunchSoundByName(&bfsar, kQlaunchNames[static_cast<std::size_t>(s)],
                                           sampleRate, clips[static_cast<std::size_t>(s)]);
                }
                plsrBFSARClose(&bfsar);
            }
            if (mounted) romfsUnmount("qlaunch");
        }
#endif
        // Fill any missing cues with crisp Switch-style procedural PCM so emulators
        // without dumped qlaunch firmware also get clean tactile audio feedback.
        for (int s = 1; s < brls::_SOUND_MAX; ++s) {
            if (!clips[static_cast<std::size_t>(s)].valid())
                clips[static_cast<std::size_t>(s)] = synthesizeFallback(static_cast<brls::Sound>(s), sampleRate);
        }
    }

    void trigger(brls::Sound sound, float pitch) {
        if (!ready || !enabled.load(std::memory_order_relaxed)) return;
        const int idx = static_cast<int>(sound);
        if (idx <= 0 || idx >= brls::_SOUND_MAX) return;
        if (!clips[static_cast<std::size_t>(idx)].valid()) return;
        const double clampedPitch = std::clamp<double>(pitch, 0.5, 2.0);
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stop) return;
            int slot = -1;
            std::uint64_t oldest = UINT64_MAX;
            for (int i = 0; i < kMaxVoices; ++i) {
                if (!voices[i].active) { slot = i; break; }
                if (voices[i].seq < oldest) { oldest = voices[i].seq; slot = i; }
            }
            if (slot >= 0) {
                voices[slot] = {sound, 0.0, clampedPitch, nextSeq++, true};
            }
        }
        cv.notify_one();
    }

    bool mixBlock(std::int16_t* dst) {
        std::array<double, kBufferFrames * kChannels> accum{};
        bool anyActive = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& v : voices) {
                if (!v.active) continue;
                const auto& clip = clips[static_cast<std::size_t>(v.sound)];
                const auto total = clip.frames();
                if (!total) { v.active = false; continue; }
                anyActive = true;
                for (std::size_t f = 0; f < kBufferFrames; ++f) {
                    const auto idx = static_cast<std::size_t>(v.pos);
                    if (idx >= total) {
                        v.active = false;
                        break;
                    }
                    const auto next = std::min(idx + 1, total - 1);
                    const double frac = v.pos - static_cast<double>(idx);
                    const double l = clip.samples[idx * 2] * (1.0 - frac) + clip.samples[next * 2] * frac;
                    const double r = clip.samples[idx * 2 + 1] * (1.0 - frac) + clip.samples[next * 2 + 1] * frac;
                    accum[f * 2] += l;
                    accum[f * 2 + 1] += r;
                    v.pos += v.step;
                }
            }
        }
        for (std::size_t i = 0; i < kBufferFrames * kChannels; ++i)
            dst[i] = clampSample(accum[i]);
        return anyActive;
    }

    void run() {
#if defined(__SWITCH__)
        constexpr int kNumBufs = 3;
        std::array<void*, kNumBufs> rawMem{};
        std::array<AudioOutBuffer, kNumBufs> bufs{};
        for (int i = 0; i < kNumBufs; ++i) {
            rawMem[i] = memalign(0x1000, kAlignedBufferSize);
            if (!rawMem[i]) {
                for (int j = 0; j < i; ++j) free(rawMem[j]);
                return;
            }
            std::memset(rawMem[i], 0, kAlignedBufferSize);
            bufs[i].next = nullptr;
            bufs[i].buffer = rawMem[i];
            bufs[i].buffer_size = kAlignedBufferSize;
            bufs[i].data_size = kBufferBytes;
            bufs[i].data_offset = 0;
        }

        int nextBuf = 0;
        int queued = 0;
        auto drainOne = [&](u64 timeoutNs) {
            AudioOutBuffer* released = nullptr;
            u32 count = 0;
            if (R_SUCCEEDED(audoutWaitPlayFinish(&released, &count, timeoutNs)) && count > 0)
                queued = std::max(0, queued - static_cast<int>(count));
        };

        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                auto hasActive = [&] {
                    for (const auto& v : voices) if (v.active) return true;
                    return false;
                };
                cv.wait(lock, [&] { return stop || hasActive(); });
                if (stop) break;
            }

            // Mix and submit low-latency 10 ms blocks while any voice is active,
            // plus 1 trailing silent block to guarantee zero click on hardware DAC.
            int silentTail = 1;
            for (;;) {
                if (stop) break;
                const bool active = mixBlock(static_cast<std::int16_t*>(rawMem[nextBuf]));
                if (!active) {
                    if (silentTail <= 0) break;
                    --silentTail;
                } else {
                    silentTail = 1;
                }

                // Keep at most 2 buffers in flight (~20 ms max latency).
                while (queued >= 2) {
                    drainOne(50'000'000ULL);
                    if (stop) break;
                }
                if (stop) break;
                if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&bufs[nextBuf]))) {
                    ++queued;
                    nextBuf = (nextBuf + 1) % kNumBufs;
                }
                // Reclaim any already completed buffers without blocking.
                AudioOutBuffer* released = nullptr;
                u32 count = 0;
                if (R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&released, &count)) && count > 0)
                    queued = std::max(0, queued - static_cast<int>(count));
            }

            while (queued > 0 && !stop) drainOne(100'000'000ULL);
        }

        while (queued > 0) drainOne(50'000'000ULL);
        for (int i = 0; i < kNumBufs; ++i) free(rawMem[i]);
#endif
    }
};

UiSoundEngine::UiSoundEngine() : impl_(std::make_unique<Impl>()) {}
UiSoundEngine::~UiSoundEngine() = default;
void UiSoundEngine::setEnabled(bool enabled) { impl_->enabled.store(enabled, std::memory_order_relaxed); }
bool UiSoundEngine::enabled() const { return impl_->enabled.load(std::memory_order_relaxed); }
void UiSoundEngine::play(brls::Sound sound, float pitch) { impl_->trigger(sound, pitch); }

UiAudioSnapshot UiAudioSnapshot::capture(const View& v) {
    UiAudioSnapshot s;
    s.screen = v.screen;
    s.modal = v.modal;
    s.browserFocus = v.browserFocus;
    s.depth = v.depth;
    s.cursor = v.cursor;
    s.recentArea = v.recentArea;
    s.recentVideoCursor = v.recentVideoCursor;
    s.recentOpenCursor = v.recentOpenCursor;
    s.pageNumber = v.page ? v.page->number : 0;
    s.working = v.working;
    s.cancelling = v.cancelling;
    s.controls = v.controls;
    s.fullscreen = v.fullscreen;
    s.scrubbing = v.scrubFraction.has_value();
    s.scrubBucket = v.scrubFraction ? static_cast<int>(std::floor(*v.scrubFraction * 40.0)) : -1;
    s.configFocus = v.configFocus;
    s.sortFocus = v.sortFocus;
    s.fileSort = v.fileSort;
    s.optionRow = v.optionRow;
    s.optionIndex = v.optionIndex;
    s.speedChoice = v.speedChoice;
    s.aspect = v.aspect;
    s.mirror = v.mirror;
    s.tryHardware = v.tryHardware;
    s.lowQualityDecode = v.tuning.lowQualityDecode;
    s.cacheChoice = v.tuning.cacheChoice;
#if defined(QDNX_WILI_SETTINGS)
    s.settingsTab = v.settingsTab;
    s.themeChoice = v.themeChoice;
    s.settingsRail = v.settingsRail;
    s.keepVideoControls = v.keepVideoControls;
#endif
    s.uiSound = v.uiSound;
#if defined(QDNX_WILI_OSD)
    s.wiliFocus = v.wili.focus;
    s.wiliFocusVisible = v.wili.focusVisible;
    s.wiliLocked = v.wili.locked;
    s.wiliRow = v.wili.row;
    s.wiliSettingsRow = v.wili.settingsRow;
    s.wiliVolume = v.wili.volume;
#endif
#if defined(QDNX_CLOUD_QUALITY_UI)
    s.cloudGrade = v.cloudSource.grade;
#endif
    if (v.playback) {
        s.hasPlayback = true;
        s.paused = v.playback->paused;
        s.playbackError = static_cast<bool>(v.playback->error);
        s.audioId = v.playback->audioId;
        s.subtitleId = v.playback->subtitleId;
    }
    if (v.preview && v.preview->kind == PreviewKind::Pdf) {
        s.pdfPage = v.preview->pdf.request.page;
        s.pdfZoom = v.pdfCamera.level;
    }
    s.textTop = v.textTop;
    return s;
}

void dispatchUiSound(UiSoundEngine& engine, const UiAudioSnapshot& b, const UiAudioSnapshot& a,
                     std::uint64_t down, std::uint64_t held, TouchAction touch, bool changed,
                     std::uint64_t nowMs, bool nameScrolled) {
    static std::uint64_t lastTickMs = 0;
    static std::uint32_t pitchRng = 0x5A17C0DEu;
    const auto touchPitch = [&]() -> float {
        pitchRng = pitchRng * 1664525u + 1013904223u;
        const float u = static_cast<float>((pitchRng >> 16) & 0xFFFFu) / 65535.f;
        return 0.95f + 0.10f * u; // Matches Borealis SOUND_TOUCH random pitch variation
    };

    // Always sync enable toggle first so enabling sound plays immediate confirmation.
    engine.setEnabled(a.uiSound);
    if (!engine.enabled()) return;

    if (nameScrolled) {
        engine.play(brls::SOUND_FOCUS_CHANGE);
        return;
    }

    const bool hasTouchCmd = touch.command != TouchCommand::None;
    const bool hasButton = down != 0;
    constexpr std::uint64_t kDirButtons =
        HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right |
        HidNpadButton_StickLUp | HidNpadButton_StickLDown | HidNpadButton_StickLLeft | HidNpadButton_StickLRight;
    const bool dirPressed = (down & kDirButtons) != 0;
    const bool dirHeld = (held & kDirButtons) != 0;

    // Newly surfaced playback error alert.
    if (!b.playbackError && a.playbackError) {
        engine.play(brls::SOUND_CLICK_ERROR);
        return;
    }

    // Only react to user-driven frames (buttons, held repeats, or touch commands).
    if (!hasButton && !hasTouchCmd && !dirHeld) return;

#if defined(QDNX_WILI_OSD)
    // 1. Player lock/unlock chime (Switch SeUnlockKeyZR).
    if (b.wiliLocked != a.wiliLocked) {
        engine.play(brls::SOUND_HONK);
        return;
    }
    // 2. Slider scrub tick & release (seek bar & volume slider).
    if (a.scrubbing && (!b.scrubbing || a.scrubBucket != b.scrubBucket)) {
        if (!b.scrubbing) {
            engine.play(brls::SOUND_FOCUS_CHANGE);
        } else if (nowMs >= lastTickMs + 42) {
            lastTickMs = nowMs;
            engine.play(brls::SOUND_SLIDER_TICK);
        }
        return;
    }
    if (b.scrubbing && !a.scrubbing) {
        const bool cancelled = (down & HidNpadButton_B) != 0;
        engine.play(cancelled ? brls::SOUND_BACK : brls::SOUND_SLIDER_RELEASE);
        return;
    }
    if (b.wiliVolume != a.wiliVolume) {
        if (nowMs >= lastTickMs + 42) {
            lastTickMs = nowMs;
            engine.play(brls::SOUND_SLIDER_TICK);
        }
        return;
    }
#endif

    // 3. Back / close / cancel / return navigation.
    const bool leftMedia = (b.screen == Screen::Video || b.screen == Screen::Preview) &&
                           (a.screen == Screen::Files || a.screen == Screen::Recent);
    const bool dirUp = b.screen == Screen::Files && a.screen == Screen::Files && a.depth < b.depth;
    const bool modalClosed = b.modal != Modal::None && a.modal == Modal::None &&
        a.screen == b.screen && !(!b.working && a.working);
    const bool returnedFromNestedDropdown =
#if defined(QDNX_WILI_OSD)
        wiliui::nested(b.modal) && a.modal == Modal::WiliSettings;
#else
        false;
#endif
    const bool exitCancelled = b.modal == Modal::ExitConfirm && a.modal != Modal::ExitConfirm;
    const bool startedCancelling = !b.cancelling && a.cancelling;
    if (leftMedia || dirUp || startedCancelling || returnedFromNestedDropdown || exitCancelled ||
        (modalClosed && ((down & (HidNpadButton_B | HidNpadButton_Minus)) || touch.command == TouchCommand::Back))) {
        engine.play(brls::SOUND_BACK);
        return;
    }

    // 4. Sidebar tab switching & sidebar focus (wiliwili AutoTabFrame cues).
    const auto isBrowserScreen = [](Screen sc) {
        return sc == Screen::Files || sc == Screen::Recent || sc == Screen::Profile;
    };
    const bool tabSwitched = isBrowserScreen(b.screen) && isBrowserScreen(a.screen) && b.screen != a.screen;
#if defined(QDNX_WILI_SETTINGS)
    const bool settingsTabSwitched = b.modal == Modal::PlayerConfig && a.modal == Modal::PlayerConfig &&
        b.settingsTab != a.settingsTab;
    const bool settingsRailEntered = b.modal == Modal::PlayerConfig && a.modal == Modal::PlayerConfig &&
        !b.settingsRail && a.settingsRail;
#else
    constexpr bool settingsTabSwitched = false;
    constexpr bool settingsRailEntered = false;
#endif
    if (tabSwitched || (settingsTabSwitched && (touch.command == TouchCommand::ConfigTab ||
        (down & (HidNpadButton_L | HidNpadButton_R))))) {
        engine.play(brls::SOUND_CLICK_SIDEBAR);
        return;
    }
    if (settingsTabSwitched || settingsRailEntered ||
        (b.screen == a.screen && a.modal == Modal::None && b.browserFocus != a.browserFocus &&
         a.browserFocus != BrowserFocus::Content)) {
        engine.play(brls::SOUND_FOCUS_SIDEBAR);
        return;
    }

    // 5. Value changes / confirmations / modal openings / folder enter / page turn / toggles.
    const bool modalOpened = b.modal != a.modal && a.modal != Modal::None;
    const bool dirDown = b.screen == Screen::Files && a.screen == Screen::Files && a.depth > b.depth;
    const bool pageChanged = b.screen == Screen::Files && a.screen == Screen::Files &&
        b.depth == a.depth && b.pageNumber && a.pageNumber && b.pageNumber != a.pageNumber;
    const bool settingToggled =
        b.speedChoice != a.speedChoice || b.aspect != a.aspect || b.mirror != a.mirror ||
        b.tryHardware != a.tryHardware || b.lowQualityDecode != a.lowQualityDecode ||
        b.cacheChoice != a.cacheChoice || b.uiSound != a.uiSound ||
#if defined(QDNX_WILI_SETTINGS)
        b.themeChoice != a.themeChoice || b.keepVideoControls != a.keepVideoControls ||
#endif
        b.fileSort != a.fileSort ||
#if defined(QDNX_CLOUD_QUALITY_UI)
        b.cloudGrade != a.cloudGrade ||
#endif
        (b.hasPlayback && a.hasPlayback && (b.paused != a.paused || b.audioId != a.audioId || b.subtitleId != a.subtitleId));
    const bool pdfActed = a.screen == Screen::Preview && (b.pdfPage != a.pdfPage || b.pdfZoom != a.pdfZoom);
    const bool startedTask = !b.working && a.working;
    const bool enteredScreen = b.screen != a.screen && (a.screen == Screen::Video || a.screen == Screen::Preview ||
        a.screen == Screen::Scan || a.screen == Screen::Files);
    if (modalOpened || dirDown || pageChanged || settingToggled || pdfActed || startedTask || enteredScreen ||
        (modalClosed && ((down & HidNpadButton_A) || hasTouchCmd))) {
        engine.play(brls::SOUND_CLICK);
        return;
    }

    // 6. Focus movement within content lists, settings rows, dropdowns, and player OSD.
    const bool cursorMoved = b.screen == Screen::Files && a.screen == Screen::Files &&
        b.depth == a.depth && b.pageNumber == a.pageNumber && b.cursor != a.cursor;
    const bool recentMoved = b.screen == Screen::Recent && a.screen == Screen::Recent &&
        (b.recentArea != a.recentArea || b.recentVideoCursor != a.recentVideoCursor ||
         b.recentOpenCursor != a.recentOpenCursor);
    const bool returnedToContent = b.screen == a.screen && b.browserFocus != BrowserFocus::Content &&
        a.browserFocus == BrowserFocus::Content;
    const bool configMoved = a.modal == Modal::PlayerConfig && b.modal == Modal::PlayerConfig &&
        (b.configFocus != a.configFocus
#if defined(QDNX_WILI_SETTINGS)
         || (b.settingsRail && !a.settingsRail)
#endif
        );
    const bool optionMoved = a.modal == Modal::VideoOptions && b.modal == Modal::VideoOptions &&
        (b.optionRow != a.optionRow || b.optionIndex != a.optionIndex);
#if defined(QDNX_WILI_OSD)
    const bool wiliFocusMoved = a.screen == Screen::Video && a.modal == Modal::None &&
        (b.wiliFocus != a.wiliFocus || (!b.wiliFocusVisible && a.wiliFocusVisible));
    const bool wiliRowMoved = a.screen == Screen::Video && a.modal == b.modal &&
        ((wiliui::dropdown(a.modal) && b.wiliRow != a.wiliRow) ||
         (a.modal == Modal::WiliSettings && b.wiliSettingsRow != a.wiliSettingsRow));
#else
    constexpr bool wiliFocusMoved = false;
    constexpr bool wiliRowMoved = false;
#endif
    const bool sortMoved = a.modal == Modal::Sort && b.modal == Modal::Sort && b.sortFocus != a.sortFocus;
    const bool textScrolled = a.screen == Screen::Preview && b.textTop != a.textTop;
    if (cursorMoved || recentMoved || returnedToContent || configMoved || optionMoved || sortMoved || wiliFocusMoved || wiliRowMoved || textScrolled) {
        engine.play(brls::SOUND_FOCUS_CHANGE);
        return;
    }

    // 7. Touch OSD toggle / generic screen tap (with Borealis pitch variation).
    if ((b.controls != a.controls || touch.command == TouchCommand::Controls) && (hasTouchCmd || hasButton)) {
        engine.play(brls::SOUND_TOUCH, touchPitch());
        return;
    }

    // 8. Video quick seek / fullscreen toggle via button.
    if (a.screen == Screen::Video && b.screen == Screen::Video && changed) {
        if (b.fullscreen != a.fullscreen) {
            engine.play(brls::SOUND_CLICK);
            return;
        }
        if (down & (HidNpadButton_Left | HidNpadButton_Right | HidNpadButton_StickLLeft |
                    HidNpadButton_StickLRight | HidNpadButton_L | HidNpadButton_R)) {
            engine.play(brls::SOUND_SLIDER_TICK);
            return;
        }
    }

    // 9. Boundary & disabled-click feedback on fresh button presses (matches Borealis).
    if (!changed && !a.working && a.screen != Screen::Video) {
        if (dirPressed && (a.screen == Screen::Files || a.screen == Screen::Recent ||
                           a.screen == Screen::Profile || a.modal != Modal::None)) {
            engine.play(brls::SOUND_FOCUS_ERROR);
            return;
        }
        if (down & HidNpadButton_A) {
            engine.play(brls::SOUND_CLICK_ERROR);
            return;
        }
    }
}

} // namespace qdnx
