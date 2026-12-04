#pragma once

#include "qdnx_hls.hpp"

namespace qdnx::hlsiso {

enum class Prefix { NeedMore, Valid, Invalid };
inline constexpr std::size_t MediaMin = 24; // moof with at least a child header, then mdat

constexpr std::uint32_t type(char a, char b, char c, char d) {
    return (std::uint32_t(a) << 24) | (std::uint32_t(b) << 16) | (std::uint32_t(c) << 8) | std::uint32_t(d);
}
inline std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}
struct Box {
    std::uint64_t size = 0;
    std::size_t header = 8;
    std::uint32_t kind = 0;
};
inline Prefix header(const std::uint8_t* p, std::size_t size, Box& box) {
    if (size < 8) return Prefix::NeedMore;
    box = {be32(p), 8, be32(p + 4)};
    if (box.size == 1) {
        if (size < 16) return Prefix::NeedMore;
        box.header = 16;
        box.size = (std::uint64_t(be32(p + 8)) << 32) | be32(p + 12);
    }
    // The prefix grammar requires explicitly bounded boxes.
    return box.size >= box.header ? Prefix::Valid : Prefix::Invalid;
}

inline bool padding(std::uint32_t t) {
    return t == type('f','r','e','e') || t == type('s','k','i','p') || t == type('w','i','d','e');
}

inline Prefix fragment(const std::uint8_t* data, std::size_t size,
                       std::optional<std::uint64_t> contentSize = {}) {
    if (size < 8) return Prefix::NeedMore;
    const auto limit = contentSize.value_or(HlsSegmentLimit);
    for (std::size_t offset = 0;;) {
        if (offset >= HlsFmp4ProbeBytes || offset >= limit) return Prefix::Invalid;
        Box box;
        const auto parsed = header(data + offset, size - offset, box);
        if (parsed != Prefix::Valid) return parsed;
        if (box.size > limit - offset) return Prefix::Invalid;
        if (box.kind == type('m','o','o','f')) {
            if (box.size < box.header + 8 || limit - offset - box.size < 8) return Prefix::Invalid;
            // If the next header is already in our prefix, verify the media box too.
            const auto next = offset + static_cast<std::size_t>(box.size);
            if (next <= size && size - next >= 8 && be32(data + next + 4) != type('m','d','a','t'))
                return Prefix::Invalid;
            return Prefix::Valid;
        }
        if (box.kind != type('s','t','y','p') && box.kind != type('s','i','d','x') &&
            box.kind != type('e','m','s','g') && box.kind != type('p','r','f','t') && !padding(box.kind))
            return Prefix::Invalid;
        if (box.kind == type('s','t','y','p') && box.size < box.header + 8) return Prefix::Invalid;
        if (box.size > HlsFmp4ProbeBytes - offset) return Prefix::Invalid;
        if (box.size > size - offset) return Prefix::NeedMore;
        offset += static_cast<std::size_t>(box.size);
    }
}

inline bool movie(const std::uint8_t* data, std::size_t size) {
    bool track = false, mvex = false;
    for (std::size_t offset = 0; offset < size;) {
        Box box;
        if (header(data + offset, size - offset, box) != Prefix::Valid || box.size > size - offset)
            return false;
        if (box.kind == type('p','s','s','h')) return false;
        if (box.kind == type('t','r','a','k') && box.size > box.header) track = true;
        if (box.kind == type('m','v','e','x') && box.size > box.header) mvex = true;
        offset += static_cast<std::size_t>(box.size);
    }
    return track && mvex;
}

inline bool initialization(const std::uint8_t* data, std::size_t size) {
    if (size > HlsInitLimit) return false;
    bool moov = false;
    for (std::size_t offset = 0; offset < size;) {
        Box box;
        if (header(data + offset, size - offset, box) != Prefix::Valid || box.size > size - offset)
            return false;
        if (!offset) {
            if (box.kind != type('f','t','y','p') || box.size < box.header + 8) return false;
        } else if (box.kind == type('m','o','o','v')) {
            if (moov || !movie(data + offset + box.header, static_cast<std::size_t>(box.size) - box.header))
                return false;
            moov = true;
        } else if (!padding(box.kind)) return false;
        offset += static_cast<std::size_t>(box.size);
    }
    return moov;
}

}
