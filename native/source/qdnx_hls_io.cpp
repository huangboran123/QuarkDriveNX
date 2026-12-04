#include "qdnx_hls_io.hpp"
#ifdef QDNX_NATIVE_NET
#include "qdnx_native_http.hpp"
#include "qdnx_native_io.hpp"
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

#if defined(QDNX_HOST_HLS_INTERPOSE)
#include <dlfcn.h>
#endif

namespace qdnx {
namespace {

constexpr std::string_view Root = "qdnxmem://hls/";
// No real address is given to FFmpeg. .invalid is reserved and cannot be a CDN.
constexpr std::string_view Parts = "https://qdnx.invalid/hls/";
constexpr int AvioBuffer = 128 * 1024;

bool starts(std::string_view value, std::string_view prefix) {
    return value.substr(0, prefix.size()) == prefix;
}

std::mutex registryLock;
std::unordered_map<std::string_view, HlsInput::Impl*> registry;
std::atomic<unsigned> nextId{1};

HlsInput::Impl* find(const char* url) {
    if (!url || !starts(url, Root)) return nullptr;
    std::lock_guard<std::mutex> lock(registryLock);
    const auto pos = registry.find(url);
    return pos == registry.end() ? nullptr : pos->second;
}

struct Cursor {
    std::vector<std::uint8_t> bytes;
    std::size_t pos = 0;
    const std::atomic_bool* cancel = nullptr;
    Client* client = nullptr;
    RemoteFile part;
    PlaybackIo* diagnostics = nullptr;
    void* owner = nullptr;
    void (*notify)(void*, Problem) = nullptr;
    std::uint64_t size() const { return client ? part.size() : bytes.size(); }
};

int read(void* opaque, std::uint8_t* dest, int len) {
    auto& c = *static_cast<Cursor*>(opaque);
    if (c.cancel->load()) return AVERROR_EXIT;
    if (len <= 0) return AVERROR(EINVAL);
    if (c.pos >= c.size()) return AVERROR_EOF;
    auto amount = static_cast<std::size_t>(std::min<std::uint64_t>(c.size() - c.pos, len));
    if (c.client) {
        // Only a callback-sized HTTPS response; FFmpeg owns the AVIO buffer
        // and HLS scheduling. Do not prefetch or retain segments.
        amount = std::min(amount, MaxRead);
        auto bytes = c.client->readRemote(c.part, c.pos, amount, *c.cancel, c.diagnostics);
        if (!bytes) {
            c.notify(c.owner, bytes.error);
            return c.cancel->load() ? AVERROR_EXIT : AVERROR(EIO);
        }
        if (bytes.value.size() != amount) {
            c.notify(c.owner, {Error::Changed});
            return AVERROR(EIO);
        }
        std::memcpy(dest, bytes.value.data(), amount);
    } else std::memcpy(dest, c.bytes.data() + c.pos, amount);
    c.pos += amount;
    return static_cast<int>(amount);
}

std::int64_t seek(void* opaque, std::int64_t amount, int whence) {
    auto& c = *static_cast<Cursor*>(opaque);
    if (c.cancel->load()) return AVERROR_EXIT;
    if (whence & AVSEEK_SIZE) return static_cast<std::int64_t>(c.size());
    whence &= ~AVSEEK_FORCE;
    const auto size = static_cast<std::int64_t>(c.size());
    std::int64_t base = 0;
    if (whence == SEEK_CUR) base = static_cast<std::int64_t>(c.pos);
    else if (whence == SEEK_END) base = size;
    else if (whence != SEEK_SET) return AVERROR(EINVAL);
    if (amount < -base || amount > size - base) return AVERROR(EINVAL);
    c.pos = static_cast<std::size_t>(base + amount);
    return static_cast<std::int64_t>(c.pos);
}

int closeIo(AVFormatContext*, AVIOContext* pb) {
#ifdef QDNX_NATIVE_NET
    if(closeNativeIo(pb))return 0;
#endif
    if (pb) {
        delete static_cast<Cursor*>(pb->opaque);
        // avio_alloc_context's buffer (which FFmpeg can replace) is caller-owned.
        av_freep(&pb->buffer);
        avio_context_free(&pb);
    }
    return 0;
}

AVIOContext* createIo(std::unique_ptr<Cursor> cursor) {
    auto* buffer = static_cast<std::uint8_t*>(av_malloc(AvioBuffer));
    if (!buffer) return nullptr;
    auto* pb = avio_alloc_context(buffer, AvioBuffer, 0, cursor.get(), read, nullptr, seek);
    if (!pb) {
        av_free(buffer);
        return nullptr;
    }
    cursor.release();
    return pb;
}

AVIOContext* memoryIo(std::vector<std::uint8_t> bytes, const std::atomic_bool& cancel) {
    auto cursor = std::make_unique<Cursor>();
    cursor->bytes = std::move(bytes);
    cursor->cancel = &cancel;
    return createIo(std::move(cursor));
}

}

struct HlsInput::Impl {
    Client& client;
    std::unique_ptr<HlsPlaylist> playlist;
    std::shared_ptr<PlaybackIo> io;
    const std::atomic_bool& cancel;
    const std::string id, uri, prefix, manifest;
    const std::size_t firstSegment;
    const bool pullOnly;
    AVIOContext* rootIo = nullptr;
    bool renewalUsed = false, verified = false;
    std::atomic<int> errorKind{0};
    std::atomic<long> http{0};

    Impl(Client& c, std::unique_ptr<HlsPlaylist> p, std::shared_ptr<PlaybackIo> d, const std::atomic_bool& b,
         bool noSegmentBuffer, std::size_t first)
        : client(c), playlist(std::move(p)), io(std::move(d)), cancel(b), id(std::to_string(nextId.fetch_add(1))),
          uri(std::string(Root) + id + "/index.m3u8"), prefix(std::string(Parts) + id + "/"),
          manifest(hlsMemoryManifest(*playlist, prefix, first)), firstSegment(first), pullOnly(noSegmentBuffer) {
        std::lock_guard<std::mutex> lock(registryLock);
        registry.emplace(uri, this);
    }

    ~Impl() {
        closeIo(nullptr, rootIo);
        std::lock_guard<std::mutex> lock(registryLock);
        registry.erase(uri);
    }

    Problem error() const {
        return {static_cast<Error>(errorKind.load()), http.load()};
    }

    void fail(Problem p) {
        if (!p || cancel.load() || errorKind.load()) return;
        http = p.http;
        errorKind = static_cast<int>(p.kind);
    }

#if defined(QDNX_HLS_ONE_GET)
    ResultOf<AVIOContext*> openSingle(std::size_t index, const AVIOInterruptCB& interrupt) {
        const auto open = [&]() {
            return openNativeHlsStream(client, playlist->segments[index].address.value, index,
                playlist->partFormat(), io.get(), cancel, interrupt, this,
                [](void* owner, Problem p) { static_cast<Impl*>(owner)->fail(p); });
        };
        auto part = open();
        if (!part && verified && !renewalUsed && !cancel.load() &&
            (part.error.http == 401 || part.error.http == 403)) {
            renewalUsed = true;
            auto fresh = client.openHls(playlist->fid, playlist->quality, 0., cancel, false);
            if (!fresh) return {nullptr, fresh.error};
            if (!playlist->sameTimeline(*fresh.value) || playlist->initBytes != fresh.value->initBytes)
                return {nullptr, {Error::Changed}};
            playlist = std::move(fresh.value);
            part = open();
        }
        if (part) verified = true;
        return part;
    }
#endif

    ResultOf<std::vector<std::uint8_t>> fetch(std::size_t index) {
        const auto started = clockUs();
        auto part = client.readHlsSegment(*playlist, index, cancel, io.get());
        // A previously working signed URL may expire. Reauthorize the same
        // file and tier once, and use it only if the playback timeline matches.
        if (!part && verified && !renewalUsed && !cancel.load() &&
            (part.error.http == 401 || part.error.http == 403)) {
            renewalUsed = true;
            auto fresh = client.openHls(playlist->fid, playlist->quality, 0., cancel, false);
            if (!fresh) part.error = fresh.error;
            else if (!playlist->sameTimeline(*fresh.value) || playlist->initBytes != fresh.value->initBytes)
                part.error = {Error::Changed};
            else {
                playlist = std::move(fresh.value);
                part = client.readHlsSegment(*playlist, index, cancel, io.get());
            }
        }
        if (io) io->miss(clockUs() - started);
        if (part) verified = true;
        else fail(part.error);
        return part;
    }
};

namespace {

int openIo(AVFormatContext* format, AVIOContext** out, const char* request, int flags, AVDictionary**) {
    auto* source = format ? find(format->url) : nullptr;
    if (!source || !out || !request || flags != AVIO_FLAG_READ) return AVERROR(EACCES);
    if (source->cancel.load()) return AVERROR_EXIT;
    if (source->error()) return AVERROR(EIO);
    const std::string_view want(request);
    if (!starts(want, source->prefix)) return AVERROR(EACCES);
    const auto object = hlsMemoryPart(*source->playlist, want.substr(source->prefix.size()));
    if (!object) return AVERROR(EACCES);
    if (object->initialization) {
        if (source->playlist->initBytes.empty()) {
            source->fail({Error::VideoFormat});
            return AVERROR(EIO);
        }
        try { *out = memoryIo(source->playlist->initBytes, source->cancel); }
        catch (...) { *out = nullptr; }
        if (!*out) source->fail({Error::PreviewLimit});
        return *out ? 0 : AVERROR(ENOMEM);
    }
    const auto index = object->index;
    if (index < source->firstSegment) return AVERROR(EACCES);
#if defined(QDNX_HLS_ONE_GET)
    auto part = source->openSingle(index, format->interrupt_callback);
    if (!part) {
        if (source->cancel.load() || part.error.kind == Error::Cancelled) return AVERROR_EXIT;
        source->fail(part.error);
        return AVERROR(EIO);
    }
    *out = part.value;
    return 0;
#else
    const auto openWhole = [&]() {
        auto part = source->fetch(index);
        if (!part) return source->cancel.load() ? AVERROR_EXIT : AVERROR(EIO);
        *out = memoryIo(std::move(part.value), source->cancel);
        if (!*out) source->fail({Error::PreviewLimit});
        return *out ? 0 : AVERROR(ENOMEM);
    };
    if (source->pullOnly) {
        auto part = source->client.openHlsSegment(*source->playlist, index,
                                                  source->cancel, source->io.get());
        if (!part) {
            source->fail(part.error);
            return source->cancel.load() ? AVERROR_EXIT : AVERROR(EIO);
        }
#ifdef QDNX_NATIVE_NET
        if (part.value.access == HlsSegmentAccess::ReadWhole) return openWhole();
        const bool ranged = part.value.access == HlsSegmentAccess::Ranged;
        auto native=openNativeSegment(source->client,std::move(part.value.file),source->io.get(),source->cancel,
                    source,[](void* owner,Problem p){static_cast<HlsInput::Impl*>(owner)->fail(p);},ranged);
        if(!native){source->fail(native.error);return AVERROR(EIO);}
        *out=native.value;
#else
        if (part.value.access != HlsSegmentAccess::Ranged) return openWhole();
        auto cursor = std::make_unique<Cursor>();
        cursor->client = &source->client;
        cursor->part = std::move(part.value.file);
        cursor->cancel = &source->cancel;
        cursor->diagnostics = source->io.get();
        cursor->owner = source;
        cursor->notify = [](void* owner, Problem p) { static_cast<HlsInput::Impl*>(owner)->fail(p); };
        *out = createIo(std::move(cursor));
#endif
    } else {
        return openWhole();
    }
    if (!*out) source->fail({Error::PreviewLimit});
    return *out ? 0 : AVERROR(ENOMEM);
#endif
}

void enableHlsIo(AVFormatContext** context, const char* filename, const AVInputFormat* demuxer,
                 AVDictionary** options) {
    if (filename && std::string_view(filename) == WiliInputUri && context && *context && options) {
        // Native format probing without ever admitting a playlist or a
        // demuxer that can open external files. mpv's reference block stays on.
        av_dict_set(options, "format_whitelist",
            "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,mpegts,avi,flv,mpeg,asf,mp3,flac,wav,aac,ogg,aiff,ape,"
            "mxf,rm,dv,mpegvideo,h264,hevc", 0);
        return;
    }
    // The static link hook applies only to our registered pseudo-URI, when
    // mpv explicitly chose the HLS input. Keep its normal reference block
    // unchanged for all original media and for FFmpeg's inner demuxers.
    if (!context || !*context || (*context)->pb || !demuxer || !demuxer->name || !options ||
        std::string_view(demuxer->name) != "hls") return;
    auto* source = find(filename);
    if (!source || source->rootIo || source->cancel.load()) return;
    source->rootIo = memoryIo({source->manifest.begin(), source->manifest.end()}, source->cancel);
    if (!source->rootIo) return;
    // FFmpeg owns regular URL-backed root contexts (and closes them with
    // avio_close). An explicitly installed custom root instead stays ours.
    (*context)->pb = source->rootIo;
    (*context)->flags |= AVFMT_FLAG_CUSTOM_IO;
    (*context)->io_open = openIo;
    (*context)->io_close2 = closeIo;
    av_dict_set(options, "http_persistent", "0", 0);
    av_dict_set(options, "http_multiple", "0", 0);
    av_dict_set(options, "http_seekable", "0", 0);
    const bool fragmented = source->playlist->fmp4();
    av_dict_set(options, "allowed_extensions", fragmented ? "mp4" : "ts", 0);
    av_dict_set(options, "format_whitelist", fragmented ? "hls,mov" : "hls,mpegts", 0);
}

}

HlsInput::HlsInput(Client& client, std::unique_ptr<HlsPlaylist> playlist, std::shared_ptr<PlaybackIo> io,
                   const std::atomic_bool& cancel, bool pullOnly, std::size_t firstSegment)
    : impl_(std::make_unique<Impl>(client, std::move(playlist), std::move(io), cancel, pullOnly, firstSegment)) {}
HlsInput::~HlsInput() = default;
const std::string& HlsInput::uri() const { return impl_->uri; }
const std::string& HlsInput::manifest() const { return impl_->manifest; }
Problem HlsInput::error() const { return impl_->error(); }

}

#if defined(QDNX_HOST_HLS_INTERPOSE)
// The offline test uses a shared system libmpv instead of Switch's static
// archive. Exercise the same scoped I/O hook through ELF symbol resolution.
extern "C" int avformat_open_input(AVFormatContext** c, const char* url, const AVInputFormat* f, AVDictionary** opts) {
    qdnx::enableHlsIo(c, url, f, opts);
    static const auto real = reinterpret_cast<decltype(&avformat_open_input)>(dlsym(RTLD_NEXT, "avformat_open_input"));
    return real ? real(c, url, f, opts) : AVERROR(ENOSYS);
}
#else
extern "C" int __real_avformat_open_input(AVFormatContext**, const char*, const AVInputFormat*, AVDictionary**);
extern "C" int __wrap_avformat_open_input(AVFormatContext** c, const char* url, const AVInputFormat* f,
                                         AVDictionary** opts) {
#ifdef QDNX_NATIVE_NET
    if(url && qdnx::nativehttp::isOpaque(url)){
        if(!c || !*c || !(*c)->pb || !opts)return AVERROR(EACCES);
        const auto result=av_dict_set(opts,"format_whitelist",
            "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,mpegts,avi,flv,mpeg,asf,mp3,flac,wav,aac,ogg,aiff,ape,"
            "mxf,rm,dv,mpegvideo,h264,hevc",0);
        if(result<0)return result;
        // The primary stream is already open in libmpv. Even a permitted
        // container must not open another URL or an external track.
        (*c)->io_open=[](AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**){return AVERROR(EACCES);};
        return __real_avformat_open_input(c,url,f,opts);
    }
#endif
    qdnx::enableHlsIo(c, url, f, opts);
    return __real_avformat_open_input(c, url, f, opts);
}
#endif
