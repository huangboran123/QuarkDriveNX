#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <utility>

#include "qdnx_wire.hpp"

namespace qdnx {

enum class HlsGrade { Original, High, Super };
enum class HlsLookupStep { None, Offers, Playlist, Segment, Timeline, Switch, Worker };
struct HlsLookupIssue {
    HlsLookupStep step = HlsLookupStep::None;
    Problem problem;
};

struct HlsQuality {
    HlsGrade grade = HlsGrade::Original;
    int width = 0, height = 0;
    std::uint64_t durationUs = 0;
    bool operator==(const HlsQuality& b) const {
        return grade == b.grade && width == b.width && height == b.height;
    }
};

// The original is always option 0; only separately verified cloud qualities follow.
struct HlsCatalog {
    std::array<HlsQuality, 2> qualities{};
    int count = 0;
    int options() const { return count + 1; }
    HlsQuality at(int i) const { return i > 0 && i <= count ? qualities[i - 1] : HlsQuality{}; }
    int indexOf(HlsGrade grade) const;
    void add(HlsQuality quality);
    void remove(HlsGrade grade);
};

struct HlsAddress {
    explicit HlsAddress(std::string s = {}) : value(std::move(s)) {}
    ~HlsAddress() { forget(value); }
    HlsAddress(HlsAddress&& b) noexcept : value(std::move(b.value)) {}
    HlsAddress& operator=(HlsAddress&& b) noexcept {
        if (this != &b) { forget(value); value = std::move(b.value); }
        return *this;
    }
    std::string value;
};

struct HlsOffer {
    HlsQuality quality;
    HlsAddress playlist;
};

inline constexpr std::size_t HlsPlaylistLimit = 2 * 1024 * 1024;
inline constexpr std::size_t HlsSegmentLimit = 12 * 1024 * 1024;
inline constexpr std::size_t HlsProbeBytes = 3 * 188;
inline constexpr std::size_t HlsInitLimit = 1024 * 1024; // matches FFmpeg's HLS init section cap
inline constexpr std::size_t HlsFmp4ProbeBytes = 4096;
enum class HlsPartFormat { TransportStream, FragmentedMp4 };

struct HlsSegment {
    HlsAddress address;
    std::uint64_t durationUs = 0;
    bool discontinuity = false;
};

// This plan never leaves native playback. URLs aren't passed to mpv or the UI.
struct HlsPlaylist {
    HlsQuality quality;
    std::string fid;
    unsigned targetSeconds = 0, sequence = 0;
    std::uint64_t durationUs = 0;
    std::vector<HlsSegment> segments;
    HlsAddress initAddress;
    std::vector<std::uint8_t> initBytes;

    bool fmp4() const { return !initAddress.value.empty(); }
    HlsPartFormat partFormat() const {
        return fmp4() ? HlsPartFormat::FragmentedMp4 : HlsPartFormat::TransportStream;
    }
    std::size_t atTime(double seconds) const;
    std::uint64_t timeBefore(std::size_t segment) const;
    bool sameTimeline(const HlsPlaylist& other) const;
};

std::string hlsLabel(HlsQuality q);
std::string hlsLookupText(const HlsLookupIssue& issue);
bool hlsFullLength(double originalSeconds, std::uint64_t candidateUs);
bool hlsMediaUrl(std::string_view address);
std::string hlsMediaRedirect(std::string_view from, std::string_view location);
inline bool hlsTransportStream(const std::uint8_t* bytes, std::size_t size) {
    return size >= HlsProbeBytes && bytes[0] == 0x47 && bytes[188] == 0x47 && bytes[376] == 0x47;
}
bool hlsTransportStream(const std::vector<std::uint8_t>& bytes);
ResultOf<std::vector<HlsOffer>> readHlsOffers(std::string_view body, std::string_view fid);
ResultOf<std::unique_ptr<HlsPlaylist>> readHlsPlaylist(std::string_view body, std::string_view base);

// Only a sanitized, single-variant VOD playlist can enter the FFmpeg input.
std::string hlsMemoryManifest(const HlsPlaylist& playlist, std::string_view syntheticPrefix,
                              std::size_t firstSegment = 0);
struct HlsMemoryPart {
    std::size_t index = 0;
    bool initialization = false;
};
std::optional<HlsMemoryPart> hlsMemoryPart(const HlsPlaylist& playlist, std::string_view localName);

}
