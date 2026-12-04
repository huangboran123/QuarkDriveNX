#include "qdnx_media.hpp"

#include <algorithm>
#include <cstring>

#include "util.hpp"

namespace qdnx {
namespace {

std::string extension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == name.npos || name.size() - dot > 6) return {};
    std::string ext(name.substr(dot + 1));
    for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext;
}

VideoContainer byExtension(std::string_view ext) {
    if (ext == "mp4" || ext == "m4v" || ext == "mov" || ext == "3gp" || ext == "fmp4" || ext == "3gpp") return VideoContainer::Mov;
    if (ext == "mkv" || ext == "webm") return VideoContainer::Matroska;
    if (ext == "ts" || ext == "mts" || ext == "m2ts") return VideoContainer::MpegTs;
    if (ext == "avi") return VideoContainer::Avi;
    if (ext == "flv") return VideoContainer::Flv;
    if (ext == "mpg" || ext == "mpeg") return VideoContainer::MpegPs;
    if (ext == "wmv" || ext == "asf") return VideoContainer::Asf;
    if (ext == "3g2") return VideoContainer::Mov;
    if (ext == "vob") return VideoContainer::MpegPs;
    if (ext == "ogv") return VideoContainer::Ogg;
    if (ext == "mxf") return VideoContainer::Mxf;
    if (ext == "rm" || ext == "rmvb") return VideoContainer::RealMedia;
    if (ext == "dv") return VideoContainer::Dv;
    if (ext == "m2v" || ext == "m1v") return VideoContainer::MpegVideo;
    if (ext == "h264" || ext == "264") return VideoContainer::H264;
    if (ext == "h265" || ext == "265" || ext == "hevc") return VideoContainer::Hevc;
    return VideoContainer::Unknown;
}

VideoContainer audioByExtension(std::string_view ext) {
    if (ext == "m4a" || ext == "m4b") return VideoContainer::Mov;
    if (ext == "mp3") return VideoContainer::Mp3;
    if (ext == "flac") return VideoContainer::Flac;
    if (ext == "wav" || ext == "wave") return VideoContainer::Wav;
    if (ext == "aac") return VideoContainer::Adts;
    if (ext == "ogg" || ext == "oga" || ext == "opus") return VideoContainer::Ogg;
    if (ext == "aiff" || ext == "aif") return VideoContainer::Aiff;
    if (ext == "ape") return VideoContainer::Ape;
    return VideoContainer::Unknown;
}

VideoContainer byHeader(const std::vector<std::uint8_t>& prefix) {
    const auto match = [&](std::size_t at, std::string_view tag) {
        return prefix.size() >= at + tag.size() && std::memcmp(prefix.data() + at, tag.data(), tag.size()) == 0;
    };
    if (match(0, "\x1a\x45\xdf\xa3")) return VideoContainer::Matroska;
    if (match(0, "RIFF") && match(8, "AVI ")) return VideoContainer::Avi;
    if ((match(0, "RIFF") || match(0, "RF64") || match(0, "RIFX")) && match(8, "WAVE")) return VideoContainer::Wav;
    if (match(0, "fLaC")) return VideoContainer::Flac;
    if (match(0, "OggS")) return VideoContainer::Ogg;
    if (match(0, "FORM") && (match(8, "AIFF") || match(8, "AIFC"))) return VideoContainer::Aiff;
    if (match(0, "MAC ")) return VideoContainer::Ape;
    if (match(0, ".RMF")) return VideoContainer::RealMedia;
    if (match(0, "\x06\x0e\x2b\x34\x02\x05\x01") && match(8, "\x0d\x01\x02\x01\x01\x02"))
        return VideoContainer::Mxf;
    if (match(0, std::string_view("\x00\x00\x01\xb3", 4))) return VideoContainer::MpegVideo;
    if (match(0, "FLV\x01") && prefix.size() >= 9) return VideoContainer::Flv;
    if (match(0, std::string_view("\x00\x00\x01\xba", 4))) return VideoContainer::MpegPs;
    if (match(0, std::string_view("\x30\x26\xb2\x75\x8e\x66\xcf\x11\xa6\xd9\x00\xaa\x00\x62\xce\x6c", 16)))
        return VideoContainer::Asf;
    if (prefix.size() >= 8) {
        const auto size = (std::uint32_t(prefix[0]) << 24) | (std::uint32_t(prefix[1]) << 16) |
                          (std::uint32_t(prefix[2]) << 8) | prefix[3];
        if ((size == 0 || size == 1 || size >= 8) &&
            (match(4, "ftyp") || match(4, "moov") || match(4, "mdat") || match(4, "wide")))
            return VideoContainer::Mov;
    }
    // TS packets are 188 bytes; M2TS adds a four-byte timestamp and some DVB files add parity.
    const auto sync = [&](std::size_t start, std::size_t stride) {
        if (prefix.size() < start + stride * 3 + 4) return false;
        for (std::size_t at = start; at <= start + stride * 3; at += stride)
            if (prefix[at] != 0x47 || !(prefix[at + 3] & 0x30u)) return false;
        return true;
    };
    if (sync(0, 188) || sync(4, 192) || sync(0, 204)) return VideoContainer::MpegTs;
    return VideoContainer::Unknown;
}

bool partialUtf8Tail(std::string_view tail) {
    if (tail.empty() || tail.size() > 3) return false;
    const auto first = static_cast<unsigned char>(tail.front());
    const unsigned length = first >= 0xf0 && first <= 0xf4 ? 4 :
                            first >= 0xe0 && first <= 0xef ? 3 :
                            first >= 0xc2 && first <= 0xdf ? 2 : 0;
    if (!length || tail.size() >= length) return false;
    for (std::size_t i = 1; i < tail.size(); ++i) {
        const auto byte = static_cast<unsigned char>(tail[i]);
        if ((byte & 0xc0) != 0x80) return false;
        if (i == 1 && ((first == 0xe0 && byte < 0xa0) || (first == 0xed && byte >= 0xa0) ||
                       (first == 0xf0 && byte < 0x90) || (first == 0xf4 && byte >= 0x90))) return false;
    }
    return true;
}

}

PreviewKind previewKind(const Entry& entry) {
    if (entry.folder) return PreviewKind::None;
    const auto ext = extension(entry.name);
    if (byExtension(ext) != VideoContainer::Unknown) return PreviewKind::Video;
    if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp") return PreviewKind::Image;
#if defined(QDNX_PDF)
    if (ext == "pdf") return PreviewKind::Pdf;
#endif
#if defined(QDNX_OFFICE)
    if (ext == "docx") return PreviewKind::Docx;
    if (ext == "xlsx") return PreviewKind::Xlsx;
    if (ext == "pptx") return PreviewKind::Pptx;
#endif
    if (audioByExtension(ext) != VideoContainer::Unknown) return PreviewKind::Audio;
    constexpr std::string_view textTypes[]{"txt", "md", "log", "ini", "cfg", "json", "csv", "tsv",
        "xml", "srt", "lrc", "vtt", "yaml", "yml", "toml", "nfo"};
    if (std::find(std::begin(textTypes), std::end(textTypes), ext) != std::end(textTypes)) return PreviewKind::Text;
    return PreviewKind::None;
}

const char* videoDemuxer(VideoContainer container) {
    switch (container) {
    case VideoContainer::Mov: return "mov";
    case VideoContainer::Matroska: return "matroska";
    case VideoContainer::MpegTs: return "mpegts";
    case VideoContainer::Avi: return "avi";
    case VideoContainer::Flv: return "flv";
    case VideoContainer::MpegPs: return "mpeg";
    case VideoContainer::Asf: return "asf";
    case VideoContainer::Mp3: return "mp3";
    case VideoContainer::Flac: return "flac";
    case VideoContainer::Wav: return "wav";
    case VideoContainer::Adts: return "aac";
    case VideoContainer::Ogg: return "ogg";
    case VideoContainer::Aiff: return "aiff";
    case VideoContainer::Ape: return "ape";
    case VideoContainer::Mxf: return "mxf";
    case VideoContainer::RealMedia: return "rm";
    case VideoContainer::Dv: return "dv";
    case VideoContainer::MpegVideo: return "mpegvideo";
    case VideoContainer::H264: return "h264";
    case VideoContainer::Hevc: return "hevc";
#if defined(QDNX_HLS)
    case VideoContainer::Hls: return "hls";
#endif
    case VideoContainer::Unknown: return nullptr;
    }
    return nullptr;
}

const char* videoContainerName(VideoContainer container) {
    switch (container) {
    case VideoContainer::Mov: return "MP4 / MOV";
    case VideoContainer::Matroska: return "MKV / WebM";
    case VideoContainer::MpegTs: return "MPEG-TS";
    case VideoContainer::Avi: return "AVI";
    case VideoContainer::Flv: return "FLV";
    case VideoContainer::MpegPs: return "MPEG-PS";
    case VideoContainer::Asf: return "ASF / WMV";
    case VideoContainer::Mp3: return "MP3";
    case VideoContainer::Flac: return "FLAC";
    case VideoContainer::Wav: return "WAVE";
    case VideoContainer::Adts: return "AAC / ADTS";
    case VideoContainer::Ogg: return "Ogg";
    case VideoContainer::Aiff: return "AIFF";
    case VideoContainer::Ape: return "APE";
    case VideoContainer::Mxf: return "MXF";
    case VideoContainer::RealMedia: return "RealMedia";
    case VideoContainer::Dv: return "DV";
    case VideoContainer::MpegVideo: return "MPEG Video";
    case VideoContainer::H264: return "H.264 ES";
    case VideoContainer::Hevc: return "HEVC ES";
#if defined(QDNX_HLS)
    case VideoContainer::Hls: return "HLS / MPEG-TS";
#endif
    case VideoContainer::Unknown: return "未知";
    }
    return "未知";
}

ResultOf<PreviewData> textPreview(std::string_view contents, bool truncated) {
    if (contents.size() > TextLimit) return {{}, {Error::PreviewLimit}};
    PreviewData result;
    result.kind = PreviewKind::Text;
    result.truncated = truncated;
    if (contents.substr(0, 3) == "\xef\xbb\xbf") contents.remove_prefix(3);
    std::string row;
    int width = 0;
    constexpr int wrapAt = 1080;
    const auto line = [&] {
        result.lines.push_back(std::move(row));
        row.clear();
        width = 0;
    };
    while (!contents.empty()) {
        if (contents.front() == '\r' || contents.front() == '\n') {
            const bool crlf = contents.substr(0, 2) == "\r\n";
            contents.remove_prefix(crlf ? 2 : 1);
            line();
            continue;
        }
        const auto ch = cloud::utf8(contents);
        if (ch.value == 0 || (ch.value == 0xfffd && ch.length == 1)) {
            if (truncated && partialUtf8Tail(contents)) break;
            return {{}, {Error::TextEncoding}};
        }
        // Use a conservative width, so the renderer does not hide any text behind an ellipsis.
        // Large whitespace-only files are bounded by the same byte cap.
        const int advance = ch.value == '\t' ? 48 : ch.value == ' ' ? 12 : 22;
        if (width + advance > wrapAt) line();
        if (ch.value == '\t') row.append(4, ' ');
        else if (ch.value < 0x20 || (ch.value >= 0x7f && ch.value < 0xa0)) row += ' ';
        else row.append(contents.data(), ch.length);
        width += advance;
        contents.remove_prefix(ch.length);
    }
    if (!row.empty()) line();
    return {std::move(result), {}};
}

ResultOf<PreviewData> loadPreview(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                 TextPage page, PreviewLoad* progress) {
    const auto kind = previewKind(entry);
    if (kind != PreviewKind::Image && kind != PreviewKind::Text) return {{}, {Error::PreviewFormat}};
    const auto tryCloudThumb = [&]() -> ResultOf<PreviewData> {
        if (entry.thumbnail.empty() || cancel.load()) return {{}, {Error::PreviewLimit}};
        if (progress) progress->stage(PreviewPhase::Parse);
        auto thumb = client.fetchAvatar(entry.thumbnail, cancel, 8 * 1024 * 1024);
        if (!thumb) return {{}, thumb.error};
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (progress) progress->stage(PreviewPhase::Render);
        return imagePreview(thumb.value, &cancel);
    };
    if (kind == PreviewKind::Image && entry.size && *entry.size > MaxImageBytes) {
        if (!entry.thumbnail.empty()) {
            auto fallback = tryCloudThumb();
            if (fallback || fallback.error.kind == Error::Cancelled) return fallback;
        }
        return {{}, {Error::PreviewLimit}};
    }
    if (!page.file) {
        if (page.offset) return {{}, {Error::Changed}};
        auto file = client.openRemote(entry, cancel);
        if (!file) return {{}, file.error};
        page.file = std::make_shared<RemoteFile>(std::move(file.value));
    }
    const auto size = page.file->size();
    if (page.offset > size || (kind == PreviewKind::Image && page.offset)) return {{}, {Error::Changed}};
    if (kind == PreviewKind::Image) {
        if (size > MaxImageBytes) {
            if (!entry.thumbnail.empty()) {
                auto fallback = tryCloudThumb();
                if (fallback || fallback.error.kind == Error::Cancelled) return fallback;
            }
            return {{}, {Error::PreviewLimit}};
        }
        if (progress) progress->plan(size);
        std::vector<std::uint8_t> imageBytes;
        imageBytes.reserve(static_cast<std::size_t>(size));
        for (std::uint64_t offset = 0; offset < size;) {
            const auto chunk = static_cast<std::size_t>(std::min<std::uint64_t>(size - offset, MaxRead));
            auto part = client.readRemote(*page.file, offset, chunk, cancel, nullptr, progress);
            if (!part) return {{}, part.error};
            if (cancel.load()) return {{}, {Error::Cancelled}};
            if (offset == 0 && size <= MaxRead) {
                imageBytes = std::move(part.value);
            } else {
                imageBytes.insert(imageBytes.end(), part.value.begin(), part.value.end());
            }
            offset += chunk;
        }
        if (progress) progress->stage(PreviewPhase::Render);
        auto decoded = imagePreview(imageBytes, &cancel);
        if (!decoded && decoded.error.kind != Error::Cancelled && !entry.thumbnail.empty() && !cancel.load()) {
            auto fallback = tryCloudThumb();
            if (fallback || fallback.error.kind == Error::Cancelled) return fallback;
        }
        return decoded;
    }
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(size - page.offset, TextLimit));
    if (progress) progress->plan(count);
    auto body = client.readRemote(*page.file, page.offset, count, cancel, nullptr, progress);
    if (!body) return {{}, body.error};
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (progress) progress->stage(PreviewPhase::Render);
    auto contents = body.value.empty() ? std::string_view{} :
        std::string_view(reinterpret_cast<const char*>(body.value.data()), body.value.size());
    if (page.offset + contents.size() < size) {
        // Prefer a physical line break nearby. Otherwise keep a partial UTF-8
        // scalar or trailing CR for the next chunk. The next page rereads only these bytes.
        const auto line = contents.rfind('\n');
        if (line != contents.npos && line >= contents.size() * 3 / 4) contents = contents.substr(0, line + 1);
        else if (contents.back() == '\r') contents.remove_suffix(1);
        else for (std::size_t tail = 1; tail <= 3 && tail <= contents.size(); ++tail) {
            if (partialUtf8Tail(contents.substr(contents.size() - tail))) {
                contents.remove_suffix(tail);
                break;
            }
        }
    }
    const bool more = page.offset + contents.size() < size;
    auto result = textPreview(contents, false);
    if (result) {
        result.value.truncated = more;
        result.value.next = more ? page.offset + contents.size() : 0;
        result.value.text = std::move(page);
    }
    return result;
}

ResultOf<PreparedVideo> prepareVideo(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                   PlaybackRequest request) {
    const auto kind = previewKind(entry);
    const auto ext = extension(entry.name);
    const bool audio = kind == PreviewKind::Audio;
    const auto named = !playable(kind) ? VideoContainer::Unknown : audio ? audioByExtension(ext) : byExtension(ext);
    if (named == VideoContainer::Unknown) return {{}, {Error::PreviewFormat}};
    if (!request.started) request.started = clockUs();
    if (!request.io) request.io = std::make_shared<PlaybackIo>();
    request.io->stage(PlaybackStage::Authorize);
    auto started = clockUs();
    auto file = client.openRemote(entry, cancel);
    request.io->authorization(clockUs() - started);
    if (!file) return {{}, file.error};
    if (file.value.size() < 8) {
        request.io->stage(PlaybackStage::Container);
        return {{}, {Error::VideoFormat}};
    }
    if (request.mode == PlaybackMode::Wiliwili) {
        // libmpv probes the bytes it needs. Do not fetch a startup block or
        // populate a separate cache before calling loadfile.
        request.io->stage(PlaybackStage::Container);
        PreparedVideo source;
        source.file = std::move(file.value);
        source.request = std::move(request);
        source.container = named;
        source.audioOnly = audio;
        return {std::move(source), {}};
    }
    request.io->stage(PlaybackStage::Read);
    started = clockUs();
    const auto prime = firstReadBytes(request.mode);
    auto prefix = client.readRemote(file.value, 0, prime, cancel, request.io.get());
    // Preserve the old complete-response case for tiny files only. Never turn a refused
    // partial range on a large video into a whole-file transfer.
    if (!prefix && prefix.error.kind == Error::NoRange && file.value.size() > prime &&
        file.value.size() <= StreamBlock)
        prefix = client.readRemote(file.value, 0, StreamBlock, cancel, request.io.get());
    request.io->prefix(clockUs() - started, prefix ? prefix.value.size() : 0);
    if (!prefix) return {{}, prefix.error};
    // Prefer a recognized header over the suffix. Both stay on the standalone demuxer
    // allowlist so a renamed playlist never enables external network or file loads.
    request.io->stage(PlaybackStage::Container);
    const auto detected = byHeader(prefix.value);
    PreparedVideo prepared;
    prepared.file = std::move(file.value);
    prepared.first = std::move(prefix.value);
    prepared.request = std::move(request);
    prepared.container = detected == VideoContainer::Unknown ? named : detected;
    prepared.audioOnly = audio;
    return {std::move(prepared), {}};
}

#if defined(QDNX_HLS)
ResultOf<PreparedVideo> prepareHlsVideo(Client& client, const Entry& entry, HlsQuality quality, double position,
                                      const std::atomic_bool& cancel, PlaybackRequest request, double originalDuration) {
    if (previewKind(entry) != PreviewKind::Video || quality.grade == HlsGrade::Original)
        return {{}, {Error::PreviewFormat}};
    if (!request.started) request.started = clockUs();
    if (!request.io) request.io = std::make_shared<PlaybackIo>();
    request.io->stage(PlaybackStage::Authorize);
    const auto started = clockUs();
    auto playlist = client.openHls(entry.id, quality, position, cancel);
    request.io->authorization(clockUs() - started);
    if (!playlist) return {{}, playlist.error};
    if (!hlsFullLength(originalDuration, playlist.value->durationUs)) return {{}, {Error::Restricted}};
    request.io->stage(PlaybackStage::Container);
    PreparedVideo prepared;
    prepared.request = std::move(request);
    prepared.container = VideoContainer::Hls;
    prepared.hls = std::move(playlist.value);
    return {std::move(prepared), {}};
}
#endif

RemoteStream::RemoteStream(Client& client, PreparedVideo video)
    : client_(client), file_(std::move(video.file)), io_(std::move(video.request.io)) {
    pullOnly_ = video.request.mode == PlaybackMode::Wiliwili;
    if (pullOnly_) return;
    if (video.request.mode == PlaybackMode::Reference) window_ = std::move(video.first);
    else prefix_ = std::move(video.first);
}

std::int64_t RemoteStream::seek(std::int64_t offset) {
    if (offset < 0 || static_cast<std::uint64_t>(offset) > file_.size()) return -1;
    position_ = static_cast<std::uint64_t>(offset);
    return offset;
}

std::int64_t RemoteStream::read(char* out, std::uint64_t count, const std::atomic_bool& cancel) {
    if (cancel.load()) { error_ = {Error::Cancelled}; return -1; }
    if (error_) return -1;
    if (position_ == file_.size() || count == 0) return 0;
    if (pullOnly_) {
        const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(count, MaxRead));
        auto bytes = client_.readRemote(file_, position_, wanted, cancel, io_.get());
        if (!bytes) { error_ = bytes.error; return -1; }
        const auto amount = bytes.value.size();
        std::memcpy(out, bytes.value.data(), amount);
        position_ += amount;
        return static_cast<std::int64_t>(amount);
    }
    if (position_ < prefix_.size()) {
        const auto amount = static_cast<std::size_t>(std::min<std::uint64_t>(count, prefix_.size() - position_));
        std::memcpy(out, prefix_.data() + static_cast<std::size_t>(position_), amount);
        position_ += amount;
        return static_cast<std::int64_t>(amount);
    }
    if (position_ < first_ || position_ - first_ >= window_.size()) {
        const auto aligned = position_ - position_ % StreamBlock;
        const auto base = std::max<std::uint64_t>(aligned, prefix_.size());
        const auto length = static_cast<std::size_t>(aligned + StreamBlock - base);
        const auto started = io_ ? clockUs() : 0;
        auto next = client_.readRemote(file_, base, length, cancel, io_.get());
        if (io_) io_->miss(clockUs() - started);
        if (!next) { error_ = next.error; return -1; }
        first_ = base;
        window_ = std::move(next.value);
    }
    const auto offset = static_cast<std::size_t>(position_ - first_);
    const auto amount = static_cast<std::size_t>(std::min<std::uint64_t>(count, window_.size() - offset));
    std::memcpy(out, window_.data() + offset, amount);
    position_ += amount;
    return static_cast<std::int64_t>(amount);
}

}
