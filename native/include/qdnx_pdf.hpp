#pragma once

#include <algorithm>
#include <memory>

#include "qdnx_layout.hpp"

namespace qdnx {

class PdfDocument;
struct PdfRequest {
    std::shared_ptr<PdfDocument> document;
    int page = 0;
};

struct PdfPageInfo {
    PdfRequest request;
    int count = 0;
};

inline constexpr int PdfZoomLevels[]{100, 125, 150, 200, 250, 300};
inline constexpr int PdfMaxZoom = 5;

struct PdfCamera {
    int level = 0, x = 0, y = 0;
    int percent() const { return PdfZoomLevels[std::clamp(level, 0, PdfMaxZoom)]; }
};

inline Box pdfPaper(int w, int h, const PdfCamera& camera) {
    constexpr auto view = layout::PdfViewport;
    if (w <= 0 || h <= 0) return {view.x, view.y, 0, 0};
    const auto scale = std::min(static_cast<double>(view.w - 12) / w,
                                static_cast<double>(view.h - 12) / h) * camera.percent() / 100.;
    const int width = std::max(1, static_cast<int>(w * scale + .5));
    const int height = std::max(1, static_cast<int>(h * scale + .5));
    const int maxX = std::max(0, (width - view.w + 1) / 2), maxY = std::max(0, (height - view.h + 1) / 2);
    return {view.middle() - width / 2 + std::clamp(camera.x, -maxX, maxX),
            view.y + (view.h - height) / 2 + std::clamp(camera.y, -maxY, maxY), width, height};
}

inline void clampPdfPan(int w, int h, PdfCamera& camera) {
    const auto center = pdfPaper(w, h, {camera.level});
    const auto paper = pdfPaper(w, h, camera);
    camera.x = paper.x - center.x;
    camera.y = paper.y - center.y;
}

}
