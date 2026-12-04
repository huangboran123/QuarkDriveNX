#pragma once

#include "qdnx_media.hpp"

namespace qdnx {

enum class FileArt { Stamp, Picture, Video, Audio, Folder };

struct FileAppearance {
    const char* label;
    const char* stamp;
    std::uint32_t color, fill;
    FileArt drawing = FileArt::Stamp;
};

// Both native screens use the original Quark-inspired category colors and badges.
inline FileAppearance fileAppearance(const Entry& file) {
    if (file.folder) return {"文件夹", "", 0x56a7e6, 0xaad9fc, FileArt::Folder};
    const auto dot = file.name.find_last_of('.');
    auto type = dot == std::string::npos ? std::string{} : file.name.substr(dot + 1);
    for (auto& ch : type) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 'a' - 'A');
    if (type == "pdf") return {"文档", "PDF", 0xd14945, 0xffe8e7};
    if (type == "jpg" || type == "jpeg" || type == "png" || type == "gif" ||
        type == "webp" || type == "heic" || type == "avif")
        return {"图片", "", 0x126c73, 0xe0f4ef, FileArt::Picture};
    const auto kind = previewKind(file);
    if (kind == PreviewKind::Video)
        return {"视频", "", 0x6352be, 0xeeeaff, FileArt::Video};
    if (kind == PreviewKind::Audio)
        return {"音频", "", 0x166dc6, 0xe4f0fe, FileArt::Audio};
    if (type == "zip" || type == "rar" || type == "7z" || type == "gz" || type == "tar")
        return {"压缩包", "ZIP", 0x946011, 0xfff0d4};
    if (kind == PreviewKind::Text || type == "doc" || type == "docx" ||
        type == "ppt" || type == "pptx" || type == "xlsx")
        return {"文档", "DOC", 0x3261ce, 0xe6eeff};
    return {"文件", "", 0x627087, 0xecf1f8};
}

}
