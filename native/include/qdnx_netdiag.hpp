#pragma once

#include <algorithm>
#include <optional>

#include "qdnx_playstats.hpp"

namespace qdnx::netdiag {

inline constexpr std::uint64_t MaxBytes = 32u * 1024u * 1024u;
inline constexpr Tick MaxReadUs = 8'000'000;

struct Sample {
    std::uint64_t bytes = 0;
    Tick elapsedUs = 0;
    std::optional<double> megabytesPerSecond() const {
        if (!bytes || !elapsedUs) return {};
        return static_cast<double>(bytes) / elapsedUs; // MB/s, not Mbit/s.
    }
};

struct SaveTiming {
    Sample total;
    Tick authorizationUs = 0, openUs = 0, transferUs = 0, writeUs = 0, finishUs = 0;

    // The receive interval includes HTTP/TLS and protocol work but not time
    // blocked in the synchronous SD write callback. It is not a speed test.
    Tick receiveUs() const { return transferUs > writeUs ? transferUs - writeUs : 0; }
    std::optional<double> receiveMBps() const {
        return Sample{total.bytes, receiveUs()}.megabytesPerSecond();
    }
};

struct Budget {
    std::uint64_t bytes;
    Tick start;
    std::uint64_t target() const { return std::min(bytes, MaxBytes); }
    bool timedOut(Tick now) const { return now >= start && now - start >= MaxReadUs; }
    std::size_t allowance(std::uint64_t read, Tick now, std::size_t buffer) const {
        if (timedOut(now) || read >= target()) return 0;
        return static_cast<std::size_t>(std::min<std::uint64_t>(target() - read, buffer));
    }
};

inline const Entry* sampleEntry(const Page* page, std::size_t cursor, bool exactSelection = false) {
    if (!page) return nullptr;
    const auto usable = [](const Entry& item) { return !item.folder && (!item.size || *item.size > 0); };
    if (cursor < page->entries.size() && usable(page->entries[cursor])) return &page->entries[cursor];
    if (exactSelection) return nullptr;
    const Entry* best = nullptr;
    for (const auto& item : page->entries)
        if (usable(item) && (!best || item.size.value_or(0) > best->size.value_or(0))) best = &item;
    return best;
}

} // namespace qdnx::netdiag
