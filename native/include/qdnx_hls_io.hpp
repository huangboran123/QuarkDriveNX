#pragma once

#include "qdnx_client.hpp"

namespace qdnx {

inline constexpr char WiliInputUri[] = "qdnxmem://authorized-media";

// Owned by exactly one player. It remains registered until mpv has joined
// its demuxer, so all callbacks use the same non-concurrent Client transport.
class HlsInput {
public:
    HlsInput(Client& client, std::unique_ptr<HlsPlaylist> playlist, std::shared_ptr<PlaybackIo> io,
             const std::atomic_bool& cancel, bool pullOnly = false, std::size_t firstSegment = 0);
    ~HlsInput();
    HlsInput(const HlsInput&) = delete;
    HlsInput& operator=(const HlsInput&) = delete;
    const std::string& uri() const;
    const std::string& manifest() const;
    Problem error() const;
    struct Impl; // FFmpeg's native callback context
private:
    std::unique_ptr<Impl> impl_;
};

}
