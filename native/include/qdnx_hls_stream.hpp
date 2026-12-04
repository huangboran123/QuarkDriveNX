#pragma once

#include "qdnx_hls.hpp"
#include "qdnx_hls_iso.hpp"
#include "qdnx_linear_http.hpp"

namespace qdnx::detail {

// The read that verifies the media prefix also owns the remainder of this GET.
// Replay only the consumed prefix; LinearHttp already retains any excess
// from the same libcurl delivery block for the following AVIO read.
template<class Access> class HlsStream {
    using File = typename Access::File;
    File file_;
    nh::SegmentResponse part_;
    LinearHttp<Access> body_;
    const HlsPartFormat format_;
    std::array<std::uint8_t, HlsFmp4ProbeBytes> prefix_{};
    std::size_t prefixSize_ = 0;
    std::uint64_t position_ = 0;
    bool ready_ = false, replay_ = true, ended_ = false;
    Problem error_;

public:
    HlsStream(typename Access::Account& account, File file, PlaybackIo* stats, const std::atomic_bool& stop,
              Interrupt interrupt, std::size_t index, nh::SegmentResponse::Resolve redirect,
              HlsPartFormat format = HlsPartFormat::TransportStream)
        : file_(std::move(file)), part_(format == HlsPartFormat::FragmentedMp4 ? hlsiso::MediaMin : HlsProbeBytes,
                                        HlsSegmentLimit,
                                        static_cast<std::uint64_t>(index) * HlsSegmentLimit, redirect),
          body_(account, file_, stats, stop, interrupt, &part_), format_(format) {}

    Problem prime() {
        if (error_ || ready_) return error_;
        const auto deadline = clockUs() + IoDeadline;
        const bool iso = format_ == HlsPartFormat::FragmentedMp4;
        const auto cap = iso ? prefix_.size() : HlsProbeBytes;
        auto result = hlsiso::Prefix::NeedMore;
        while (prefixSize_ < cap && result == hlsiso::Prefix::NeedMore) {
            const auto got = body_.read(prefixSize_, prefix_.data() + prefixSize_,
                                        static_cast<int>(cap - prefixSize_), deadline);
            if (!got || got.value <= 0) {
                body_.discard();
                return error_ = got ? Problem{Error::VideoFormat, part_.status} : got.error;
            }
            prefixSize_ += static_cast<std::size_t>(got.value);
            if (iso) result = hlsiso::fragment(prefix_.data(), prefixSize_, part_.size);
            else if (prefixSize_ == cap) result = hlsTransportStream(prefix_.data(), prefixSize_) ?
                hlsiso::Prefix::Valid : hlsiso::Prefix::Invalid;
        }
        if (cancelled()) {
            body_.discard();
            return error_ = {Error::Cancelled};
        }
        if (result != hlsiso::Prefix::Valid) {
            body_.discard();
            return error_ = {Error::VideoFormat, part_.status};
        }
        ready_ = true;
        return {};
    }

    bool cancelled() const { return body_.cancelled(); }
    bool seekable() const { return ready_ && part_.ranged(); }
    std::optional<std::uint64_t> size() const { return part_.size; }
    std::uint64_t position() const { return position_; }

    ResultOf<int> read(unsigned char* out, int count) {
        if (cancelled()) return {0, {Error::Cancelled}};
        if (error_) return {0, error_};
        if (!ready_ || count <= 0) return {0, {Error::Format}};
        if (ended_) return {0, {}};
        if (replay_ && position_ < prefixSize_) {
            const auto n = std::min<std::size_t>(static_cast<std::size_t>(count),
                                                 prefixSize_ - static_cast<std::size_t>(position_));
            std::memcpy(out, prefix_.data() + position_, n);
            position_ += n;
            return {static_cast<int>(n), {}};
        }
        const auto got = body_.read(position_, out, count);
        if (!got) error_ = got.error;
        else if (!got.value) ended_ = true;
        else position_ += static_cast<std::uint64_t>(got.value);
        return got;
    }

    bool reposition(std::uint64_t dest) {
        if (cancelled() || error_ || !seekable() || !part_.size || dest > *part_.size) return false;
        if (dest == position_) return true;
        replay_ = false;
        body_.seek();
        position_ = dest;
        ended_ = dest == *part_.size;
        return true;
    }
};

}
