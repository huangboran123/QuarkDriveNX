#pragma once

#include "qdnx_client.hpp"
#include "qdnx_office.hpp"
#include "qdnx_pdf.hpp"

namespace qdnx {

enum class PreviewKind { None, Video, Image, Text, Audio, Pdf, Docx, Xlsx, Pptx };
constexpr bool isOffice(PreviewKind k) { return k == PreviewKind::Docx || k == PreviewKind::Xlsx || k == PreviewKind::Pptx; }
constexpr bool isTextView(PreviewKind k) { return k == PreviewKind::Text || isOffice(k); }
enum class VideoContainer { Unknown, Mov, Matroska, MpegTs, Avi, Flv, MpegPs, Asf, Mp3, Flac, Wav, Adts, Ogg, Aiff, Ape,
                            Mxf, RealMedia, Dv, MpegVideo, H264, Hevc
#if defined(QDNX_HLS)
                            , Hls
#endif
};
inline constexpr std::size_t TextLimit = 256 * 1024;
inline constexpr std::size_t MaxImageBytes = 64 * 1024 * 1024;
inline constexpr int ImageWidth = 1120, ImageHeight = 510;
inline constexpr int TextRows = 21;

struct ImageData {
    int width = 0, height = 0, originalWidth = 0, originalHeight = 0;
    std::vector<std::uint32_t> rgba;
};

struct TextPage {
    std::shared_ptr<RemoteFile> file;
    std::uint64_t offset = 0;
};

struct PreviewData {
    PreviewKind kind = PreviewKind::None;
    ImageData image;
    std::vector<std::string> lines;
    bool truncated = false;
    TextPage text;
    std::uint64_t next = 0;
    PdfPageInfo pdf;
    OfficePageInfo office;
};

#if defined(QDNX_OFFICE)
ResultOf<PreviewData> loadOffice(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                 OfficeRequest request = {}, PreviewLoad* progress = nullptr);
#endif

#if defined(QDNX_PDF)
ResultOf<PreviewData> loadPdf(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                              PdfRequest request = {}, PreviewLoad* progress = nullptr);
#endif

struct PreparedVideo {
    RemoteFile file;
    std::vector<std::uint8_t> first;
    PlaybackRequest request;
    VideoContainer container = VideoContainer::Unknown;
    bool audioOnly = false;
#if defined(QDNX_HLS)
    std::unique_ptr<HlsPlaylist> hls;
#endif
};

PreviewKind previewKind(const Entry& entry);
inline bool playable(PreviewKind kind) { return kind == PreviewKind::Video || kind == PreviewKind::Audio; }
const char* videoDemuxer(VideoContainer container);
const char* videoContainerName(VideoContainer container);
ResultOf<PreviewData> textPreview(std::string_view contents, bool truncated);
ResultOf<PreviewData> imagePreview(const std::vector<std::uint8_t>& contents,
                                   const std::atomic_bool* cancel = nullptr);
AvatarImage decodeAvatar(const std::vector<std::uint8_t>& contents, int targetSize = 128);
RecentCoverImage decodeCover(const std::vector<std::uint8_t>& contents, std::string_view fid,
                             int targetW = 320, int targetH = 180);
ResultOf<PreviewData> loadPreview(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                  TextPage page = {}, PreviewLoad* progress = nullptr);
ResultOf<PreparedVideo> prepareVideo(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                   PlaybackRequest request = {});
#if defined(QDNX_HLS)
ResultOf<PreparedVideo> prepareHlsVideo(Client& client, const Entry& entry, HlsQuality quality, double position,
                                      const std::atomic_bool& cancel, PlaybackRequest request = {},
                                      double originalDuration = 0.);
#endif

// Wili mode is only a verified byte source. The prior modes retain their
// bounded window and optional startup prefix for backwards-compatible tests.
class RemoteStream {
public:
    RemoteStream(Client& client, PreparedVideo video);
    std::int64_t size() const { return static_cast<std::int64_t>(file_.size()); }
    std::int64_t seek(std::int64_t offset);
    std::int64_t read(char* out, std::uint64_t count, const std::atomic_bool& cancel);
    Problem error() const { return error_; }

private:
    Client& client_;
    RemoteFile file_;
    std::shared_ptr<PlaybackIo> io_;
    std::vector<std::uint8_t> prefix_, window_;
    std::uint64_t position_ = 0, first_ = 0;
    bool pullOnly_ = false;
    Problem error_;
};

}
