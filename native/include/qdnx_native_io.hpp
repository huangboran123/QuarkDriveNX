#pragma once
#include "qdnx_client.hpp"
#include <memory>
#if defined(QDNX_SPEED_DIAG)
#include "qdnx_netdiag.hpp"
#endif

struct AVIOContext;
struct AVIOInterruptCB;

namespace qdnx {
enum class NativeMediaPath { Idle, FFmpegHttps, AuthorizedHttps, AuthorizedHls };
NativeMediaPath nativeMediaPath();

#if defined(QDNX_SPEED_DIAG)
ResultOf<netdiag::Sample> sampleQuarkSpeed(Client&, const Entry&, const std::atomic_bool&, Progress&,
                                        std::atomic<Tick>&);
#endif

// Owns one authorized media resource. No signed link leaves this provider
// boundary. The native stream is destroyed only after libmpv is joined.
class NativeMediaInput {
public:
    NativeMediaInput(Client&,RemoteFile,std::shared_ptr<PlaybackIo>,const std::atomic_bool&);
    ~NativeMediaInput();
    NativeMediaInput(const NativeMediaInput&)=delete;
    NativeMediaInput& operator=(const NativeMediaInput&)=delete;
    const std::string& uri() const;
    std::int64_t size() const;
    Problem error() const;
    struct Impl;
private:
    std::unique_ptr<Impl> impl_;
};

// HLS keeps its canonical sanitized manifest and its own FFmpeg demuxer.
// These only open the already authorized segment inside the same reader.
ResultOf<AVIOContext*> openNativeSegment(Client&,RemoteFile,PlaybackIo*,const std::atomic_bool&,
                                        void*,void(*)(void*,Problem),bool seekable = true);
#if defined(QDNX_HLS_ONE_GET)
ResultOf<AVIOContext*> openNativeHlsStream(Client&,std::string_view,std::size_t,HlsPartFormat,PlaybackIo*,
        const std::atomic_bool&,const AVIOInterruptCB&,void*,void(*)(void*,Problem));
#endif
bool closeNativeIo(AVIOContext*);
}
