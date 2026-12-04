#include "qdnx_playback.hpp"
#include "qdnx_font_probe.hpp"

#include <algorithm>
#include <utility>
#include <charconv>
#include <cmath>
#include <fstream>
#if defined(__SWITCH__)
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <switch.h>
#include <sys/stat.h>
#else
#include <filesystem>
#endif

#include "util.hpp"
#if defined(QDNX_HLS) && (defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL) || defined(QDNX_HOST_HLS_INTERPOSE))
#define QDNX_HLS_PLAYER 1
#include "qdnx_hls_io.hpp"
#endif

#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/stream_cb.h>
#include "qdnx_wili_video.hpp"
#if defined(QDNX_PIPELINE_DIAG)
#include "qdnx_codec_probe.hpp"
#endif
#if defined(QDNX_DEKO3D)
#include <borealis/core/application.hpp>
#include <borealis/platforms/switch/switch_video.hpp>
#include <mpv/render_dk3d.h>
#include "qdnx_layout.hpp"
#elif defined(QDNX_TRY_HW)
#define QDNX_GL_PLAYER 1
#if defined(QDNX_HEADLESS_GL)
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <GL/gl.h>
#else
#define GLFW_INCLUDE_NONE
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#endif
#include <mpv/render_gl.h>
#if defined(QDNX_WILI_OPENGL)
#if defined(QDNX_WILI_CORE)
#include "qdnx_wili_core.hpp"
#if defined(QDNX_NATIVE_NET)
#include "qdnx_native_io.hpp"
#endif
#else
#include "qdnx_wili_gl.hpp"
#endif
#if defined(QDNX_GL_FIX)
#include "qdnx_gl_worker.hpp"
#endif
#include "qdnx_layout.hpp"
#endif
#endif

namespace qdnx {
namespace {

constexpr char StreamUri[] = "qdnxmem://current";
constexpr std::uint64_t CacheDetailsReply = 60; // seek commands start at 101
#if defined(__SWITCH__) && defined(QDNX_WILI_EDITION)
constexpr char WiliConfigDirectory[] = "sdmc:/config/quarkdrivenx";
#endif

#if defined(__SWITCH__)
struct SwitchSubtitleFonts {
    std::string fontsDir;
    std::string defaultFamily;
    bool ready = false;
};

struct TtfMeta {
    std::string family;
    std::uint16_t numGlyphs = 0;
};

std::uint16_t be16(const unsigned char* p) {
    return static_cast<std::uint16_t>((static_cast<unsigned>(p[0]) << 8) | p[1]);
}

std::uint32_t be32(const unsigned char* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::string decodeUtf16Be(const unsigned char* p, std::size_t bytes) {
    std::string out;
    out.reserve(bytes);
    for (std::size_t i = 0; i + 1 < bytes; i += 2) {
        const std::uint32_t cp = be16(p + i);
        if (cp < 0x20 || (cp >= 0xD800 && cp <= 0xDFFF)) continue;
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::string parseNameTable(const unsigned char* table, std::size_t length) {
    if (!table || length < 6) return {};
    const std::size_t count = be16(table + 2);
    const std::size_t stringOff = be16(table + 4);
    if (stringOff > length || 6 + count * 12 > length) return {};
    std::string best;
    int bestRank = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned char* rec = table + 6 + i * 12;
        const std::uint16_t platform = be16(rec + 0);
        const std::uint16_t encoding = be16(rec + 2);
        const std::uint16_t lang = be16(rec + 4);
        const std::uint16_t nameId = be16(rec + 6);
        const std::size_t recLen = be16(rec + 8);
        const std::size_t recOff = be16(rec + 10);
        if (nameId != 1 && nameId != 16) continue;
        if (!recLen || recOff > length - stringOff || recLen > length - stringOff - recOff) continue;
        const unsigned char* raw = table + stringOff + recOff;
        std::string text;
        int rank = 0;
        if (platform == 3 && (encoding == 1 || encoding == 10)) {
            text = decodeUtf16Be(raw, recLen);
            if (nameId == 1) rank = lang == 0x0409 ? 50 : 40;
            else rank = lang == 0x0409 ? 25 : 20;
        } else if (platform == 1 && encoding == 0) {
            text.reserve(recLen);
            for (std::size_t j = 0; j < recLen; ++j)
                if (raw[j] >= 0x20 && raw[j] < 0x7F) text.push_back(static_cast<char>(raw[j]));
            rank = nameId == 1 ? 30 : 15;
        }
        if (!text.empty() && rank > bestRank) {
            best = std::move(text);
            bestRank = rank;
        }
    }
    return best;
}

TtfMeta inspectTtfMemory(const void* ptr, std::size_t size) {
    TtfMeta meta;
    if (!ptr || size < 16) return meta;
    const auto* bytes = static_cast<const unsigned char*>(ptr);
    std::size_t fontOff = 0;
    if (std::memcmp(bytes, "ttcf", 4) == 0) {
        if (size < 16 || be32(bytes + 8) == 0) return meta;
        fontOff = be32(bytes + 12);
    }
    if (fontOff > size || size - fontOff < 12) return meta;
    const std::size_t numTables = be16(bytes + fontOff + 4);
    if (!numTables || numTables > 128 || size - fontOff < 12 + numTables * 16) return meta;
    for (std::size_t i = 0; i < numTables; ++i) {
        const unsigned char* dir = bytes + fontOff + 12 + i * 16;
        const std::size_t off = be32(dir + 8);
        const std::size_t len = be32(dir + 12);
        if (off > size || len > size - off) continue;
        if (std::memcmp(dir, "name", 4) == 0 && meta.family.empty()) {
            meta.family = parseNameTable(bytes + off, len);
        } else if (std::memcmp(dir, "maxp", 4) == 0 && len >= 6) {
            meta.numGlyphs = be16(bytes + off + 4);
        }
    }
    return meta;
}

TtfMeta inspectTtfFile(const std::string& path) {
    TtfMeta meta;
    std::ifstream in(path, std::ios::binary);
    if (!in) return meta;
    unsigned char head[16]{};
    in.read(reinterpret_cast<char*>(head), sizeof(head));
    if (in.gcount() < 12) return meta;
    std::size_t fontOff = 0;
    if (std::memcmp(head, "ttcf", 4) == 0) {
        if (in.gcount() < 16 || be32(head + 8) == 0) return meta;
        fontOff = be32(head + 12);
    }
    in.seekg(static_cast<std::streamoff>(fontOff), std::ios::beg);
    unsigned char sfnt[12]{};
    in.read(reinterpret_cast<char*>(sfnt), sizeof(sfnt));
    if (in.gcount() != 12) return meta;
    const std::size_t numTables = be16(sfnt + 4);
    if (!numTables || numTables > 128) return meta;
    std::vector<unsigned char> tableDir(numTables * 16);
    in.read(reinterpret_cast<char*>(tableDir.data()), static_cast<std::streamsize>(tableDir.size()));
    if (static_cast<std::size_t>(in.gcount()) != tableDir.size()) return meta;
    for (std::size_t i = 0; i < numTables; ++i) {
        const unsigned char* dir = tableDir.data() + i * 16;
        const std::size_t off = be32(dir + 8);
        const std::size_t len = be32(dir + 12);
        if (std::memcmp(dir, "name", 4) == 0 && len >= 6 && len <= 256 * 1024 && meta.family.empty()) {
            std::vector<unsigned char> buf(len);
            in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(len));
            if (static_cast<std::size_t>(in.gcount()) == len)
                meta.family = parseNameTable(buf.data(), buf.size());
        } else if (std::memcmp(dir, "maxp", 4) == 0 && len >= 6) {
            unsigned char maxp[6]{};
            in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
            in.read(reinterpret_cast<char*>(maxp), sizeof(maxp));
            if (in.gcount() == 6) meta.numGlyphs = be16(maxp + 4);
        }
    }
    return meta;
}

bool ensureDirRecursive(const std::string& path) {
    if (path.empty()) return false;
    std::size_t start = path.find(":/");
    start = start == std::string::npos ? 0 : start + 2;
    for (std::size_t pos = start; pos <= path.size(); ++pos) {
        if (pos != path.size() && path[pos] != '/') continue;
        if (pos <= start) continue;
        const auto sub = path.substr(0, pos);
        if (mkdir(sub.c_str(), 0755) != 0 && errno != EEXIST) {
            struct stat st{};
            if (stat(sub.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        }
    }
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool writeFontIfNeeded(const std::string& path, const void* data, std::size_t size) {
    if (!data || size < 64) return false;
    struct stat st{};
    if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && static_cast<std::size_t>(st.st_size) == size)
        return true;
    const auto tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool wrote = std::fwrite(data, 1, size, f) == size && std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) {
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

bool hasFontExt(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(name.substr(dot));
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
    return ext == ".ttf" || ext == ".otf" || ext == ".ttc";
}

SwitchSubtitleFonts prepareSwitchSubtitleFonts(const std::string& configDir) {
    static std::mutex lock;
    static std::string cachedDir;
    static SwitchSubtitleFonts cached;
    std::lock_guard<std::mutex> guard(lock);
    const std::string fontsDir = configDir + "/fonts";
    if (cached.ready && cachedDir == fontsDir) return cached;

    SwitchSubtitleFonts result;
    result.fontsDir = fontsDir;
    if (!ensureDirRecursive(fontsDir)) return result;

    // Respect any custom user-placed font in sdmc:/config/quarkdrivenx/fonts/ first.
    std::string userFamily;
    if (DIR* dir = opendir(fontsDir.c_str())) {
        while (const dirent* ent = readdir(dir)) {
            const std::string_view name(ent->d_name);
            if (name.empty() || name[0] == '.' || name.substr(0, 5) == "qdnx_" || !hasFontExt(name)) continue;
            const auto meta = inspectTtfFile(fontsDir + "/" + std::string(name));
            if (!meta.family.empty()) {
                userFamily = meta.family;
                result.ready = true;
                break;
            }
        }
        closedir(dir);
    }

    auto copyFileIfNeeded = [](const char* srcPath, const std::string& dstPath) -> bool {
        struct stat srcSt{};
        if (stat(srcPath, &srcSt) != 0 || srcSt.st_size < 64) return false;
        struct stat dstSt{};
        if (stat(dstPath.c_str(), &dstSt) == 0 && dstSt.st_size == srcSt.st_size) return true;
        FILE* in = std::fopen(srcPath, "rb");
        if (!in) return false;
        const std::string tmp = dstPath + ".tmp";
        FILE* out = std::fopen(tmp.c_str(), "wb");
        if (!out) { std::fclose(in); return false; }
        std::vector<std::uint8_t> buf(65536);
        bool ok = true;
        while (const std::size_t n = std::fread(buf.data(), 1, buf.size(), in)) {
            if (std::fwrite(buf.data(), 1, n, out) != n) { ok = false; break; }
        }
        if (std::ferror(in)) ok = false;
        std::fclose(in);
        if (std::fclose(out) != 0) ok = false;
        if (!ok) { std::remove(tmp.c_str()); return false; }
        std::remove(dstPath.c_str());
        return std::rename(tmp.c_str(), dstPath.c_str()) == 0;
    };

    // Export Switch system shared fonts (Simplified Chinese + Standard) so libass
    // can render Chinese/English/Japanese subtitles without system fontconfig.
    struct SharedSpec { PlSharedFontType type; const char* file; };
    constexpr SharedSpec specs[]{
        {PlSharedFontType_ChineseSimplified, "qdnx_zh_hans.ttf"},
        {PlSharedFontType_Standard, "qdnx_standard.ttf"},
    };
    std::string richCjkFamily, fallbackFamily;
    for (const auto& spec : specs) {
        PlFontData font{};
        if (R_FAILED(plGetSharedFontByType(&font, spec.type)) || !font.address || font.size < 64) continue;
        const bool hasChinese = spec.type == PlSharedFontType_ChineseSimplified &&
            ttfHasChineseGlyphs(font.address, font.size);
        const auto dest = fontsDir + "/" + spec.file;
        if (!writeFontIfNeeded(dest, font.address, font.size)) continue;
        result.ready = true;
        const auto meta = inspectTtfMemory(font.address, font.size);
        if (!meta.family.empty()) {
            if (hasChinese && richCjkFamily.empty())
                richCjkFamily = meta.family;
            else if (fallbackFamily.empty())
                fallbackFamily = meta.family;
        }
    }

    // Strategy A fallback: when system shared Simplified Chinese glyphs are unavailable
    // (e.g., emulators without firmware), export bundled NotoSansSC.ttf from RomFS for subtitles.
    if (userFamily.empty() && richCjkFamily.empty()) {
        const auto bundledDest = fontsDir + "/qdnx_bundled_sc.ttf";
        if (copyFileIfNeeded(BundledChineseFontPath, bundledDest)) {
            result.ready = true;
            const auto meta = inspectTtfFile(bundledDest);
            if (!meta.family.empty()) richCjkFamily = meta.family;
        }
    }

    if (!userFamily.empty()) result.defaultFamily = std::move(userFamily);
    else if (!richCjkFamily.empty()) result.defaultFamily = std::move(richCjkFamily);
    else if (!fallbackFamily.empty()) result.defaultFamily = std::move(fallbackFamily);

    if (result.ready) {
        cachedDir = fontsDir;
        cached = result;
    }
    return result;
}
#endif

struct WiliCachePreferences {
    bool enabled, disk = false;
    std::optional<bool> shader;
};

WiliCachePreferences wiliCachePreferences(const std::string& directory, bool enabled) {
    // Keep demuxer cache in RAM by default (matching upstream wiliwili) to avoid
    // synchronous SD-card writes stalling playback under mpv's demux lock.
    // Users may still explicitly opt into cache-on-disk=yes via mpv.conf.
    WiliCachePreferences preferences{enabled, false, std::nullopt};
    if (directory.empty()) return preferences;
    // Honor native cache options from a local mpv.conf, not arbitrary includes,
    // scripts or network/decoder options. The application retains its media guardrails.
    std::ifstream file(directory + "/mpv.conf", std::ios::binary);
    if (!file) return preferences;
    char bytes[4097];
    file.read(bytes, sizeof(bytes));
    const auto length = file.gcount();
    if (file.bad() || length == static_cast<std::streamsize>(sizeof(bytes))) return preferences;
    std::string_view lines(bytes, static_cast<std::size_t>(length));
    const auto trimSpace = [](std::string_view s) {
        const auto first = s.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) return std::string_view{};
        return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
    };
    while (!lines.empty()) {
        const auto end = lines.find('\n');
        auto line = lines.substr(0, end);
        lines.remove_prefix(end == std::string_view::npos ? lines.size() : end + 1);
        line = trimSpace(line.substr(0, line.find('#')));
        if (line.empty()) continue;
        if (line.front() == '[') break; // Top-level entries only; do not activate profiles.
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        const auto key = trimSpace(line.substr(0, equals));
        const auto value = trimSpace(line.substr(equals + 1));
        if (key == "cache" && (value == "yes" || value == "no" || value == "auto")) {
            // Settings' 0 MiB always wins. For other presets the pseudo-URI is
            // remote even though mpv's auto detector cannot see HTTPS.
            preferences.enabled = enabled && value != "no";
        } else if (value == "yes" || value == "no") {
            if (key == "cache-on-disk") preferences.disk = value == "yes";
            if (key == "gpu-shader-cache") preferences.shader = value == "yes";
        }
    }
    return preferences;
}

enum Property : std::uint64_t {
    Time = 1, Duration, Pause, PausedForCache, Seeking, Seekable, Speed, SourceW, SourceH,
    CacheState, CacheSpeed, AvSync, DecoderDrops, OutputDrops, VideoCodec, AudioCodec, HardwareDecoder, Tracks, Metadata,
    AudioHz, AudioChannels, AudioBitrate, PixelFormat, EofReached, FileFormat, SourceFps
};

Problem playerProblem(int code) {
    if (code == MPV_ERROR_VO_INIT_FAILED || code == MPV_ERROR_AO_INIT_FAILED) return {Error::VideoOutput, 0, code};
    if (code == MPV_ERROR_UNKNOWN_FORMAT) return {Error::VideoFormat, 0, code};
    if (code == MPV_ERROR_NOTHING_TO_PLAY || code == MPV_ERROR_UNSUPPORTED)
        return {Error::VideoCodec, 0, code};
    return {Error::Player, 0, code};
}

std::string codecToken(const char* name) {
    if (!name) return {};
    std::size_t n = 0;
    for (; n < 32 && name[n]; ++n) {
        const char ch = name[n];
        const bool alpha = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        if (!alpha && !(ch >= '0' && ch <= '9') && ch != '_' && ch != '-' && ch != '.') return {};
    }
    return n < 32 ? std::string(name, n) : std::string{};
}

const mpv_node* field(const mpv_node& node, std::string_view name) {
    if (node.format != MPV_FORMAT_NODE_MAP || !node.u.list) return nullptr;
    const auto& list = *node.u.list;
    for (int i = 0; i < list.num; ++i)
        if (list.keys[i] && name == list.keys[i]) return &list.values[i];
    return nullptr;
}

std::optional<double> nodeTime(const mpv_node* node) {
    if (!node) return {};
    if (node->format == MPV_FORMAT_DOUBLE && std::isfinite(node->u.double_)) return node->u.double_;
    if (node->format == MPV_FORMAT_INT64) return static_cast<double>(node->u.int64);
    return {};
}

bool flag(const mpv_node* node) { return node && node->format == MPV_FORMAT_FLAG && node->u.flag; }

int trackDimension(const mpv_node* node) {
    return node && node->format == MPV_FORMAT_INT64 && node->u.int64 > 0 && node->u.int64 <= 32768 ?
        static_cast<int>(node->u.int64) : 0;
}

std::string metadataText(const mpv_node* node) {
    if (!node || node->format != MPV_FORMAT_STRING || !node->u.string) return {};
    std::string copy;
    const std::string_view value(node->u.string);
    for (std::size_t offset = 0; offset < value.size();) {
        const auto ch = cloud::utf8(value.substr(offset));
        if (offset + ch.length > 256) break;
        if (ch.value < 32 || (ch.value >= 127 && ch.value <= 159) || ch.value == 0x2028 || ch.value == 0x2029)
            copy += ' ';
        else if (ch.value == 0xfffd && ch.length == 1) copy += "�";
        else copy.append(value.substr(offset, ch.length));
        offset += ch.length;
    }
    return copy;
}

bool sameRanges(const BufferedRanges& a, const BufferedRanges& b) {
    if (a.count != b.count) return false;
    for (std::size_t i = 0; i < a.count; ++i)
        if (std::abs(a.items[i].start - b.items[i].start) > .075 ||
            std::abs(a.items[i].end - b.items[i].end) > .075) return false;
    return true;
}

}

struct Player::Impl {
    explicit Impl(Client& client, [[maybe_unused]] PlaybackLoadingLimits limits) : client(client)
#if defined(QDNX_HLS_PLAYER)
        , loadingWatchdog(limits)
#endif
    {}
    ~Impl() { close(); }

    Client& client;
    std::unique_ptr<RemoteStream> stream;
#if defined(QDNX_NATIVE_NET)
    std::unique_ptr<NativeMediaInput> nativeStream;
#endif
#if defined(QDNX_HLS_PLAYER)
    std::unique_ptr<HlsInput> hls;
    std::size_t manifestPosition = 0;
    PlaybackLoadingWatchdog loadingWatchdog;
    Tick nextLoadingPoll = 0;
#endif
#if defined(QDNX_HLS_FMP4)
    double fmp4Origin = 0., fmp4Duration = 0.;
#endif
    std::shared_ptr<PlaybackIo> io;
    mpv_handle* handle = nullptr;
    mpv_render_context* render = nullptr;
    std::atomic_bool invalidated{false}, cancelled{false}, opened{false};
    bool stopRequested = false;
    bool cacheQueryPending = false;
    Tick nextCacheQuery = 0;
    Tick nextSpeedPoll = 0;
    std::atomic<int> ioKind{0};
    std::atomic<long> ioHttp{0};
    PlaybackStatus status;
    PlaybackTrace trace;
    FrameCadence cadence;
#if defined(QDNX_PIPELINE_DIAG)
    PipelineMeter pipeline;
    std::atomic<Tick> wakeAt{0};
    bool probeOwner = false, probePicturePending = false;
#endif
    SeekQueue queue;
    struct InFlight {
        std::uint64_t id = 0, frameBefore = 0;
        SeekTarget target;
        Tick sent = 0;
        bool commandOk = false, seekEvent = false, restart = false;
    } inFlight;
    std::uint64_t commandId = 100, rendered = 0, shown = 0;
    Tick shownAt = 0;
    std::vector<std::uint32_t> storage;
    std::uint32_t* rgba = nullptr;
    VideoExtent target{VideoWidth, VideoHeight};
    VideoFrame frame;
    bool redraw = false, tracksKnown = false, videoTrack = false, audioTrack = false;
    int pixelLimit = SoftwarePixels, guardWidth = 0, guardHeight = 0;
#if defined(QDNX_WILI_SETTINGS) && defined(QDNX_TRY_HW)
    bool gpuFramePending = false, hardwareRequested = false;
#endif
#if defined(QDNX_DEKO3D)
    brls::SwitchVideoContext* deko = nullptr;
    DkFence readyFence{}, doneFence{};
#elif defined(QDNX_WILI_CORE)
    WiliCore upstreamCore;
    bool callbackChanged = false;
    std::uint64_t drawnPicture = 0;
    void upstreamPicture(const WiliCore::Picture& p) {
        if (status.ended || status.error || cancelled.load()) return;
        if (p.result < 0) { fail({Error::VideoOutput,0,p.result},PlaybackStage::Output,true); callbackChanged=true; return; }
        if (!p.visible) return;
        const auto now=clockUs();
        status.hasFrame=true;
        // Resizes and paused-frame redraws update the texture but must not
        // manufacture additional movie frames in the cadence counters.
        frame={nullptr,p.width,p.height,0,frame.serial+(p.fresh ? 1 : 0),p.texture};
        pipeline.renderTime(p.renderUs);
        if (p.wakeUs) pipeline.wakeDelay(p.wakeUs);
        if (p.fresh) {
            ++rendered; trace.data.render.add(p.renderUs);
            if (!trace.data.firstRenderedUs) trace.data.firstRenderedUs=trace.elapsed(now);
        }
        callbackChanged=true;
    }
    bool drawWiliGl(bool fullscreen, float scale) {
        if (!trace.data.gpuOutput || status.error || status.ended || cancelled.load()) return false;
        const auto box=fullscreen ? Box{0,0,FullVideoWidth,FullVideoHeight} : layout::VideoArea;
        if (!upstreamCore.draw(box.x,box.y,box.w,box.h,scale)) return false;
        drawnPicture=rendered; // sync callbacks can prepare a different frame after this swap.
        return true;
    }
#elif defined(QDNX_GL_PLAYER)
#if defined(QDNX_WILI_OPENGL)
    WiliGlSurface glSurface;
#if defined(QDNX_GL_FIX)
    GlMovieWorker movieWorker;
    std::uint64_t lastTexturePicture = 0;
#endif
#else
    GLuint fbo = 0, texture = 0;
    int texW = 0, texH = 0;
#endif

#if defined(QDNX_HEADLESS_GL)
    static void* glProc(void*, const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); }
    static bool hasGlContext() { return eglGetCurrentContext() != EGL_NO_CONTEXT; }
#else
    static void* glProc(void*, const char* name) { return reinterpret_cast<void*>(glfwGetProcAddress(name)); }
    static bool hasGlContext() { return glfwGetCurrentContext() != nullptr; }
#endif

#if defined(QDNX_WILI_OPENGL)
    bool setupTexture() { return glSurface.prepare(target.width, target.height); }
    int renderGpu(int blockForTarget) {
#if defined(QDNX_GL_FIX)
        return setupTexture() ? glSurface.render(render,blockForTarget,false) : MPV_ERROR_VO_INIT_FAILED;
#else
        (void)blockForTarget;
        return setupTexture() ? glSurface.render(render) : MPV_ERROR_VO_INIT_FAILED;
#endif
    }
    bool drawWiliGl(bool fullscreen, float scale) {
        if (!trace.data.gpuOutput || (!render
#if defined(QDNX_GL_FIX)
            && !movieWorker.active()
#endif
            ) || status.error || status.ended || cancelled.load() ||
            !std::isfinite(scale) || scale <= 0.f) return false;
        const auto box = fullscreen ? Box{0, 0, FullVideoWidth, FullVideoHeight} : layout::VideoArea;
        // Upstream scales the FBO to the visible rectangle, not the source's 4K dimensions.
        // Do not reallocate for UI refreshes; keep displaying the previous texture until resize is rendered.
        scale = std::min(scale, 1.5f);
        const VideoExtent extent{std::max(1, int(std::lround(box.w * scale))), std::max(1, int(std::lround(box.h * scale)))};
        if (extent.width != target.width || extent.height != target.height) {
            target = extent; redraw = true;
#if defined(QDNX_GL_FIX)
            if (movieWorker.active()) movieWorker.resize(target.width,target.height);
#endif
        }
#if defined(QDNX_GL_FIX)
        if (movieWorker.active()) {
            return status.hasFrame && glSurface.drawTexture(frame.texture,2.f * box.x / FullVideoWidth - 1.f,
                1.f - 2.f * box.bottom() / FullVideoHeight, 2.f * box.right() / FullVideoWidth - 1.f,
                1.f - 2.f * box.y / FullVideoHeight);
        }
#endif
        return status.hasFrame && glSurface.draw(2.f * box.x / FullVideoWidth - 1.f,
            1.f - 2.f * box.bottom() / FullVideoHeight, 2.f * box.right() / FullVideoWidth - 1.f,
            1.f - 2.f * box.y / FullVideoHeight);
    }
#else
    bool setupTexture() {
        if (texture && texW == target.width && texH == target.height) return true;
        GLint oldTex = 0, oldDraw = 0, oldRead = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTex);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
        if (!texture) glGenTextures(1, &texture);
        if (!fbo) glGenFramebuffers(1, &fbo);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, target.width, target.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        GLint actualW = 0, actualH = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actualW);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actualH);
        const bool ok = texture && fbo && actualW == target.width && actualH == target.height &&
                        glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        texW = ok ? actualW : 0;
        texH = ok ? actualH : 0;
        glBindTexture(GL_TEXTURE_2D, oldTex);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oldDraw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, oldRead);
        return ok;
    }

    void dropTexture() {
        if (fbo) glDeleteFramebuffers(1, &fbo);
        if (texture) glDeleteTextures(1, &texture);
        fbo = texture = 0;
    }

    int renderGpu(int blockForTarget) {
        if (!setupTexture()) return MPV_ERROR_VO_INIT_FAILED;
        GLint draw = 0, read = 0, viewport[4]{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_VIEWPORT, viewport);
        mpv_opengl_fbo buffer{static_cast<int>(fbo), target.width, target.height, GL_RGBA8};
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &buffer},
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &blockForTarget}, {}
        };
        const auto rc = mpv_render_context_render(render, params);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        return rc;
    }
#endif
#endif

    bool reference() const { return trace.data.mode == PlaybackMode::Reference; }

    void activity(Tick now) {
        const bool running = status.loaded && !status.paused && !status.ended && !status.eof && !status.error &&
            !status.seeking && !inFlight.id && !queue.pending() && !cancelled.load();
        trace.activity(now, running, status.buffering);
        // A real stall (including cache pause) must age the measured frame rate towards zero.
        cadence.active(running && status.hasFrame && !status.audioOnly, now);
#if defined(QDNX_PIPELINE_DIAG)
        pipeline.tick(now, probeOwner && running && status.hasFrame && !status.buffering,
                      trace.data.sourceFps.value_or(0.) * status.speed, trace.data.decoderDrops,
                      trace.data.outputDrops, readCodecProbe);
#endif
    }

    void updateTarget() {
        if (queue.pending()) status.seekTarget = queue.pending()->seconds;
        else if (inFlight.id) status.seekTarget = inFlight.target.seconds;
        else status.seekTarget.reset();
    }

    bool dispatch(SeekTarget goal, const char* flags, double value) {
        const auto time = std::to_string(value);
        const char* args[] = {"seek", time.c_str(), flags, nullptr};
        const auto id = ++commandId;
        if (mpv_command_async(handle, id, args) < 0) { updateTarget(); return false; }
        const auto now = clockUs();
        inFlight = {id, rendered, goal, now};
        ++trace.data.seekCommands;
        updateTarget();
        activity(now);
        return true;
    }

    bool finishSeek() {
        if (!inFlight.id || !inFlight.seekEvent || !inFlight.restart ||
            (!status.audioOnly && shown <= inFlight.frameBefore)) return false;
        const auto done = status.audioOnly ? clockUs() : shownAt;
        if (done < inFlight.target.requested) return false;
        trace.data.latestSeekUs = done - inFlight.target.requested;
        trace.data.lastSeekPosition = status.position;
        trace.data.lastSeekExact = inFlight.target.exact;
        if (!status.audioOnly) ++trace.data.seekFrames;
        inFlight = {};
        updateTarget();
        return true;
    }

    static void update(void* p) {
        auto* self = static_cast<Impl*>(p);
#if defined(QDNX_PIPELINE_DIAG)
        // The callback is not a decoder callback. Timestamp the first pending
        // request and let only the UI thread call mpv's GL functions.
        Tick empty = 0;
        self->wakeAt.compare_exchange_strong(empty, clockUs(), std::memory_order_relaxed);
#else
        self->invalidated.store(true);
#endif
    }
    bool consumeUpdate() {
#if defined(QDNX_PIPELINE_DIAG)
        const auto at = wakeAt.exchange(0, std::memory_order_relaxed);
        if (at) pipeline.wakeDelay(clockUs() - at);
        return at != 0;
#else
        return invalidated.exchange(false);
#endif
    }

    const char* streamUri() const {
#if defined(QDNX_HLS_PLAYER)
        if (hls) return hls->uri().c_str();
#if defined(QDNX_NATIVE_NET)
        if (nativeStream) return nativeStream->uri().c_str();
#endif
        if (status.wiliPolicy) return WiliInputUri;
#endif
        return StreamUri;
    }

    static int openStream(void* p, char* uri, mpv_stream_cb_info* callback) {
        auto& self = *static_cast<Impl*>(p);
        if (self.cancelled.load() || !uri || std::string_view(uri) != self.streamUri() || self.opened.exchange(true))
            return MPV_ERROR_LOADING_FAILED;
#if defined(QDNX_HLS_PLAYER)
        if (self.hls) self.manifestPosition = 0;
        else
#endif
            self.stream->seek(0);
        callback->cookie = p;
        callback->size_fn = streamSize;
        callback->seek_fn = streamSeek;
        callback->read_fn = streamRead;
        callback->close_fn = streamClose;
        callback->cancel_fn = streamCancel;
        return 0;
    }

    static std::int64_t streamSize(void* p) {
        const auto& self = *static_cast<Impl*>(p);
#if defined(QDNX_HLS_PLAYER)
        if (self.hls) return static_cast<std::int64_t>(self.hls->manifest().size());
#endif
        return self.stream->size();
    }

    static std::int64_t streamSeek(void* p, std::int64_t newPos) {
        auto& self = *static_cast<Impl*>(p);
        if (self.cancelled.load()) return MPV_ERROR_GENERIC;
#if defined(QDNX_HLS_PLAYER)
        if (self.hls) {
            if (newPos < 0 || static_cast<std::uint64_t>(newPos) > self.hls->manifest().size())
                return MPV_ERROR_GENERIC;
            self.manifestPosition = static_cast<std::size_t>(newPos);
            return newPos;
        }
#endif
        const auto result = self.stream->seek(newPos);
        return result < 0 ? static_cast<std::int64_t>(MPV_ERROR_GENERIC) : result;
    }

    static std::int64_t streamRead(void* p, char* dest, std::uint64_t count) {
        auto& self = *static_cast<Impl*>(p);
#if defined(QDNX_HLS_PLAYER)
        if (self.hls) {
            if (self.cancelled.load()) return MPV_ERROR_GENERIC;
            const auto& manifest = self.hls->manifest();
            const auto amount = std::min<std::uint64_t>(manifest.size() - self.manifestPosition, count);
            if (amount) std::copy_n(manifest.data() + self.manifestPosition, amount, dest);
            self.manifestPosition += static_cast<std::size_t>(amount);
            return static_cast<std::int64_t>(amount);
        }
#endif
        const auto result = self.stream->read(dest, count, self.cancelled);
        if (result < 0) {
            const auto error = self.stream->error();
            self.ioHttp.store(error.http);
            self.ioKind.store(static_cast<int>(error.kind));
            return MPV_ERROR_GENERIC;
        }
        return result;
    }

    static void streamClose(void* p) { static_cast<Impl*>(p)->opened.store(false); }
    static void streamCancel(void* p) { static_cast<Impl*>(p)->cancelled.store(true); }

    int initialize(const char* demuxer, [[maybe_unused]] bool gpu, bool hw, bool strict, PlaybackTuning tuning,
                   PlaybackStart initial) {
        pixelLimit = strict ? HardwarePixels : SoftwarePixels;
        handle = mpv_create();
        if (!handle) return MPV_ERROR_NOMEM;
        const auto set = [&](const char* key, const char* value) {
            return mpv_set_option_string(handle, key, value);
        };
        std::string wiliDirectory;
        if (status.wiliPolicy) {
            wiliDirectory = tuning.wiliConfigDir;
#if defined(__SWITCH__) && defined(QDNX_WILI_EDITION)
            if (wiliDirectory.empty()) wiliDirectory = WiliConfigDirectory;
#endif
        }
        const auto pixels = "max_pixels=" + std::to_string(pixelLimit);
        const bool audio = status.audioOnly;
        const auto forward = std::to_string(tuning.forwardMiB(trace.data.mode)) + "MiB";
#if defined(QDNX_WILI_SETTINGS)
        hardwareRequested = hw;
        const auto back = std::to_string(status.wiliPolicy ? tuning.backMiB(trace.data.mode) :
            tuning.cacheChoice ? tuning.forwardMiB(trace.data.mode) / 2 : tuning.backMiB()) + "MiB";
        // Set the built-in fast rendering profile before applying our stream and security policy.
#if defined(QDNX_WILI_CORE)
        if (!audio) {
            if (const auto rc=WiliCore::configureVideo(handle,hw,tuning.lowQualityDecode); rc<0) return rc;
        }
#else
        if (!audio && tuning.lowQualityDecode && status.wiliPolicy) {
            if (const int rc = wiliFastOutput(mpv_client_api_version(), set); rc < 0) return rc;
        } else if (gpu && tuning.lowQualityDecode) {
            mpv_set_option_string(handle, "profile", "fast");
        }
#endif
        // libmpv 0.36 on Switch supports this; older desktop builds have no
        // switchable shader disk cache. A missing option there is harmless.
        if (!status.wiliPolicy) {
            const int shaderCache = set("gpu-shader-cache", "no");
            if (shaderCache < 0 && shaderCache != MPV_ERROR_OPTION_NOT_FOUND) return shaderCache;
        }
#else
        const auto back = std::to_string(tuning.backMiB(trace.data.mode)) + "MiB";
#endif
        trace.data.cacheMiB = tuning.forwardMiB(trace.data.mode);
        trace.data.decoderMaxPixels = pixelLimit;
        trace.data.strictHardware = strict;
        trace.data.lowQualityDecode = !audio && tuning.lowQualityDecode;
        const struct { const char* name; const char* value; } options[] = {
            {"config", "no"}, {"terminal", "no"}, {"load-scripts", "no"}, {"osc", "no"},
            {"input-default-bindings", "no"}, {"resume-playback", "no"}, {"save-position-on-quit", "no"},
            {"access-references", "no"}, {"ytdl", "no"}, {"autoload-files", "no"}, {"ordered-chapters", "no"},
            {"sub-auto", "no"}, {"audio-file-auto", "no"}, {"sid", "no"}, {"osd-level", "0"},
            {"sub-visibility", "yes"}, {"embeddedfonts", "yes"},
            {"demuxer", "lavf"}, {"vo", audio ? "null" : "libmpv"},
            {"vid", audio ? "no" : "auto"}, {"audio-display", "no"},
#if defined(__SWITCH__)
            {"ao", "hos"},
#else
            {"ao", "null"}, // Deterministic desktop A/V tests without an audio device.
#endif
#if defined(QDNX_WILI_CORE)
            // Video codec, fast profile, presentation timing and GL flags come
            // directly from the pinned MPVCore Switch option block above.
#elif defined(QDNX_WILI_SETTINGS)
            {"hwdec", hw ? "auto" : "no"},
            {"vd-lavc-dr", "no"},
#if !defined(QDNX_DEKO3D)
            {"opengl-glfinish", gpu ? "yes" : "no"},
#endif
            {"video-timing-offset", status.wiliPolicy || gpu ? "0" : "0.050"},
            {"vd-lavc-threads", status.wiliPolicy || gpu ? "4" : "2"},
#else
            {"hwdec", hw ? "nvtegra-copy" : "no"}, {"vd-lavc-threads", "2"},
#endif
            {"hwdec-codecs", strict ? "h264,hevc,vp9" : "h264,hevc,vp9,vp8,mpeg2video,mpeg4,vc1,wmv3"},
            {"vd-lavc-software-fallback", strict ? "no" : "yes"},
#if !defined(QDNX_WILI_CORE)
            {"vd-lavc-fast", trace.data.lowQualityDecode ? "yes" : "no"},
            {"vd-lavc-skiploopfilter", trace.data.lowQualityDecode ? "all" : "default"},
#endif
            {"vd-lavc-o", pixels.c_str()}, {"idle", "yes"},
        };
        for (const auto& opt : options) {
            const auto rc = mpv_set_option_string(handle, opt.name, opt.value);
            if (rc < 0) return rc;
        }
#if defined(__SWITCH__)
        if (!audio) {
            const std::string subConfigDir = !wiliDirectory.empty() ? wiliDirectory :
#if defined(QDNX_WILI_EDITION)
                std::string(WiliConfigDirectory);
#else
                std::string("sdmc:/config/quarkdrivenx");
#endif
            const auto subFonts = prepareSwitchSubtitleFonts(subConfigDir);
            const auto setOptional = [&](const char* key, const char* value) {
                const auto rc = set(key, value);
                return rc < 0 && rc != MPV_ERROR_OPTION_NOT_FOUND ? rc : 0;
            };
            if (subFonts.ready) {
                if (const auto rc = setOptional("sub-fonts-dir", subFonts.fontsDir.c_str()); rc < 0) return rc;
                if (const auto rc = setOptional("osd-fonts-dir", subFonts.fontsDir.c_str()); rc < 0) return rc;
                if (const auto rc = setOptional("sub-font-provider", "none"); rc < 0) return rc;
                if (const auto rc = setOptional("osd-font-provider", "none"); rc < 0) return rc;
                if (!subFonts.defaultFamily.empty()) {
                    if (const auto rc = setOptional("sub-font", subFonts.defaultFamily.c_str()); rc < 0) return rc;
                    if (const auto rc = setOptional("osd-font", subFonts.defaultFamily.c_str()); rc < 0) return rc;
                }
            }
            if (const auto rc = setOptional("sub-border-size", "3"); rc < 0) return rc;
            if (const auto rc = setOptional("sub-shadow-offset", "1"); rc < 0) return rc;
            if (const auto rc = setOptional("sub-shadow-color", "0.0/0.0/0.0/0.35"); rc < 0) return rc;
        }
#endif
        if (demuxer) if (const auto rc = set("demuxer-lavf-format", demuxer); rc < 0) return rc;
        if (status.wiliPolicy) {
#if defined(QDNX_HLS_PLAYER) && !defined(QDNX_NATIVE_NET)
            // The unforced demuxer is the authorized original-file path. Unlike
            // wiliwili's native URL, each unbuffered read here is an HTTPS Range
            // round trip. Size libavformat's own AVIO reads, not the packet
            // cache. Do not enlarge probes, retain data or change HLS/audio.
            if (!audio && !demuxer) {
                if (const auto rc = set("demuxer-lavf-buffersize", "524288"); rc < 0) return rc;
            }
#endif
            // Match wiliwili's Switch memory presets and probe/seek settings.
            const auto cache = wiliCachePreferences(wiliDirectory, trace.data.cacheMiB > 0);
            if (!cache.enabled) trace.data.cacheMiB = 0;
            if (!wiliDirectory.empty()) {
                if (const auto rc = set("config-dir", wiliDirectory.c_str()); rc < 0) return rc;
                const auto cacheDirectory = wiliDirectory + "/cache";
#if defined(QDNX_WILI_SETTINGS)
                if (gpu) {
                    // As in wiliwili, let libmpv and the renderer decide whether to store compiled shaders.
                    const auto rc = set("gpu-shader-cache-dir", cacheDirectory.c_str());
                    if (rc < 0 && rc != MPV_ERROR_OPTION_NOT_FOUND) return rc;
                    if (cache.shader) {
                        const auto shaderRc = set("gpu-shader-cache", *cache.shader ? "yes" : "no");
                        if (shaderRc < 0 && shaderRc != MPV_ERROR_OPTION_NOT_FOUND) return shaderRc;
                    }
                }
#endif
                if (cache.enabled && cache.disk) {
                    const auto mediaDirectory = cacheDirectory + "/media";
#if !defined(__SWITCH__)
                    // Host libmpv 0.35 requires the directory to exist. The Switch
                    // build uses 0.36, which creates it in its own cache code.
                    std::error_code ignored;
                    std::filesystem::create_directories(mediaDirectory, ignored);
#endif
                    // libmpv 0.36 manages the temporary file, including normal cleanup.
                    if (const auto rc = set("cache-dir", mediaDirectory.c_str()); rc < 0) return rc;
                    if (const auto rc = set("cache-on-disk", "yes"); rc < 0) return rc;
                } else {
                    if (const auto rc = set("cache-on-disk", "no"); rc < 0) return rc;
                }
            } else {
                if (const auto rc = set("cache-on-disk", "no"); rc < 0) return rc;
            }
            const struct { const char* name; const char* value; } wili[] = {
                {"cache", cache.enabled ? "yes" : "no"}, {"keep-open", "yes"},
                {"hr-seek", "yes"}, {"audio-channels", "stereo"},
                {"demuxer-readahead-secs", "20"},
                {"demuxer-lavf-analyzeduration", "0.4"}, {"demuxer-lavf-probescore", "24"}
            };
            for (const auto& opt : wili) if (const auto rc = set(opt.name, opt.value); rc < 0) return rc;
            if (cache.enabled && trace.data.cacheMiB) {
                if (const auto rc = set("demuxer-max-bytes", forward.c_str()); rc < 0) return rc;
                if (const auto rc = set("demuxer-max-back-bytes", back.c_str()); rc < 0) return rc;
            }
        } else {
            const struct { const char* name; const char* value; } previous[] = {
                {"cache", "yes"}, {"cache-pause", "yes"}, {"cache-on-disk", "no"},
                {"cache-pause-initial", trace.data.mode == PlaybackMode::TrialGate ? "yes" : "no"},
                {"demuxer-max-bytes", forward.c_str()}, {"demuxer-max-back-bytes", back.c_str()},
                {"demuxer-readahead-secs", "3"}, {"cache-secs", reference() ? "3" : "6"},
                {"cache-pause-wait", (trace.data.mode == PlaybackMode::TrialResume1500 ||
                                      trace.data.mode == PlaybackMode::TrialGate) ? "1.5" : "1"},
            };
            for (const auto& opt : previous) if (const auto rc = set(opt.name, opt.value); rc < 0) return rc;
        }
        // Configure before loadfile so a paused switch cannot play (or emit
        // audio from) the start of the new source while an async seek is queued.
#if defined(QDNX_HLS_FMP4)
        if (fmp4Duration > 0.) {
            // MOV in the pinned FFmpeg does not recover reliably when HLS
            // resets the existing demuxer. A new manifest begins at the
            // selected segment; let mpv start there without a demuxer seek.
            if (const auto r = mpv_set_option_string(handle, "rebase-start-time", "yes"); r < 0) return r;
        } else
#endif
        if (initial.position > 0.) {
            const auto at = std::to_string(initial.position);
            const auto r = mpv_set_option_string(handle, "start", at.c_str());
            if (r < 0) return r;
        }
        if (initial.paused) {
            const auto r = mpv_set_option_string(handle, "pause", "yes");
            if (r < 0) return r;
        }
        if (initial.speed != 1.) {
            const auto speed = std::to_string(initial.speed);
            const auto r = mpv_set_option_string(handle, "speed", speed.c_str());
            if (r < 0) return r;
        }
        auto rc = mpv_initialize(handle);
        if (rc < 0) return rc;
        // Protocol registration may lock the core; do it before attaching an
        // advanced render context. No stream is opened until loadfile.
        rc = mpv_stream_cb_add_ro(handle, "qdnxmem", this, openStream);
#if defined(QDNX_WILI_CORE)
        if (rc < 0) return rc;
        return upstreamCore.attach(handle,!audio,[this]{ callbackChanged=drainEvents() || callbackChanged; },
            [this](const WiliCore::Picture& result){ upstreamPicture(result); });
#else
        if (rc < 0 || audio) return rc;
#if defined(QDNX_DEKO3D)
        if (gpu) {
            auto* platform = brls::Application::getPlatform();
            deko = platform ? dynamic_cast<brls::SwitchVideoContext*>(platform->getVideoContext()) : nullptr;
            if (!deko) return MPV_ERROR_VO_INIT_FAILED;
            mpv_deko3d_init_params loader{deko->getDeko3dDevice()};
            int advanced = 1;
            mpv_render_param args[]{
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_DEKO3D)},
                {MPV_RENDER_PARAM_DEKO3D_INIT_PARAMS, &loader}, {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced}, {}
            };
            rc = mpv_render_context_create(&render, handle, args);
            if (rc < 0) return rc;
        } else
#elif defined(QDNX_GL_PLAYER)
        if (gpu) {
#if defined(QDNX_GL_FIX)
            if (hasGlContext() && glSurface.prepareQuad() && movieWorker.start(handle,target.width,target.height)) {
                trace.data.threadedGl = true;
                return 0; // The worker registered and owns the advanced render context.
            }
#endif
            if (!hasGlContext() || !setupTexture()) return MPV_ERROR_VO_INIT_FAILED;
            mpv_opengl_init_params loader{};
            loader.get_proc_address = glProc;
#if defined(QDNX_WILI_SETTINGS)
            int advancedControl = 1;
#endif
            mpv_render_param args[]{
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &loader},
#if defined(QDNX_WILI_SETTINGS)
                {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advancedControl},
#endif
                {}
            };
            rc = mpv_render_context_create(&render, handle, args);
            if (rc < 0) return rc;
        } else
#endif
        {
            mpv_render_param args[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)}, {}};
            rc = mpv_render_context_create(&render, handle, args);
            if (rc < 0) return rc;
            storage.resize(static_cast<std::size_t>(FullVideoWidth) * FullVideoHeight + 16);
            const auto addr = reinterpret_cast<std::uintptr_t>(storage.data());
            rgba = storage.data() + ((64 - addr % 64) % 64) / sizeof(std::uint32_t);
        }
        mpv_render_context_set_update_callback(render, update, this);
        return 0;
#endif
    }

    Problem open(PreparedVideo source, VideoDecoder decoder, PlaybackTuning tuning, PlaybackStart initial = {}) {
        if (handle || stream) return {Error::Player};
        const auto* demuxer = videoDemuxer(source.container);
        if (!demuxer) return {Error::VideoFormat};
        if (!std::isfinite(initial.position) || initial.position < 0.) initial.position = 0.;
        if (std::find(PlaybackSpeeds.begin(), PlaybackSpeeds.end(), initial.speed) == PlaybackSpeeds.end())
            initial.speed = 1.;
#if defined(QDNX_HLS_PLAYER)
        std::size_t firstSegment = 0;
        if ((source.container == VideoContainer::Hls) != bool(source.hls)) return {Error::VideoFormat};
        if (source.hls) initial.position = std::min(initial.position,
            std::max(0., static_cast<double>(source.hls->durationUs) / 1'000'000. - .25));
#endif
        status.position = initial.position;
#if defined(QDNX_HLS_FMP4)
        fmp4Origin = fmp4Duration = 0.;
        if (source.hls && source.hls->fmp4()) {
            firstSegment = source.hls->atTime(initial.position);
            fmp4Origin = static_cast<double>(source.hls->timeBefore(firstSegment)) / 1'000'000.;
            fmp4Duration = static_cast<double>(source.hls->durationUs) / 1'000'000.;
            status.position = fmp4Origin;
            status.duration = fmp4Duration;
        }
#endif
        status.paused = initial.paused;
        status.speed = initial.speed;
        status.wiliPolicy = source.request.mode == PlaybackMode::Wiliwili;
#if defined(QDNX_HLS_PLAYER)
        // The scoped AVFormat hook admits only standalone formats for the
        // original; leave format detection to mpv/FFmpeg.
        if (status.wiliPolicy && !source.hls) demuxer = nullptr;
#endif
        io = source.request.io;
        trace.begin(source.request.mode, source.request.started ? source.request.started : clockUs());
        trace.data.formats.container = demuxer ? videoContainerName(source.container) : "";
        trace.data.audioOnly = status.audioOnly = source.audioOnly;
        trace.data.stage = PlaybackStage::Output;
        trace.data.gpuFallback = decoder == VideoDecoder::SafeSoftware;
#if defined(QDNX_WILI_CORE)
        // Both decoder choices use the same upstream GL output. Never silently
        // turn this edition into a classic RGB player after a context failure.
        if (decoder == VideoDecoder::ClassicOutput || decoder == VideoDecoder::SafeSoftware)
            decoder=VideoDecoder::Software;
        trace.data.gpuFallback=false;
        bool gpu=!status.audioOnly;
#elif defined(QDNX_WILI_SETTINGS)
        bool gpu = !status.audioOnly && decoder != VideoDecoder::SafeSoftware && decoder != VideoDecoder::ClassicOutput;
#elif defined(QDNX_TRY_HW)
        bool gpu = decoder != VideoDecoder::Software && decoder != VideoDecoder::SafeSoftware && !status.audioOnly;
#else
        bool gpu = false;
#endif
        const bool hw = gpu && decoder != VideoDecoder::Software;
#if defined(QDNX_PIPELINE_DIAG)
        trace.data.classicOutput = decoder == VideoDecoder::ClassicOutput;
        trace.data.requestedHardware = hw;
#endif
        const bool strict = hw && decoder == VideoDecoder::LargeHardware;
        auto rc = initialize(demuxer, gpu, hw, strict, tuning, initial);
#if !defined(QDNX_WILI_CORE)
        if (rc < 0 && gpu
#if defined(QDNX_COMBINED)
            && !strict
#endif
        ) {
            close();
            cancelled = false;
            trace.data.gpuFallback = true;
            gpu = false;
            rc = initialize(demuxer, false, false, false, tuning, initial);
        }
#endif
        if (rc < 0) {
            trace.data.failure = {Error::VideoOutput, 0, rc};
            close();
            return trace.data.failure;
        }
        trace.data.gpuOutput = gpu;
        trace.data.backend = status.audioOnly ? RenderBackend::AudioOnly : !gpu ? RenderBackend::Cpu :
#if defined(QDNX_DEKO3D)
            RenderBackend::Deko3D;
#else
            RenderBackend::OpenGL;
#endif
#if defined(QDNX_HLS_PLAYER)
        if (source.hls) hls = std::make_unique<HlsInput>(client, std::move(source.hls), io, cancelled,
                                                        status.wiliPolicy, firstSegment);
        else
#endif
#if defined(QDNX_NATIVE_NET)
        if (status.wiliPolicy)
            nativeStream = std::make_unique<NativeMediaInput>(client,std::move(source.file),io,cancelled);
        else
#endif
            stream = std::make_unique<RemoteStream>(client, std::move(source));
        trace.data.stage = PlaybackStage::Container;
        // Error events are inspected in memory only. Keep numeric dimensions for a
        // known FFmpeg guard; never retain or display raw player log strings.
        mpv_request_log_messages(handle, status.audioOnly ? "no" : "error");
        mpv_observe_property(handle, Time, "time-pos", MPV_FORMAT_DOUBLE);
        mpv_observe_property(handle, Duration, "duration", MPV_FORMAT_DOUBLE);
        mpv_observe_property(handle, Pause, "pause", MPV_FORMAT_FLAG);
        mpv_observe_property(handle, PausedForCache, "paused-for-cache", MPV_FORMAT_FLAG);
        mpv_observe_property(handle, Seeking, "seeking", MPV_FORMAT_FLAG);
        if (status.wiliPolicy) {
            mpv_observe_property(handle, EofReached, "eof-reached", MPV_FORMAT_FLAG);
            if (!status.audioOnly) mpv_observe_property(handle, SourceFps, "container-fps", MPV_FORMAT_DOUBLE);
            if (!demuxer) mpv_observe_property(handle, FileFormat, "file-format", MPV_FORMAT_STRING);
        }
        mpv_observe_property(handle, Seekable, "seekable", MPV_FORMAT_FLAG);
        mpv_observe_property(handle, Speed, "speed", MPV_FORMAT_DOUBLE);
        mpv_observe_property(handle, SourceW, "video-params/w", MPV_FORMAT_INT64);
        mpv_observe_property(handle, SourceH, "video-params/h", MPV_FORMAT_INT64);
        mpv_observe_property(handle, VideoCodec, "video-format", MPV_FORMAT_STRING);
        mpv_observe_property(handle, PixelFormat, "video-params/pixelformat", MPV_FORMAT_STRING);
        mpv_observe_property(handle, AudioCodec, "audio-codec-name", MPV_FORMAT_STRING);
        mpv_observe_property(handle, Tracks, "track-list", MPV_FORMAT_NODE);
        if (status.audioOnly) mpv_observe_property(handle, Metadata, "metadata", MPV_FORMAT_NODE);
        mpv_observe_property(handle, HardwareDecoder, "hwdec-current", MPV_FORMAT_STRING);
        mpv_observe_property(handle, AudioHz, "audio-params/samplerate", MPV_FORMAT_INT64);
        mpv_observe_property(handle, AudioChannels, "audio-params/channel-count", MPV_FORMAT_INT64);
        mpv_observe_property(handle, AudioBitrate, "audio-bitrate", MPV_FORMAT_DOUBLE);
        // Older builds may omit individual properties; keep missing values unknown.
        // MPVCore does not subscribe to the heavyweight cache-state map.
        // Our progress bar and diagnostic page request it asynchronously when visible.
        if (!status.wiliPolicy)
            mpv_observe_property(handle, CacheState, "demuxer-cache-state", MPV_FORMAT_NODE);
        mpv_observe_property(handle, CacheSpeed, "cache-speed", MPV_FORMAT_INT64);
        mpv_observe_property(handle, AvSync, "avsync", MPV_FORMAT_DOUBLE);
        mpv_observe_property(handle, DecoderDrops, "decoder-frame-drop-count", MPV_FORMAT_INT64);
        mpv_observe_property(handle, OutputDrops, "frame-drop-count", MPV_FORMAT_INT64);
#if defined(QDNX_DEKO3D)
        if (deko) setDekoArea(false);
#endif
#if defined(QDNX_PIPELINE_DIAG)
        if (!status.audioOnly) { beginCodecProbe(); probeOwner = true; }
#endif
#if defined(QDNX_WILI_CORE)
        rc=upstreamCore.loadAuthorized(streamUri());
#else
        const char* command[] = {"loadfile", streamUri(), "replace", nullptr};
        rc = mpv_command_async(handle, 1, command);
#endif
        if (rc < 0) { trace.data.failure = playerProblem(rc); close(); return trace.data.failure; }
#if defined(QDNX_HLS_PLAYER)
        loadingWatchdog.begin(clockUs());
#endif
        return {};
    }

#if !defined(QDNX_WILI_CORE)
    bool renderFrame() {
#if defined(QDNX_GL_FIX)
        if (movieWorker.active()) {
            if (status.ended || status.error || cancelled.load()) return false;
            GlMovieWorker::Frame next;
            const int got = movieWorker.poll(next);
            if (got < 0) { fail({Error::VideoOutput}, PlaybackStage::Output, true); return true; }
            if (!got) return false;
            frame = {nullptr,next.width,next.height,0,frame.serial+1,next.texture};
            status.hasFrame = true;
            pipeline.renderTime(next.renderUs);
            if (next.wakeUs) pipeline.wakeDelay(next.wakeUs);
            if (next.picture != lastTexturePicture) {
                lastTexturePicture = next.picture; probePicturePending = true; ++rendered;
                trace.data.render.add(next.renderUs);
                if (!trace.data.firstRenderedUs) trace.data.firstRenderedUs = trace.elapsed(clockUs());
            }
            return true;
        }
#endif
#if defined(QDNX_WILI_SETTINGS)
        bool newFrame;
        if (trace.data.gpuOutput) {
            // Advanced control also wakes us for renderer tasks before FILE_LOADED or
            // during stop. Drain those on the graphics thread and retain any pending frame.
            if (consumeUpdate()) gpuFramePending |= (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME) != 0;
            if (status.ended || status.error) return false;
#if !defined(QDNX_WILI_OPENGL)
            if (!status.loaded) return false;
#endif
#if defined(QDNX_DEKO3D)
            // Only the Borealis draw callback has an acquired swapchain image.
            return false;
#else
            newFrame = std::exchange(gpuFramePending, false);
#endif
        } else
        {
            if (!render || !status.loaded || status.ended || status.error) return false;
            newFrame = consumeUpdate() && (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME);
        }
#else
        if (!render || !status.loaded || trace.data.stage == PlaybackStage::Container) return false;
        const bool newFrame = consumeUpdate() &&
                              (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME);
#endif
        if (!newFrame && !(redraw && status.hasFrame)) return false;
        redraw = false;
        int size[] = {target.width, target.height};
        const int pixelStride = (target.width + 15) & ~15;
        std::size_t stride = pixelStride * sizeof(*rgba);
        int blockForTarget = 0;
        char format[] = "rgb0";
        mpv_render_param args[] = {
            {MPV_RENDER_PARAM_SW_SIZE, size}, {MPV_RENDER_PARAM_SW_FORMAT, format},
            {MPV_RENDER_PARAM_SW_STRIDE, &stride}, {MPV_RENDER_PARAM_SW_POINTER, rgba},
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &blockForTarget}, {},
        };
        const auto started = clockUs();
        int rc;
        bool fresh = newFrame;
#if defined(QDNX_WILI_OPENGL)
        bool visible = true;
        if (trace.data.gpuOutput) {
            mpv_render_frame_info info{};
            const bool known = newFrame &&
                mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) >= 0;
#if defined(QDNX_GL_FIX)
            // If shared EGL is unavailable, don't wait on the input thread for a
            // future PTS. Leave the update pending and return to HID until it is due.
            if (known && newMoviePicture(true,true,info) && info.target_time > mpv_get_time_us(handle)) {
                gpuFramePending = true;
                return false;
            }
#endif
            fresh = newMoviePicture(newFrame, known, info);
            visible = status.hasFrame || (newFrame && (known ? bool(info.flags & MPV_RENDER_FRAME_INFO_PRESENT) : status.loaded));
        }
#if defined(QDNX_PIPELINE_DIAG)
        bool observedNew = fresh;
        if (!trace.data.gpuOutput) {
            mpv_render_frame_info info{};
            observedNew = newMoviePicture(newFrame, newFrame &&
                mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) >= 0, info);
        }
#endif
#endif
#if defined(QDNX_GL_PLAYER)
        if (trace.data.gpuOutput) rc = renderGpu(blockForTarget);
        else
#endif
            rc = mpv_render_context_render(render, args);
        const auto now = clockUs();
        if (rc < 0) {
            fail({Error::VideoOutput, 0, rc}, PlaybackStage::Output, true);
        } else {
#if defined(QDNX_WILI_OPENGL)
            if (!visible) return false; // Still serviced mpv's advanced renderer work during load.
#if defined(QDNX_PIPELINE_DIAG)
            pipeline.renderTime(now - started);
            probePicturePending |= observedNew;
#endif
#endif
            status.hasFrame = true;
            frame = {rgba, target.width, target.height, pixelStride, frame.serial + 1};
#if defined(QDNX_WILI_OPENGL)
            if (trace.data.gpuOutput) frame.texture = glSurface.texture();
#elif defined(QDNX_GL_PLAYER)
            if (trace.data.gpuOutput) frame.texture = texture;
#endif
            if (fresh && (status.loaded
#if defined(QDNX_WILI_OPENGL)
                || trace.data.gpuOutput
#endif
                )) {
                ++rendered;
                trace.data.render.add(now - started);
                if (!trace.data.firstRenderedUs) trace.data.firstRenderedUs = trace.elapsed(now);
            }
        }
        return true;
    }
#endif

#if defined(QDNX_DEKO3D)
    void setDekoArea(bool fullscreen) {
        if (!deko || !handle) return;
        constexpr auto window = layout::VideoArea;
        double ratios[]{static_cast<double>(window.x) / FullVideoWidth,
                        static_cast<double>(FullVideoWidth - window.right()) / FullVideoWidth,
                        static_cast<double>(window.y) / FullVideoHeight,
                        static_cast<double>(FullVideoHeight - window.bottom()) / FullVideoHeight};
        if (fullscreen) std::fill(std::begin(ratios), std::end(ratios), 0.0);
        constexpr const char* props[]{"video-margin-ratio-left", "video-margin-ratio-right",
                                     "video-margin-ratio-top", "video-margin-ratio-bottom"};
        for (int i = 0; i < 4; ++i)
            mpv_set_property_async(handle, 0, props[i], MPV_FORMAT_DOUBLE, &ratios[i]);
    }

    bool drawDeko() {
        if (!deko || !render || (!status.wiliPolicy && !status.loaded) || status.ended || status.error ||
            cancelled.load()) return false;
        if (invalidated.exchange(false)) gpuFramePending |= (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME) != 0;
        if (!status.wiliPolicy && !gpuFramePending && !status.hasFrame) return false;
        const int width = static_cast<int>(brls::Application::windowWidth);
        const int height = static_cast<int>(brls::Application::windowHeight);
        if (width <= 0 || height <= 0) return false;
        auto* framebuffer = deko->getFramebuffer();
        if (!framebuffer) return false;
        mpv_render_frame_info next{};
        mpv_render_param info{MPV_RENDER_PARAM_NEXT_FRAME_INFO, &next};
        const bool nextKnown = gpuFramePending && mpv_render_context_get_info(render, info) >= 0;
        const bool fresh = newMoviePicture(gpuFramePending, nextKnown, next);
        // Borealis acquires/clears first; mpv owns a second queue. The fences
        // order the clear, the video render, then the NanoVG controls and present.
        mpv_deko3d_fbo fbo{framebuffer, &readyFence, &doneFence, width, height, DkImageFormat_RGBA8_Unorm};
        // Match MPVCore's Deko3D params: only the current FBO, no override of
        // target-time blocking. Other experimental targets keep their prior behavior.
        int block = 0;
        mpv_render_param params[]{{MPV_RENDER_PARAM_DEKO3D_FBO, &fbo},
                                 {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block}, {}};
        if (status.wiliPolicy) params[1] = {};
        deko->queueSignalFence(&readyFence);
        deko->queueFlush();
        const auto started = clockUs();
        const auto rc = mpv_render_context_render(render, params);
        if (rc < 0) {
            fail({Error::VideoOutput, 0, rc}, PlaybackStage::Output, true);
            return false;
        }
        deko->queueWaitFence(&doneFence);
        if (status.wiliPolicy) mpv_render_context_report_swap(render);
        if (gpuFramePending && !nextKnown && status.loaded)
            status.hasFrame = true;
        gpuFramePending = false;
        redraw = false;
        if (fresh) {
            const auto now = clockUs();
            status.hasFrame = true;
            ++rendered;
            trace.data.render.add(now - started);
            if (!trace.data.firstRenderedUs) trace.data.firstRenderedUs = trace.elapsed(now);
        }
        return true;
    }
#endif

    bool updateCache(const mpv_node* node) {
        BufferedRanges ranges;
        std::optional<double> seconds;
        std::optional<std::uint64_t> fileBytes;
        if (node) {
            seconds = nodeTime(field(*node, "cache-duration"));
            if (seconds && *seconds < 0.) seconds.reset();
            const auto* bytes = field(*node, "file-cache-bytes");
            if (bytes && bytes->format == MPV_FORMAT_INT64 && bytes->u.int64 >= 0)
                fileBytes = static_cast<std::uint64_t>(bytes->u.int64);
            const auto* arr = field(*node, "seekable-ranges");
            if (arr && arr->format == MPV_FORMAT_NODE_ARRAY && arr->u.list) {
                const auto& list = *arr->u.list;
                for (int i = 0; i < std::min(list.num, 256); ++i) {
                    const auto low = nodeTime(field(list.values[i], "start"));
                    const auto high = nodeTime(field(list.values[i], "end"));
                    if (low && high) {
#if defined(QDNX_HLS_FMP4)
                        ranges.add(*low + fmp4Origin, *high + fmp4Origin);
#else
                        ranges.add(*low, *high);
#endif
                    }
                }
            }
        }
        status.cacheSeconds = seconds;
        trace.data.cacheSeconds = seconds;
        const bool fileChanged = trace.data.fileCacheBytes != fileBytes;
        trace.data.fileCacheBytes = fileBytes;
        if (sameRanges(status.cached, ranges)) return fileChanged;
        status.cached = ranges;
        return true;
    }

    bool onProperty(const mpv_event& event) {
        const auto* p = static_cast<const mpv_event_property*>(event.data);
        if (event.reply_userdata == Tracks || event.reply_userdata == Metadata) {
            if (!p || p->format != MPV_FORMAT_NODE || !p->data) return false;
            const auto& node = *static_cast<const mpv_node*>(p->data);
            if (event.reply_userdata == Tracks) loadTracks(&node);
            else {
                status.title = metadataText(field(node, "title"));
                status.artist = metadataText(field(node, "artist"));
            }
            return true;
        }
        if (event.reply_userdata == VideoCodec || event.reply_userdata == AudioCodec ||
            event.reply_userdata == HardwareDecoder || event.reply_userdata == PixelFormat ||
            event.reply_userdata == FileFormat) {
            auto& f = trace.data.formats;
            auto& dst = event.reply_userdata == FileFormat ? f.container : event.reply_userdata == VideoCodec ? f.video :
                        event.reply_userdata == AudioCodec ? f.audio :
                        event.reply_userdata == PixelFormat ? f.pixel : f.hardware;
            auto value = p && p->format == MPV_FORMAT_STRING && p->data ?
                codecToken(*static_cast<char* const*>(p->data)) : std::string{};
#if defined(QDNX_PIPELINE_DIAG)
            // During playback an unavailable property is not evidence that the
            // previously selected hardware decoder is still active.
            if (event.reply_userdata == HardwareDecoder && value.empty() && !status.ended && !stopRequested) {
                dst.clear();
                return true;
            }
#endif
#if defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL)
            if (event.reply_userdata == HardwareDecoder && status.ended && value == "no" &&
                !dst.empty() && dst != "no") return false;
#endif
            // Keep the last known codec for diagnostics after stopping or a failed seek.
            if (value.empty() || value == dst) return false;
            dst = std::move(value);
            return true;
        }
        if (event.reply_userdata == CacheState)
            return updateCache(p && p->format == MPV_FORMAT_NODE ? static_cast<const mpv_node*>(p->data) : nullptr);
        if (event.reply_userdata == SourceFps) {
            if (p && p->format == MPV_FORMAT_DOUBLE && p->data) {
                const auto fps = *static_cast<const double*>(p->data);
                if (std::isfinite(fps) && fps > 0. && fps <= 1000.) trace.data.sourceFps = fps;
            }
            return false;
        }
        if (event.reply_userdata == AvSync) {
            trace.data.avSync.reset();
            if (p && p->format == MPV_FORMAT_DOUBLE && p->data) {
                const auto seconds = *static_cast<const double*>(p->data);
                if (std::isfinite(seconds)) trace.data.avSync = seconds;
            }
            return false;
        }
        if (event.reply_userdata == DecoderDrops || event.reply_userdata == OutputDrops) {
            auto& dst = event.reply_userdata == DecoderDrops ? trace.data.decoderDrops : trace.data.outputDrops;
            dst.reset();
            if (p && p->format == MPV_FORMAT_INT64 && p->data) {
                const auto count = *static_cast<const std::int64_t*>(p->data);
                if (count >= 0) dst = static_cast<std::uint64_t>(count);
            }
            return false;
        }
        if (!p || !p->data) return false;
        if (p->format == MPV_FORMAT_INT64 && (event.reply_userdata == AudioHz || event.reply_userdata == AudioChannels)) {
            const auto value = *static_cast<const std::int64_t*>(p->data);
            if (value <= 0 || value > (event.reply_userdata == AudioHz ? 768000 : 64)) return false;
            auto& dst = event.reply_userdata == AudioHz ? trace.data.audioHz : trace.data.channels;
            if (dst == value) return false;
            dst = static_cast<int>(value);
            return true;
        }
        if (p->format == MPV_FORMAT_DOUBLE) {
            auto value = *static_cast<const double*>(p->data);
            if (!std::isfinite(value) || value < 0) return false;
#if defined(QDNX_HLS_FMP4)
            if (fmp4Duration > 0.) {
                if (event.reply_userdata == Time) value = std::min(fmp4Duration, fmp4Origin + value);
                else if (event.reply_userdata == Duration) value = fmp4Duration;
            }
#endif
            if (event.reply_userdata == AudioBitrate) {
                if (value < 1000. || value > 500'000'000.) return false;
                const int kbps = static_cast<int>(std::lround(value / 1000.));
                if (std::abs(kbps - trace.data.audioKbps) <= 1) return false;
                trace.data.audioKbps = kbps;
                return true;
            }
            double* dst = event.reply_userdata == Time ? &status.position :
                          event.reply_userdata == Duration ? &status.duration :
                          event.reply_userdata == Speed ? &status.speed : nullptr;
            if (!dst || *dst == value) return false;
            *dst = value;
            return true;
        }
        if (p->format == MPV_FORMAT_INT64 && event.reply_userdata == CacheSpeed) {
            const auto value = std::max<std::int64_t>(0, *static_cast<const std::int64_t*>(p->data));
            if (status.cacheSpeedBytes == value) return false;
            status.cacheSpeedBytes = value;
            return !status.ready() || status.buffering || status.nativeLoading || status.seeking || status.seekTarget;
        }
        if (p->format == MPV_FORMAT_INT64 && (event.reply_userdata == SourceW || event.reply_userdata == SourceH)) {
            const auto value = *static_cast<const std::int64_t*>(p->data);
            if (value <= 0 || value > 16384) return false;
            auto& dst = event.reply_userdata == SourceW ? status.sourceWidth : status.sourceHeight;
            if (dst == value) return false;
            dst = static_cast<int>(value);
            (event.reply_userdata == SourceW ? trace.data.width : trace.data.height) = dst;
            return true;
        }
        if (p->format == MPV_FORMAT_FLAG) {
            const bool flag = *static_cast<const int*>(p->data) != 0;
            switch (event.reply_userdata) {
            case Pause:
                if (flag && !status.paused && status.loaded) ++trace.data.manualPauses;
                status.paused = flag;
                if (status.wiliPolicy && !flag && status.loaded) status.nativeLoading = false;
                break;
            case PausedForCache:
                status.buffering = flag;
                if (status.wiliPolicy) status.nativeLoading = flag;
                break;
            case Seeking:
                status.seeking = flag;
                if (status.wiliPolicy && flag) status.nativeLoading = true;
                break;
            case EofReached: status.eof = flag; break;
            case Seekable: status.seekable = flag
#if defined(QDNX_HLS_FMP4)
                || fmp4Duration > 0.
#endif
                ; break;
            default: return false;
            }
            return true;
        }
        return false;
    }

    void fail(Problem problem, PlaybackStage phase, bool stop = false) {
        if (status.error || !problem || cancelled.load()) return;
        status.error = trace.data.failure = problem;
        trace.data.stage = phase;
        if (stop && handle) {
            const char* args[] = {"stop", nullptr};
            if (mpv_command_async(handle, 3, args) < 0) status.ended = true;
        }
    }

    void stopAsync() {
        if (stopRequested) return;
        stopRequested = true;
        cancelled.store(true);
        activity(clockUs());
        queue.clear();
        inFlight = {};
        updateTarget();
        if (handle && !status.ended) {
            const char* args[] = {"stop", nullptr};
            if (mpv_command_async(handle, 2, args) < 0) status.ended = true;
        }
    }

    bool exceedsPixels() const {
        const auto& d = trace.data;
        return d.width > 0 && d.height > 0 && static_cast<long long>(d.width) * d.height > pixelLimit;
    }

    void readPixelLimit(const mpv_event_log_message* event) {
        if (!event || !event->text || !event->prefix || status.audioOnly || status.hasFrame) return;
        const std::string_view plugin(event->prefix);
        if (plugin != "ffmpeg" && plugin.substr(0, 7) != "ffmpeg/") return;
        constexpr std::string_view start = "Picture size ", limit = " exceeds specified max pixel count ";
        std::string_view line(event->text);
        const auto pos = line.find(start);
        if (pos == line.npos) return;
        line.remove_prefix(pos + start.size());
        const auto readInt = [&](int& out) {
            const auto result = std::from_chars(line.data(), line.data() + line.size(), out);
            if (result.ec != std::errc{}) return false;
            line.remove_prefix(static_cast<std::size_t>(result.ptr - line.data()));
            return true;
        };
        int w = 0, h = 0, bound = 0;
        if (!readInt(w) || line.empty() || line.front() != 'x') return;
        line.remove_prefix(1);
        if (!readInt(h) || line.substr(0, limit.size()) != limit) return;
        line.remove_prefix(limit.size());
        if (!readInt(bound) || bound != pixelLimit || w < 1 || h < 1 || w > 32768 || h > 32768 ||
            static_cast<long long>(w) * h <= bound) return;
        guardWidth = w;
        guardHeight = h;
    }

    void loadTracks(const mpv_node* value) {
        if (!value || value->format != MPV_FORMAT_NODE_ARRAY || !value->u.list || value->u.list->num <= 0) return;
        const auto& list = *value->u.list;
        tracksKnown = true;
        videoTrack = audioTrack = false;
        status.audioId = status.subtitleId = 0;
        status.audioCount = status.subtitleCount = 0;
        for (int i = 0; i < list.num && i < 256; ++i) {
            const auto& track = list.values[i];
            const auto* tag = field(track, "type");
            if (!tag || tag->format != MPV_FORMAT_STRING || !tag->u.string) continue;
            const std::string_view type(tag->u.string);
            const auto* codec = field(track, "codec");
            if ((type == "audio" || type == "sub") && !flag(field(track, "external"))) {
                const auto* id = field(track, "id");
                if (id && id->format == MPV_FORMAT_INT64 && id->u.int64 > 0 && id->u.int64 <= 65535) {
                    const bool sub = type == "sub";
                    auto& entries = sub ? status.subtitleTracks : status.audioTracks;
                    auto& count = sub ? status.subtitleCount : status.audioCount;
                    auto& current = sub ? status.subtitleId : status.audioId;
                    const auto* language = field(track, "lang");
                    const auto token = language && language->format == MPV_FORMAT_STRING ? codecToken(language->u.string) : std::string{};
                    auto title = metadataText(field(track, "title"));
                    if (count < entries.size()) entries[count++] = {static_cast<int>(id->u.int64), token, std::move(title)};
                    if (flag(field(track, "selected"))) current = static_cast<int>(id->u.int64);
                }
            }
            if (type == "audio") {
                if (!audioTrack || flag(field(track, "selected"))) {
                    if (trace.data.formats.audio.empty() && codec && codec->format == MPV_FORMAT_STRING)
                        trace.data.formats.audio = codecToken(codec->u.string);
                }
                audioTrack = true;
            } else if (type == "video" && !flag(field(track, "albumart"))) {
                if (!videoTrack || flag(field(track, "selected"))) {
                    if (trace.data.formats.video.empty() && codec && codec->format == MPV_FORMAT_STRING)
                        trace.data.formats.video = codecToken(codec->u.string);
                    if (const int w = trackDimension(field(track, "demux-w")); w)
                        trace.data.width = w;
                    if (const int h = trackDimension(field(track, "demux-h")); h)
                        trace.data.height = h;
                }
                videoTrack = true;
            }
        }
    }

    bool drainEvents() {
        bool changed = false;
#if defined(QDNX_WILI_CORE)
        for (;;) { // MPVCore::eventMainLoop: one consumer, drain to MPV_EVENT_NONE on wake.
#else
        for (unsigned n = 0; n < 64; ++n) {
#endif
            const auto* event = mpv_wait_event(handle, 0.);
            if (!event || event->event_id == MPV_EVENT_NONE) break;
            switch (event->event_id) {
            case MPV_EVENT_START_FILE:
                if (status.wiliPolicy) { status.nativeLoading = true; status.eof = false; changed = true; }
                break;
            case MPV_EVENT_LOG_MESSAGE:
                readPixelLimit(static_cast<const mpv_event_log_message*>(event->data));
                break;
            case MPV_EVENT_FILE_LOADED:
                status.loaded = true;
                trace.data.loadedUs = trace.elapsed(clockUs());
                trace.data.stage = PlaybackStage::Decode;
                changed = true;
                break;
            case MPV_EVENT_SEEK:
                if (inFlight.id) {
                    inFlight.seekEvent = true;
                    inFlight.frameBefore = rendered;
                }
                changed = true;
                break;
            case MPV_EVENT_PLAYBACK_RESTART:
                if (status.wiliPolicy) status.nativeLoading = false;
                if (inFlight.id && inFlight.seekEvent) inFlight.restart = true;
                if (status.audioOnly && status.loaded && !status.audioReady) {
                    status.audioReady = true;
                    trace.data.stage = PlaybackStage::Playing;
                    trace.data.firstFrameUs = trace.elapsed(clockUs());
                }
                changed = true;
                break;
            case MPV_EVENT_PROPERTY_CHANGE:
                changed = onProperty(*event) || changed;
                break;
            case MPV_EVENT_GET_PROPERTY_REPLY:
                if (event->reply_userdata == CacheDetailsReply) {
                    cacheQueryPending = false;
                    const auto* p = static_cast<const mpv_event_property*>(event->data);
                    if (event->error >= 0 && p && p->format == MPV_FORMAT_NODE && p->data)
                        changed = updateCache(static_cast<const mpv_node*>(p->data)) || changed;
                }
                break;
            case MPV_EVENT_QUEUE_OVERFLOW:
                cacheQueryPending = false;
                break;
            case MPV_EVENT_END_FILE: {
                const auto* end = static_cast<const mpv_event_end_file*>(event->data);
                status.ended = true;
                status.nativeLoading = false;
                status.buffering = status.seeking = false;
                queue.clear();
                inFlight = {};
                updateTarget();
                const auto kind = static_cast<Error>(ioKind.load());
#if defined(QDNX_HLS_PLAYER)
                if (!status.error && hls) fail(hls->error(), PlaybackStage::Read);
#endif
#if defined(QDNX_NATIVE_NET)
                if (!status.error && nativeStream && !cancelled.load()) {
                    if (auto err=nativeStream->error(); err && err.kind!=Error::Cancelled) fail(err,PlaybackStage::Read);
                }
#endif
                if (!status.error && kind != Error::None && kind != Error::Cancelled)
                    fail({kind, ioHttp.load()}, PlaybackStage::Read);
                else if (end && end->reason != MPV_END_FILE_REASON_STOP && !cancelled.load()) {
                    const auto error = end->reason == MPV_END_FILE_REASON_ERROR ? playerProblem(end->error) : Problem{};
                    if (error.kind == Error::VideoFormat)
                        fail(error, PlaybackStage::Container);
                    else if (!status.audioOnly && !status.hasFrame && (exceedsPixels() || guardWidth)) {
                        if (!exceedsPixels()) {
                            trace.data.width = guardWidth;
                            trace.data.height = guardHeight;
                        }
                        fail({Error::VideoPixels, 0, end->error}, PlaybackStage::Decode);
                    }
                    else if (error.kind == Error::VideoOutput)
                        fail(error, PlaybackStage::Output);
                    else if (!status.ready() && (status.loaded || tracksKnown))
                        fail({!status.audioOnly && tracksKnown && !videoTrack ? Error::NoVideoTrack : Error::VideoCodec,
                              0, end->error}, PlaybackStage::Decode);
                    else if (error)
                        fail(error, error.kind == Error::VideoCodec ? PlaybackStage::Decode : trace.data.stage);
                }
                changed = true;
                break;
            }
            case MPV_EVENT_COMMAND_REPLY:
                if (event->reply_userdata == 2 && cancelled.load()) {
                    status.ended = true;
                    changed = true;
                } else if (event->reply_userdata == 1 && event->error < 0) {
                    fail(playerProblem(event->error), PlaybackStage::Container);
                    changed = true;
                } else if (inFlight.id && event->reply_userdata == inFlight.id) {
                    if (event->error < 0) { inFlight = {}; updateTarget(); changed = true; }
                    else inFlight.commandOk = true;
                }
                break;
            case MPV_EVENT_SHUTDOWN:
                if (!cancelled.load()) fail({Error::Player}, trace.data.stage);
                status.ended = true;
                changed = true;
                break;
            default: break;
            }
        }
        return changed;
    }

    bool pump(bool showCacheDetails) {
        if (!handle) return false;
        bool changed=false;
#if defined(QDNX_HLS_PLAYER)
        if (hls && !status.error && !cancelled.load()) {
            if (const auto error=hls->error()) {
                fail(error, PlaybackStage::Read, !status.ended); changed=true;
            }
        }
#endif
#if defined(QDNX_WILI_CORE)
        changed=std::exchange(callbackChanged,false) || changed;
#else
        changed=drainEvents() || changed;
#endif
        if (guardWidth && !status.hasFrame && (status.error.kind == Error::VideoCodec || status.error.kind == Error::Player)) {
            trace.data.width = guardWidth;
            trace.data.height = guardHeight;
            status.error = trace.data.failure = {Error::VideoPixels, 0, status.error.service};
            trace.data.stage = PlaybackStage::Decode;
            changed = true;
        }
        if (status.loaded && tracksKnown && !status.ready() && !status.error && !status.ended && !cancelled.load()) {
            if (!status.audioOnly && exceedsPixels()) {
                fail({Error::VideoPixels}, PlaybackStage::Decode, true);
                changed = true;
            } else if ((!status.audioOnly && !videoTrack) || (status.audioOnly && !audioTrack)) {
                fail({status.audioOnly ? Error::VideoCodec : Error::NoVideoTrack}, PlaybackStage::Decode, true);
                changed = true;
            }
        }
        changed = finishSeek() || changed;
        const auto now = clockUs();
        // A no-op seek or one with no fresh picture must not prevent future input.
        // Unlike a real completed seek, it contributes no frame latency result.
        if (inFlight.id && !status.seeking &&
            ((inFlight.commandOk && now - inFlight.sent >= 850'000 && (!inFlight.seekEvent || inFlight.restart)) ||
             now - inFlight.sent >= 4'000'000)) {
            inFlight = {};
            updateTarget();
            changed = true;
        }
        if (!status.wiliPolicy && !inFlight.id && !status.ended && !status.error && !cancelled.load()) {
            if (const auto goal = queue.take(now, status.position, status.cached)) {
                dispatch(*goal, goal->exact ? "absolute+exact" : "absolute+keyframes", goal->seconds);
                changed = true;
            }
        }
        activity(now);
        if (!status.ended && !status.error && !cancelled.load() && now >= nextSpeedPoll) {
            nextSpeedPoll = now + 150'000;
            std::uint64_t rate = status.cacheSpeedBytes > 0 ? static_cast<std::uint64_t>(status.cacheSpeedBytes) : 0;
            if (io) {
                if (const auto mbps = io->snapshot(now).liveMBps; mbps && *mbps > 0.) {
                    const auto ioRate = static_cast<std::uint64_t>(std::llround(*mbps * 1048576.));
                    if (ioRate > rate) rate = ioRate;
                }
            }
            if (status.liveSpeedBytes != rate) {
                status.liveSpeedBytes = rate;
                if (!status.ready() || status.buffering || status.nativeLoading || status.seeking || status.seekTarget)
                    changed = true;
            }
        }
        if (status.wiliPolicy && showCacheDetails && !cacheQueryPending && status.loaded && !status.ended &&
            !status.error && !cancelled.load() && now >= nextCacheQuery) {
            nextCacheQuery = now + 500'000;
            cacheQueryPending = mpv_get_property_async(handle, CacheDetailsReply, "demuxer-cache-state",
                                                        MPV_FORMAT_NODE) >= 0;
        }
#if defined(QDNX_WILI_CORE)
        // No render polling here. Borealis drains MPVCore's sync tasks after swap.
#elif defined(QDNX_WILI_SETTINGS)
        changed = renderFrame() || changed;
#else
        if (!status.ended && !status.error) changed = renderFrame() || changed;
#endif
#if defined(QDNX_HLS_PLAYER)
        if (!status.wiliPolicy && !status.ended && !status.error && !cancelled.load() && now >= nextLoadingPoll) {
            nextLoadingPoll = now + 125'000;
            const bool reading = io && io->snapshot(now).reading;
            const auto stall = loadingWatchdog.sample(now, {status.loaded, status.ready(), trace.data.gpuOutput,
                reading, status.buffering, status.seeking || status.seekTarget.has_value(), status.paused, status.position});
            if (stall.problem) {
                // Keep precise native I/O errors if one preceded the watchdog.
                const auto kind = static_cast<Error>(ioKind.load());
                if (kind != Error::None && kind != Error::Cancelled) fail({kind, ioHttp.load()}, PlaybackStage::Read);
                else fail(stall.problem, stall.stage);
                stopAsync(); // Cancels the cURL read, not just mpv's UI state.
                changed = true;
            }
        }
#endif
        return changed;
    }

    void presented(Tick at, Tick compose, Tick present) {
#if defined(QDNX_WILI_CORE)
#if defined(QDNX_WINDOW_SWAP)
        upstreamCore.windowSwapped();
#endif
        const auto onScreen=drawnPicture;
        pipeline.present(at,onScreen!=shown,compose,present);
#else
        const auto onScreen=rendered;
#if defined(QDNX_PIPELINE_DIAG)
        pipeline.present(at, std::exchange(probePicturePending, false), compose, present);
#endif
#endif
#if defined(QDNX_COMBINED) && !defined(QDNX_WILI_OPENGL)
        if (render && trace.data.gpuOutput && status.hasFrame
#if defined(QDNX_DEKO3D)
            && !status.wiliPolicy
#endif
            ) mpv_render_context_report_swap(render);
#endif
        if (!onScreen || onScreen == shown) return;
        shown = onScreen;
        shownAt = at;
        cadence.shown(at);
        trace.data.compose.add(compose);
        trace.data.present.add(present);
        if (!trace.data.firstFrameUs) trace.data.firstFrameUs = trace.elapsed(at);
        if (!status.error) trace.data.stage = PlaybackStage::Playing;
        finishSeek();
        activity(at);
    }

    PlaybackReport report() const {
        const auto now = clockUs();
        auto data = trace.snapshot(now);
#if defined(QDNX_PIPELINE_DIAG)
        data.pipeline = pipeline.report();
        if (probeOwner) data.sessionCodec = readCodecProbe();
#endif
#if defined(QDNX_DEKO3D)
        if (data.backend == RenderBackend::Deko3D) data.pictures = cadence.sample(now);
#elif defined(QDNX_WILI_OPENGL)
        if (data.backend == RenderBackend::OpenGL) data.pictures = cadence.sample(now);
#endif
        if (io) data.io = io->snapshot(now);
        if (stream && stream->size() > 0 && std::isfinite(status.duration) && status.duration >= .1)
            data.sourceAverageMbps = static_cast<double>(stream->size()) * 8. / (status.duration * 1'000'000.);
#if defined(QDNX_NATIVE_NET)
        if (nativeStream && nativeStream->size()>0 && std::isfinite(status.duration) && status.duration>=.1)
            data.sourceAverageMbps=static_cast<double>(nativeStream->size())*8./(status.duration*1'000'000.);
#endif
        return data;
    }

    void close() {
        cancelled.store(true);
#if defined(QDNX_WILI_CORE)
        upstreamCore.detach();
#endif
#if defined(QDNX_GL_FIX)
        if (movieWorker.active()) {
            const char* stop[]{"stop",nullptr};
            mpv_command_async(handle,0,stop); // also interrupt VO timing on application exit
            movieWorker.stop(); // renderer must be freed on its context before destroying mpv
        }
        lastTexturePicture = 0;
#endif
        if (render) {
            mpv_render_context_set_update_callback(render, nullptr, nullptr);
            mpv_render_context_free(render);
            render = nullptr;
        }
#if defined(QDNX_WILI_CORE)
        drawnPicture=0; callbackChanged=false;
#elif defined(QDNX_WILI_OPENGL)
        glSurface.reset();
#elif defined(QDNX_GL_PLAYER)
        dropTexture();
#elif defined(QDNX_DEKO3D)
        deko = nullptr;
#endif
        if (handle) { mpv_terminate_destroy(handle); handle = nullptr; }
#if defined(QDNX_PIPELINE_DIAG)
        if (probeOwner) { endCodecProbe(); probeOwner = false; }
        probePicturePending = false; wakeAt.store(0);
#endif
#if defined(QDNX_HLS_PLAYER)
        hls.reset();
#endif
        stream.reset();
#if defined(QDNX_NATIVE_NET)
        nativeStream.reset();
#endif
        storage.clear();
        rgba = nullptr;
        frame = {};
        invalidated.store(false);
        nextSpeedPoll = 0;
        status.cacheSpeedBytes = 0;
        status.liveSpeedBytes = 0;
#if defined(QDNX_WILI_SETTINGS)
        gpuFramePending = false;
#endif
    }
};

Player::Player(Client& client, PlaybackLoadingLimits limits) : impl_(std::make_unique<Impl>(client, limits)) {}
Player::~Player() = default;
Problem Player::start(PreparedVideo source, bool tryHardware) {
    return impl_->open(std::move(source), tryHardware ? VideoDecoder::LargeHardware : VideoDecoder::Software, {});
}
Problem Player::start(PreparedVideo source, VideoDecoder decoder, PlaybackTuning tuning, PlaybackStart initial) {
    return impl_->open(std::move(source), decoder, tuning, initial);
}
bool Player::pulse(bool showCacheDetails) { return impl_->pump(showCacheDetails); }
void Player::presented(Tick at, Tick compositionUs, Tick submissionUs) {
    impl_->presented(at, compositionUs, submissionUs);
}
#if defined(QDNX_DEKO3D)
bool Player::drawDeko() { return impl_->drawDeko(); }
#elif defined(QDNX_WILI_OPENGL)
bool Player::drawWiliGl(bool fullscreen, float scale) { return impl_->drawWiliGl(fullscreen, scale); }
#endif
PlaybackReport Player::report() const { return impl_->report(); }
#if defined(QDNX_SPEED_DIAG)
std::optional<double> Player::lastTransferMBps() const {
    return impl_->io ? impl_->io->lastTransferMBps() : std::nullopt;
}
#endif
void Player::requestStop() {
    impl_->stopAsync();
}
const PlaybackStatus& Player::status() const { return impl_->status; }
VideoFrame Player::frame() const { return impl_->frame; }

bool Player::togglePause() {
    if (!impl_->handle || !impl_->status.loaded || impl_->status.ended || impl_->status.error) return false;
    const char* args[] = {"cycle", "pause", nullptr};
    return mpv_command_async(impl_->handle, 0, args) >= 0;
}

bool Player::seekBy(double seconds) {
#if defined(QDNX_HLS_FMP4)
    if (usesFmp4Window()) return false; // the application opens a new segment window
#endif
    const auto& status = impl_->status;
    if (!impl_->handle || !status.loaded || !status.seekable || status.ended || status.error || !std::isfinite(seconds) ||
        !seconds || std::abs(seconds) > 600.0 || status.duration <= 0.) return false;
    ++impl_->trace.data.seekInputs;
    const auto now = clockUs();
    if (status.wiliPolicy) {
        const double goal = std::clamp(status.position + seconds, 0., status.duration);
        return impl_->dispatch({goal, now, 1, true, true}, "relative", seconds);
    }
    if (impl_->reference()) {
        const double goal = std::clamp(status.position + seconds, 0., status.duration);
        return impl_->dispatch({goal, now, 1, true, true}, "relative+exact", seconds);
    }
    const auto base = impl_->inFlight.id ? impl_->inFlight.target.seconds : status.position;
    impl_->queue.relative(seconds, base, status.duration, now);
    impl_->updateTarget();
    impl_->activity(now);
    return true;
}

bool Player::seekTo(double fraction) {
#if defined(QDNX_HLS_FMP4)
    if (usesFmp4Window()) return false;
#endif
    const auto& s = impl_->status;
    if (!impl_->handle || !s.loaded || !s.seekable || s.ended || s.error || s.duration <= 0. ||
        !std::isfinite(fraction)) return false;
    const auto goal = s.duration * std::clamp(fraction, 0., 1.);
    const auto now = clockUs();
    ++impl_->trace.data.seekInputs;
    if (s.wiliPolicy) return impl_->dispatch({goal, now, 1, true, false}, "absolute-percent",
                                            std::clamp(fraction, 0., 1.) * 100.);
    if (impl_->reference()) return impl_->dispatch({goal, now, 1, true, false}, "absolute+exact", goal);
    impl_->queue.absolute(goal, s.duration, now);
    impl_->updateTarget();
    impl_->activity(now);
    return true;
}

#if defined(QDNX_HLS_FMP4)
bool Player::usesFmp4Window() const { return impl_->fmp4Duration > 0.; }
#endif

bool Player::setSpeed(double rate) {
    if (!impl_->handle || impl_->status.ended || impl_->status.error ||
        std::find(PlaybackSpeeds.begin(), PlaybackSpeeds.end(), rate) == PlaybackSpeeds.end()) return false;
    return mpv_set_property_async(impl_->handle, 0, "speed", MPV_FORMAT_DOUBLE, &rate) >= 0;
}

bool Player::setAspect(VideoAspect aspect) {
    if (!impl_->handle || impl_->status.audioOnly || impl_->status.ended || impl_->status.error) return false;
    const auto set = [&](const char* property, const char* value) {
        const char* command[]{"set", property, value, nullptr};
        return mpv_command_async(impl_->handle, 0, command) >= 0;
    };
    const bool preserve = set("keepaspect", aspect == VideoAspect::Stretch ? "no" : "yes");
    const bool ratio = set("video-aspect-override", aspect == VideoAspect::Ratio4x3 ? "4:3" :
        aspect == VideoAspect::Ratio16x9 ? "16:9" : "-1");
    return set("panscan", aspect == VideoAspect::Crop ? "1.0" : "0.0") && ratio && preserve;
}

bool Player::setMirror(bool mirror) {
    if (!impl_->handle || impl_->status.audioOnly || impl_->status.ended || impl_->status.error) return false;
    const char* command[]{"set", "vf", mirror ? "hflip" : "", nullptr};
    const bool queued = mpv_command_async(impl_->handle, 0, command) >= 0;
#if defined(QDNX_WILI_SETTINGS)
    if (queued && impl_->hardwareRequested) {
        const char* mode[]{"set", "hwdec", mirror ? "auto-copy" : "auto", nullptr};
        return mpv_command_async(impl_->handle, 0, mode) >= 0;
    }
#endif
    return queued;
}

namespace {
bool applyTrackSelection(mpv_handle* handle, const PlaybackStatus& s, bool subtitles, int id) {
    if (subtitles && id != 0) {
        const char* vis[]{"set", "sub-visibility", "yes", nullptr};
        mpv_command_async(handle, 0, vis);
    }
    const auto value = id ? std::to_string(id) : std::string("no");
    const char* command[]{"set", subtitles ? "sid" : "aid", value.c_str(), nullptr};
    const bool ok = mpv_command_async(handle, 0, command) >= 0;
    // When enabling or switching subtitles mid-stream, packets for the newly
    // selected subtitle track were discarded while filling the forward demuxer
    // cache (demuxer-readahead-secs). Refresh at the current timestamp so cues
    // load and render immediately (including while paused).
    if (ok && subtitles && id != 0 && id != s.subtitleId && s.seekable && (!s.paused || s.position > 0.5)) {
        const char* refresh[]{"seek", "0", "relative+exact", nullptr};
        mpv_command_async(handle, 0, refresh);
    }
    return ok;
}
}

bool Player::stepTrack(bool subtitles, int direction) {
    const auto& s = impl_->status;
    if (!impl_->handle || !s.loaded || s.ended || s.error || !direction) return false;
    const auto& entries = subtitles ? s.subtitleTracks : s.audioTracks;
    const auto count = static_cast<int>(subtitles ? s.subtitleCount : s.audioCount);
    if (!count) return false;
    const int current = subtitles ? s.subtitleId : s.audioId;
    int index = -1;
    for (int i = 0; i < count; ++i) if (entries[i].id == current) { index = i; break; }
    const int total = count + (subtitles ? 1 : 0);
    int next = index == -1 ? (subtitles ? count : direction > 0 ? total - 1 : 0) : index;
    next = (next + (direction > 0 ? 1 : -1) + total) % total;
    const int chosenId = next == count ? 0 : entries[next].id;
    return applyTrackSelection(impl_->handle, s, subtitles, chosenId);
}

#if defined(QDNX_WILI_OSD)
bool Player::selectTrack(bool subtitles, int id) {
    const auto& s = impl_->status;
    if (!impl_->handle || !s.loaded || s.ended || s.error) return false;
    const auto& tracks = subtitles ? s.subtitleTracks : s.audioTracks;
    const auto end = tracks.begin() + (subtitles ? s.subtitleCount : s.audioCount);
    if (!(subtitles && id == 0) &&
        std::find_if(tracks.begin(), end, [id](const auto& track) { return track.id == id; }) == end) return false;
    return applyTrackSelection(impl_->handle, s, subtitles, id);
}

bool Player::setVolume(int volume) {
    if (!impl_->handle || impl_->status.ended || impl_->status.error) return false;
    double gain = std::clamp(volume, 0, 100);
    return mpv_set_property_async(impl_->handle, 0, "volume", MPV_FORMAT_DOUBLE, &gain) >= 0;
}
#endif

void Player::setDisplay(DisplayQuality quality, bool fullscreen) {
#if defined(QDNX_DEKO3D)
    impl_->setDekoArea(fullscreen);
#elif defined(QDNX_WILI_OPENGL)
    if (impl_->trace.data.gpuOutput) return; // drawWiliGl uses the actual window scale, including dock/undock.
#endif
    auto extent = videoExtent(quality, fullscreen);
    if (extent.width != impl_->target.width || extent.height != impl_->target.height) {
        impl_->target = extent;
        impl_->redraw = true;
    }
}

}
