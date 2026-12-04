#include "qdnx_media.hpp"

#include <algorithm>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 16384
#ifdef QDNX_BOREALIS
// NanoVG includes its own stb_image implementation.
#define STB_IMAGE_STATIC
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#if defined(__has_include)
#if __has_include(<webp/decode.h>)
#define QDNX_HAVE_WEBP 1
#include <webp/decode.h>
#endif
#if __has_include(<jpeglib.h>)
#define QDNX_HAVE_LIBJPEG 1
extern "C" {
#include <jpeglib.h>
#if __has_include(<jmemcust.h>)
#define QDNX_HAVE_MUPDF_JMEMCUST 1
typedef void* backing_store_ptr;
#include <jmemcust.h>
#endif
}
#endif
#if __has_include(<png.h>)
#define QDNX_HAVE_LIBPNG 1
#include <png.h>
#endif
#endif

#if defined(QDNX_HAVE_MUPDF_JMEMCUST)
extern "C" {
static void* qdnxJpegAlloc(j_common_ptr, size_t size) {
    return std::malloc(size);
}
static void qdnxJpegFree(j_common_ptr, void* object, size_t) {
    std::free(object);
}
}
#endif

namespace qdnx {
namespace {

constexpr int MaxStreamDim = 24000;
constexpr std::int64_t MaxStreamPixels = 200'000'000;
constexpr std::int64_t MaxFallbackPixels = 36'000'000;

struct PixelsDelete {
    void operator()(unsigned char* pixels) const { stbi_image_free(pixels); }
};

bool streamDimensionsFit(int w, int h) {
    return w > 0 && h > 0 && w <= MaxStreamDim && h <= MaxStreamDim &&
           static_cast<std::int64_t>(w) * h <= MaxStreamPixels;
}

bool fallbackDimensionsFit(int w, int h) {
    return w > 0 && h > 0 && w <= STBI_MAX_DIMENSIONS && h <= STBI_MAX_DIMENSIONS &&
           static_cast<std::int64_t>(w) * h <= MaxFallbackPixels;
}

std::uint32_t matteRgba(unsigned r, unsigned g, unsigned b, unsigned a) {
    constexpr unsigned white = 255;
    const unsigned outR = (r * a + white * (255 - a) + 127) / 255;
    const unsigned outG = (g * a + white * (255 - a) + 127) / 255;
    const unsigned outB = (b * a + white * (255 - a) + 127) / 255;
    return 0xff000000u | (outR & 0xffu) | ((outG & 0xffu) << 8) | ((outB & 0xffu) << 16);
}

std::uint32_t packRgb(unsigned r, unsigned g, unsigned b) {
    return 0xff000000u | (r & 0xffu) | ((g & 0xffu) << 8) | ((b & 0xffu) << 16);
}

void computePreviewSize(int origW, int origH, int orientation, int& rawOutW, int& rawOutH) {
    const bool swapAxes = orientation >= 5 && orientation <= 8;
    const int dispW = swapAxes ? origH : origW;
    const int dispH = swapAxes ? origW : origH;
    const double scale = std::min({1., static_cast<double>(ImageWidth) / dispW,
                                       static_cast<double>(ImageHeight) / dispH});
    const int outDispW = std::max(1, static_cast<int>(dispW * scale));
    const int outDispH = std::max(1, static_cast<int>(dispH * scale));
    rawOutW = swapAxes ? outDispH : outDispW;
    rawOutH = swapAxes ? outDispW : outDispH;
}

// Parse JPEG EXIF Orientation (1..8) without decoding the image.
int jpegExifOrientation(const std::uint8_t* data, std::size_t len) {
    if (len < 12 || data[0] != 0xff || data[1] != 0xd8) return 1;
    std::size_t pos = 2;
    while (pos + 4 <= len) {
        if (data[pos] != 0xff) break;
        while (pos < len && data[pos] == 0xff) ++pos;
        if (pos >= len) break;
        const std::uint8_t marker = data[pos++];
        if (marker == 0xd9 || marker == 0xda) break; // EOI or SOS
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
        if (pos + 2 > len) break;
        const std::size_t segLen = (static_cast<std::size_t>(data[pos]) << 8) | data[pos + 1];
        if (segLen < 2 || pos + segLen > len) break;
        if (marker == 0xe1 && segLen >= 16 && std::memcmp(data + pos + 2, "Exif\0\0", 6) == 0) {
            const std::uint8_t* tiff = data + pos + 8;
            const std::size_t tiffLen = segLen - 8;
            if (tiffLen < 8) return 1;
            const bool le = tiff[0] == 'I' && tiff[1] == 'I';
            const bool be = tiff[0] == 'M' && tiff[1] == 'M';
            if (!le && !be) return 1;
            const auto rd16 = [tiff, le](std::size_t off) -> std::uint16_t {
                return le ? static_cast<std::uint16_t>(tiff[off] | (tiff[off + 1] << 8))
                          : static_cast<std::uint16_t>((tiff[off] << 8) | tiff[off + 1]);
            };
            const auto rd32 = [tiff, le](std::size_t off) -> std::uint32_t {
                return le ? (static_cast<std::uint32_t>(tiff[off]) |
                             (static_cast<std::uint32_t>(tiff[off + 1]) << 8) |
                             (static_cast<std::uint32_t>(tiff[off + 2]) << 16) |
                             (static_cast<std::uint32_t>(tiff[off + 3]) << 24))
                          : ((static_cast<std::uint32_t>(tiff[off]) << 24) |
                             (static_cast<std::uint32_t>(tiff[off + 1]) << 16) |
                             (static_cast<std::uint32_t>(tiff[off + 2]) << 8) |
                             static_cast<std::uint32_t>(tiff[off + 3]));
            };
            if (rd16(2) != 42) return 1;
            const std::size_t ifd = rd32(4);
            if (ifd + 2 > tiffLen) return 1;
            const std::size_t count = rd16(ifd);
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t entry = ifd + 2 + i * 12;
                if (entry + 12 > tiffLen) break;
                if (rd16(entry) == 0x0112 && rd16(entry + 2) == 3 && rd32(entry + 4) == 1) {
                    const int val = static_cast<int>(rd16(entry + 8));
                    return (val >= 1 && val <= 8) ? val : 1;
                }
            }
            return 1;
        }
        pos += segLen;
    }
    return 1;
}

void applyOrientation(ImageData& img, int orientation) {
    if (orientation <= 1 || orientation > 8 || img.width <= 0 || img.height <= 0) return;
    const int w = img.width, h = img.height;
    const bool swapAxes = orientation >= 5;
    const int nw = swapAxes ? h : w;
    const int nh = swapAxes ? w : h;
    std::vector<std::uint32_t> out(static_cast<std::size_t>(nw) * static_cast<std::size_t>(nh));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int dx = x, dy = y;
            switch (orientation) {
            case 2: dx = w - 1 - x; dy = y; break;
            case 3: dx = w - 1 - x; dy = h - 1 - y; break;
            case 4: dx = x; dy = h - 1 - y; break;
            case 5: dx = y; dy = x; break;
            case 6: dx = h - 1 - y; dy = x; break;
            case 7: dx = h - 1 - y; dy = w - 1 - x; break;
            case 8: dx = y; dy = w - 1 - x; break;
            default: break;
            }
            out[static_cast<std::size_t>(dy) * static_cast<std::size_t>(nw) + static_cast<std::size_t>(dx)] =
                img.rgba[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
        }
    }
    img.width = nw;
    img.height = nh;
    if (swapAxes) std::swap(img.originalWidth, img.originalHeight);
    img.rgba = std::move(out);
}

// Single-row streaming box downsampler: O(dstW) working RAM regardless of source megapixels.
class RowDownsampler {
public:
    void init(int srcW, int srcH, int dstW, int dstH, std::vector<std::uint32_t>& target) {
        srcW_ = srcW;
        srcH_ = srcH;
        dstW_ = dstW;
        dstH_ = dstH;
        target_ = &target;
        target.assign(static_cast<std::size_t>(dstW) * static_cast<std::size_t>(dstH), 0xffffffffu);
        r_.assign(static_cast<std::size_t>(dstW), 0);
        g_.assign(static_cast<std::size_t>(dstW), 0);
        b_.assign(static_cast<std::size_t>(dstW), 0);
        a_.assign(static_cast<std::size_t>(dstW), 0);
        cnt_.assign(static_cast<std::size_t>(dstW), 0);
        curOutY_ = 0;
        hasData_ = false;
    }

    void pushRgbRow(int sy, const unsigned char* row, int strideBytes) {
        advanceToRow(sy);
        if (dstW_ == srcW_) {
            for (int x = 0; x < dstW_; ++x) {
                const auto* px = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(strideBytes);
                r_[static_cast<std::size_t>(x)] += px[0];
                g_[static_cast<std::size_t>(x)] += px[1];
                b_[static_cast<std::size_t>(x)] += px[2];
                a_[static_cast<std::size_t>(x)] += 255;
                ++cnt_[static_cast<std::size_t>(x)];
            }
        } else {
            for (int x = 0; x < srcW_; ++x) {
                const std::size_t ox = static_cast<std::size_t>((static_cast<std::int64_t>(x) * dstW_) / srcW_);
                const auto* px = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(strideBytes);
                r_[ox] += px[0];
                g_[ox] += px[1];
                b_[ox] += px[2];
                a_[ox] += 255;
                ++cnt_[ox];
            }
        }
        hasData_ = true;
    }

    void pushRgbaRow(int sy, const unsigned char* row) {
        advanceToRow(sy);
        if (dstW_ == srcW_) {
            for (int x = 0; x < dstW_; ++x) {
                const auto* px = row + static_cast<std::size_t>(x) * 4u;
                const std::uint64_t a = px[3];
                const unsigned mr = static_cast<unsigned>((px[0] * a + 255u * (255u - a) + 127u) / 255u);
                const unsigned mg = static_cast<unsigned>((px[1] * a + 255u * (255u - a) + 127u) / 255u);
                const unsigned mb = static_cast<unsigned>((px[2] * a + 255u * (255u - a) + 127u) / 255u);
                r_[static_cast<std::size_t>(x)] += mr;
                g_[static_cast<std::size_t>(x)] += mg;
                b_[static_cast<std::size_t>(x)] += mb;
                a_[static_cast<std::size_t>(x)] += 255;
                ++cnt_[static_cast<std::size_t>(x)];
            }
        } else {
            for (int x = 0; x < srcW_; ++x) {
                const std::size_t ox = static_cast<std::size_t>((static_cast<std::int64_t>(x) * dstW_) / srcW_);
                const auto* px = row + static_cast<std::size_t>(x) * 4u;
                const std::uint64_t a = px[3];
                const unsigned mr = static_cast<unsigned>((px[0] * a + 255u * (255u - a) + 127u) / 255u);
                const unsigned mg = static_cast<unsigned>((px[1] * a + 255u * (255u - a) + 127u) / 255u);
                const unsigned mb = static_cast<unsigned>((px[2] * a + 255u * (255u - a) + 127u) / 255u);
                r_[ox] += mr;
                g_[ox] += mg;
                b_[ox] += mb;
                a_[ox] += 255;
                ++cnt_[ox];
            }
        }
        hasData_ = true;
    }

    void finish() {
        if (hasData_ && curOutY_ < dstH_) {
            flushRow(curOutY_);
            for (int y = curOutY_ + 1; y < dstH_; ++y) {
                const auto* prev = target_->data() + static_cast<std::size_t>(curOutY_) * static_cast<std::size_t>(dstW_);
                auto* dst = target_->data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(dstW_);
                std::memcpy(dst, prev, static_cast<std::size_t>(dstW_) * sizeof(std::uint32_t));
            }
        }
    }

private:
    int rowStart(int oy) const {
        return static_cast<int>((static_cast<std::int64_t>(oy) * srcH_) / dstH_);
    }

    void advanceToRow(int sy) {
        while (curOutY_ + 1 < dstH_ && sy >= rowStart(curOutY_ + 1)) {
            if (hasData_) {
                flushRow(curOutY_);
                std::fill(r_.begin(), r_.end(), 0);
                std::fill(g_.begin(), g_.end(), 0);
                std::fill(b_.begin(), b_.end(), 0);
                std::fill(a_.begin(), a_.end(), 0);
                std::fill(cnt_.begin(), cnt_.end(), 0);
                hasData_ = false;
            }
            ++curOutY_;
        }
    }

    void flushRow(int oy) {
        auto* dst = target_->data() + static_cast<std::size_t>(oy) * static_cast<std::size_t>(dstW_);
        std::uint32_t last = 0xffffffffu;
        for (int x = 0; x < dstW_; ++x) {
            const auto i = static_cast<std::size_t>(x);
            if (cnt_[i] > 0) {
                const unsigned rr = static_cast<unsigned>((r_[i] + cnt_[i] / 2) / cnt_[i]);
                const unsigned gg = static_cast<unsigned>((g_[i] + cnt_[i] / 2) / cnt_[i]);
                const unsigned bb = static_cast<unsigned>((b_[i] + cnt_[i] / 2) / cnt_[i]);
                last = packRgb(rr, gg, bb);
            }
            dst[i] = last;
        }
    }

    int srcW_ = 0, srcH_ = 0, dstW_ = 0, dstH_ = 0, curOutY_ = 0;
    bool hasData_ = false;
    std::vector<std::uint32_t>* target_ = nullptr;
    std::vector<std::uint64_t> r_, g_, b_, a_, cnt_;
};

#if defined(QDNX_HAVE_LIBJPEG)
struct JpegErr {
    jpeg_error_mgr pub;
    jmp_buf env;
};

void jpegErrorExit(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErr*>(cinfo->err);
    std::longjmp(err->env, 1);
}

void jpegEmitSilent(j_common_ptr, int) {}

struct JpegWork {
    std::vector<unsigned char> scanline;
    std::vector<unsigned char> rgbRow;
    RowDownsampler ds;
    ImageData image;
};

bool decodeJpegStreaming(const std::vector<std::uint8_t>& contents, JpegWork& work, Error& failKind,
                         const std::atomic_bool* cancel = nullptr) {
    failKind = Error::PreviewFormat;
    if (cancel && cancel->load()) {
        failKind = Error::Cancelled;
        return false;
    }
    const int orientation = jpegExifOrientation(contents.data(), contents.size());
    jpeg_decompress_struct cinfo{};
    JpegErr jerr{};
#if defined(QDNX_HAVE_MUPDF_JMEMCUST)
    // MuPDF's static libjpeg links jmemcust.o, which requires client_data to hold
    // an initialized jpeg_cust_mem_data table before jpeg_create_decompress().
    jpeg_cust_mem_data custMem{};
    if (!jpeg_cust_mem_init(&custMem, nullptr, nullptr, nullptr, nullptr,
                            qdnxJpegAlloc, qdnxJpegFree, qdnxJpegAlloc, qdnxJpegFree, nullptr)) {
        return false;
    }
    cinfo.client_data = &custMem;
#endif
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegErrorExit;
    jerr.pub.emit_message = jpegEmitSilent;
    if (setjmp(jerr.env) != 0) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, contents.data(), static_cast<unsigned long>(contents.size()));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    const int origW = static_cast<int>(cinfo.image_width);
    const int origH = static_cast<int>(cinfo.image_height);
    if (!streamDimensionsFit(origW, origH)) {
        failKind = Error::PreviewLimit;
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    int rawOutW = 0, rawOutH = 0;
    computePreviewSize(origW, origH, orientation, rawOutW, rawOutH);

    // Choose largest power-of-two DCT downscale that keeps decoded image >= preview target.
    unsigned denom = 1;
    for (unsigned cand : {8U, 4U, 2U}) {
        if (origW / static_cast<int>(cand) >= rawOutW && origH / static_cast<int>(cand) >= rawOutH) {
            denom = cand;
            break;
        }
    }
    cinfo.scale_num = 1;
    cinfo.scale_denom = denom;
    cinfo.dct_method = JDCT_IFAST;
    if (cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK) {
        cinfo.out_color_space = JCS_CMYK;
    } else {
        cinfo.out_color_space = JCS_RGB;
    }

    jpeg_start_decompress(&cinfo);
    const int decW = static_cast<int>(cinfo.output_width);
    const int decH = static_cast<int>(cinfo.output_height);
    const int comps = static_cast<int>(cinfo.output_components);
    if (decW <= 0 || decH <= 0 || (comps != 3 && comps != 4)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    work.image.originalWidth = origW;
    work.image.originalHeight = origH;
    work.image.width = std::min(rawOutW, decW);
    work.image.height = std::min(rawOutH, decH);
    work.scanline.resize(static_cast<std::size_t>(decW) * static_cast<std::size_t>(comps));
    if (comps == 4) work.rgbRow.resize(static_cast<std::size_t>(decW) * 3u);
    work.ds.init(decW, decH, work.image.width, work.image.height, work.image.rgba);

    while (cinfo.output_scanline < cinfo.output_height) {
        const int sy = static_cast<int>(cinfo.output_scanline);
        if ((sy & 15) == 0 && cancel && cancel->load()) {
            failKind = Error::Cancelled;
            jpeg_destroy_decompress(&cinfo);
            return false;
        }
        JSAMPROW ptr = work.scanline.data();
        if (jpeg_read_scanlines(&cinfo, &ptr, 1) == 0) break;
        if (comps == 3) {
            work.ds.pushRgbRow(sy, work.scanline.data(), 3);
        } else {
            // Adobe CMYK / YCCK JPEG convention: 255 = no ink, 0 = full ink.
            for (int x = 0; x < decW; ++x) {
                const auto* p = work.scanline.data() + static_cast<std::size_t>(x) * 4u;
                const unsigned k = p[3];
                work.rgbRow[static_cast<std::size_t>(x) * 3u + 0u] = static_cast<unsigned char>((p[0] * k + 127u) / 255u);
                work.rgbRow[static_cast<std::size_t>(x) * 3u + 1u] = static_cast<unsigned char>((p[1] * k + 127u) / 255u);
                work.rgbRow[static_cast<std::size_t>(x) * 3u + 2u] = static_cast<unsigned char>((p[2] * k + 127u) / 255u);
            }
            work.ds.pushRgbRow(sy, work.rgbRow.data(), 3);
        }
    }
    work.ds.finish();
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    if (cancel && cancel->load()) {
        failKind = Error::Cancelled;
        return false;
    }
    applyOrientation(work.image, orientation);
    return true;
}
#endif

#if defined(QDNX_HAVE_LIBPNG)
struct PngMemReader {
    const std::uint8_t* data;
    std::size_t size;
    std::size_t offset;
};

void pngReadMem(png_structp png, png_bytep out, png_size_t len) {
    auto* r = static_cast<PngMemReader*>(png_get_io_ptr(png));
    if (!r || len > r->size - r->offset) png_error(png, "eof");
    std::memcpy(out, r->data + r->offset, len);
    r->offset += len;
}

void pngSilentWarn(png_structp, png_const_charp) {}

struct PngWork {
    std::vector<unsigned char> row;
    RowDownsampler ds;
    ImageData image;
};

bool decodePngStreaming(const std::vector<std::uint8_t>& contents, PngWork& work, Error& failKind, bool& interlaced,
                        const std::atomic_bool* cancel = nullptr) {
    failKind = Error::PreviewFormat;
    interlaced = false;
    if (cancel && cancel->load()) {
        failKind = Error::Cancelled;
        return false;
    }
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, pngSilentWarn);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        return false;
    }
    PngMemReader reader{contents.data(), contents.size(), 0};
    if (setjmp(png_jmpbuf(png)) != 0) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    png_set_read_fn(png, &reader, pngReadMem);
    png_read_info(png, info);

    const png_uint_32 pw = png_get_image_width(png, info);
    const png_uint_32 ph = png_get_image_height(png, info);
    if (pw > static_cast<png_uint_32>(MaxStreamDim) || ph > static_cast<png_uint_32>(MaxStreamDim) ||
        !streamDimensionsFit(static_cast<int>(pw), static_cast<int>(ph))) {
        failKind = Error::PreviewLimit;
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    if (png_get_interlace_type(png, info) != PNG_INTERLACE_NONE) {
        interlaced = true;
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }

    const int bitDepth = png_get_bit_depth(png, info);
    const int colorType = png_get_color_type(png, info);
    if (bitDepth == 16) png_set_strip_16(png);
    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xff, PNG_FILLER_AFTER);
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    png_read_update_info(png, info);

    const int origW = static_cast<int>(pw);
    const int origH = static_cast<int>(ph);
    int outW = 0, outH = 0;
    computePreviewSize(origW, origH, 1, outW, outH);

    work.image.originalWidth = origW;
    work.image.originalHeight = origH;
    work.image.width = outW;
    work.image.height = outH;
    work.row.resize(png_get_rowbytes(png, info));
    if (work.row.size() < static_cast<std::size_t>(origW) * 4u) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    work.ds.init(origW, origH, outW, outH, work.image.rgba);
    for (int y = 0; y < origH; ++y) {
        if ((y & 15) == 0 && cancel && cancel->load()) {
            failKind = Error::Cancelled;
            png_destroy_read_struct(&png, &info, nullptr);
            return false;
        }
        png_read_row(png, work.row.data(), nullptr);
        work.ds.pushRgbaRow(y, work.row.data());
    }
    work.ds.finish();
    png_read_end(png, nullptr);
    png_destroy_read_struct(&png, &info, nullptr);
    if (cancel && cancel->load()) {
        failKind = Error::Cancelled;
        return false;
    }
    return true;
}
#endif

#if defined(QDNX_HAVE_WEBP)
ResultOf<PreviewData> decodeWebpPreview(const std::vector<std::uint8_t>& contents) {
    int origW = 0, origH = 0;
    if (!WebPGetInfo(contents.data(), contents.size(), &origW, &origH)) return {{}, {Error::PreviewFormat}};
    if (!streamDimensionsFit(origW, origH)) return {{}, {Error::PreviewLimit}};
    int outW = 0, outH = 0;
    computePreviewSize(origW, origH, 1, outW, outH);

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) return {{}, {Error::PreviewFormat}};
    config.output.colorspace = MODE_RGBA;
    if (outW < origW || outH < origH) {
        config.options.use_scaling = 1;
        config.options.scaled_width = outW;
        config.options.scaled_height = outH;
    }
    const VP8StatusCode status = WebPDecode(contents.data(), contents.size(), &config);
    if (status != VP8_STATUS_OK || !config.output.u.RGBA.rgba || config.output.width <= 0 || config.output.height <= 0) {
        WebPFreeDecBuffer(&config.output);
        return {{}, {Error::PreviewFormat}};
    }
    PreviewData result;
    result.kind = PreviewKind::Image;
    auto& image = result.image;
    image.originalWidth = origW;
    image.originalHeight = origH;
    image.width = config.output.width;
    image.height = config.output.height;
    image.rgba.resize(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height));
    const auto* base = config.output.u.RGBA.rgba;
    const int stride = config.output.u.RGBA.stride;
    for (int y = 0; y < image.height; ++y) {
        const auto* row = base + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        for (int x = 0; x < image.width; ++x) {
            const auto* px = row + static_cast<std::size_t>(x) * 4u;
            image.rgba[static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)] =
                matteRgba(px[0], px[1], px[2], px[3]);
        }
    }
    WebPFreeDecBuffer(&config.output);
    return {std::move(result), {}};
}
#endif

} // namespace

ResultOf<PreviewData> imagePreview(const std::vector<std::uint8_t>& contents, const std::atomic_bool* cancel) {
    if (cancel && cancel->load()) return {{}, {Error::Cancelled}};
    if (contents.size() > MaxImageBytes) return {{}, {Error::PreviewLimit}};
    if (contents.size() < 8) return {{}, {Error::PreviewFormat}};

    const bool isJpeg = contents[0] == 0xff && contents[1] == 0xd8 && contents[2] == 0xff;
    const bool isPng = std::memcmp(contents.data(), "\x89PNG\r\n\x1a\n", 8) == 0;
    const bool isWebp = contents.size() >= 12 && std::memcmp(contents.data(), "RIFF", 4) == 0 &&
                        std::memcmp(contents.data() + 8, "WEBP", 4) == 0;

#if defined(QDNX_HAVE_WEBP)
    if (isWebp) return decodeWebpPreview(contents);
#else
    if (isWebp) return {{}, {Error::PreviewFormat}};
#endif

#if defined(QDNX_HAVE_LIBJPEG)
    if (isJpeg) {
        JpegWork work;
        Error failKind = Error::PreviewFormat;
        if (decodeJpegStreaming(contents, work, failKind, cancel)) {
            PreviewData result;
            result.kind = PreviewKind::Image;
            result.image = std::move(work.image);
            return {std::move(result), {}};
        }
        if (failKind == Error::Cancelled) return {{}, {Error::Cancelled}};
        if (failKind == Error::PreviewLimit) return {{}, {Error::PreviewLimit}};
        // Fall through to stb_image only if libjpeg rejected an unusual stream.
    }
#endif

#if defined(QDNX_HAVE_LIBPNG)
    if (isPng) {
        PngWork work;
        Error failKind = Error::PreviewFormat;
        bool interlaced = false;
        if (decodePngStreaming(contents, work, failKind, interlaced, cancel)) {
            PreviewData result;
            result.kind = PreviewKind::Image;
            result.image = std::move(work.image);
            return {std::move(result), {}};
        }
        if (failKind == Error::Cancelled) return {{}, {Error::Cancelled}};
        if (failKind == Error::PreviewLimit) return {{}, {Error::PreviewLimit}};
        if (!interlaced) return {{}, {Error::PreviewFormat}};
    }
#endif
    (void)isPng;

    if (cancel && cancel->load()) return {{}, {Error::Cancelled}};
    const int orientation = isJpeg ? jpegExifOrientation(contents.data(), contents.size()) : 1;
    const auto bytes = static_cast<int>(contents.size());
    int w = 0, h = 0, channels = 0;
    if (!stbi_info_from_memory(contents.data(), bytes, &w, &h, &channels))
        return {{}, {Error::PreviewFormat}};
    if (!fallbackDimensionsFit(w, h)) return {{}, {Error::PreviewLimit}};
    const std::unique_ptr<unsigned char, PixelsDelete> decoded(
        stbi_load_from_memory(contents.data(), bytes, &w, &h, &channels, 4));
    if (!decoded || !fallbackDimensionsFit(w, h)) return {{}, {Error::PreviewFormat}};
    if (cancel && cancel->load()) return {{}, {Error::Cancelled}};

    int rawOutW = 0, rawOutH = 0;
    computePreviewSize(w, h, orientation, rawOutW, rawOutH);

    PreviewData result;
    result.kind = PreviewKind::Image;
    auto& image = result.image;
    image.originalWidth = w;
    image.originalHeight = h;
    image.width = rawOutW;
    image.height = rawOutH;
    RowDownsampler ds;
    ds.init(w, h, rawOutW, rawOutH, image.rgba);
    const auto* p = decoded.get();
    for (int y = 0; y < h; ++y) {
        if ((y & 31) == 0 && cancel && cancel->load()) return {{}, {Error::Cancelled}};
        ds.pushRgbaRow(y, p + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u);
    }
    ds.finish();
    if (cancel && cancel->load()) return {{}, {Error::Cancelled}};
    applyOrientation(image, orientation);
    return {std::move(result), {}};
}

AvatarImage decodeAvatar(const std::vector<std::uint8_t>& contents, int targetSize) {
    constexpr std::size_t MaxAvatarBytes = 2 * 1024 * 1024;
    if (contents.size() < 12 || contents.size() > MaxAvatarBytes) return {};

    int w = 0, h = 0;
    const unsigned char* src = nullptr;
    std::unique_ptr<unsigned char, PixelsDelete> stbiPixels;
#if defined(QDNX_HAVE_LIBJPEG)
    JpegWork jpegWork;
#endif
#if defined(QDNX_HAVE_WEBP)
    struct WebpDelete {
        void operator()(unsigned char* p) const { WebPFree(p); }
    };
    std::unique_ptr<unsigned char, WebpDelete> webpPixels;
    const bool isWebp = std::memcmp(contents.data(), "RIFF", 4) == 0 &&
                        std::memcmp(contents.data() + 8, "WEBP", 4) == 0;
    if (isWebp) {
        if (!WebPGetInfo(contents.data(), contents.size(), &w, &h) || !fallbackDimensionsFit(w, h)) return {};
        webpPixels.reset(WebPDecodeRGBA(contents.data(), contents.size(), &w, &h));
        if (!webpPixels || !fallbackDimensionsFit(w, h)) return {};
        src = webpPixels.get();
    }
#endif
    if (!src) {
        const auto bytes = static_cast<int>(contents.size());
        int channels = 0;
        if (stbi_info_from_memory(contents.data(), bytes, &w, &h, &channels) && fallbackDimensionsFit(w, h)) {
            stbiPixels.reset(stbi_load_from_memory(contents.data(), bytes, &w, &h, &channels, 4));
            if (stbiPixels && fallbackDimensionsFit(w, h)) src = stbiPixels.get();
        }
    }
#if defined(QDNX_HAVE_LIBJPEG)
    if (!src && contents[0] == 0xff && contents[1] == 0xd8 && contents[2] == 0xff) {
        Error failKind = Error::PreviewFormat;
        if (decodeJpegStreaming(contents, jpegWork, failKind) &&
            jpegWork.image.width > 0 && jpegWork.image.height > 0 && !jpegWork.image.rgba.empty()) {
            w = jpegWork.image.width;
            h = jpegWork.image.height;
            src = reinterpret_cast<const unsigned char*>(jpegWork.image.rgba.data());
        }
    }
#endif
    if (!src) return {};

    const int side = std::min(w, h);
    const int x0 = (w - side) / 2;
    const int y0 = (h - side) / 2;
    const int cap = std::clamp(targetSize, 16, 256);
    const int out = std::min(side, cap);

    AvatarImage result;
    result.width = out;
    result.height = out;
    result.rgba.resize(static_cast<std::size_t>(out) * static_cast<std::size_t>(out) * 4u);

    for (int oy = 0; oy < out; ++oy) {
        const int sy0 = y0 + static_cast<int>((static_cast<std::int64_t>(oy) * side) / out);
        const int sy1 = std::max(sy0 + 1, y0 + static_cast<int>((static_cast<std::int64_t>(oy + 1) * side) / out));
        for (int ox = 0; ox < out; ++ox) {
            const int sx0 = x0 + static_cast<int>((static_cast<std::int64_t>(ox) * side) / out);
            const int sx1 = std::max(sx0 + 1, x0 + static_cast<int>((static_cast<std::int64_t>(ox + 1) * side) / out));
            std::uint64_t sumR = 0, sumG = 0, sumB = 0, sumA = 0, count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const auto* row = src + static_cast<std::size_t>(sy) * static_cast<std::size_t>(w) * 4u;
                for (int sx = sx0; sx < sx1; ++sx) {
                    const auto* px = row + static_cast<std::size_t>(sx) * 4u;
                    const std::uint64_t a = px[3];
                    sumR += static_cast<std::uint64_t>(px[0]) * a;
                    sumG += static_cast<std::uint64_t>(px[1]) * a;
                    sumB += static_cast<std::uint64_t>(px[2]) * a;
                    sumA += a;
                    ++count;
                }
            }
            auto* dst = result.rgba.data() +
                        (static_cast<std::size_t>(oy) * static_cast<std::size_t>(out) + static_cast<std::size_t>(ox)) * 4u;
            if (sumA > 0 && count > 0) {
                dst[0] = static_cast<std::uint8_t>((sumR + sumA / 2) / sumA);
                dst[1] = static_cast<std::uint8_t>((sumG + sumA / 2) / sumA);
                dst[2] = static_cast<std::uint8_t>((sumB + sumA / 2) / sumA);
                dst[3] = static_cast<std::uint8_t>((sumA + count / 2) / count);
            } else {
                dst[0] = dst[1] = dst[2] = dst[3] = 0;
            }
        }
    }

    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](std::uint8_t b) {
        hash ^= b;
        hash *= 1099511628211ULL;
    };
    mix(static_cast<std::uint8_t>(out & 0xff));
    mix(static_cast<std::uint8_t>((out >> 8) & 0xff));
    for (const std::uint8_t b : result.rgba) mix(b);
    result.generation = hash ? hash : 1ULL;
    return result;
}

RecentCoverImage decodeCover(const std::vector<std::uint8_t>& contents, std::string_view fid,
                             int targetW, int targetH) {
    constexpr std::size_t MaxCoverBytes = 4 * 1024 * 1024;
    if (contents.size() < 12 || contents.size() > MaxCoverBytes) return {};

    const int outW = std::clamp(targetW, 64, 480);
    const int outH = std::clamp(targetH, 36, 270);

    int w = 0, h = 0;
    const unsigned char* src = nullptr;
    std::unique_ptr<unsigned char, PixelsDelete> stbiPixels;
#if defined(QDNX_HAVE_LIBJPEG)
    JpegWork jpegWork;
#endif
#if defined(QDNX_HAVE_WEBP)
    struct WebpDelete {
        void operator()(unsigned char* p) const { WebPFree(p); }
    };
    std::unique_ptr<unsigned char, WebpDelete> webpPixels;
    const bool isWebp = std::memcmp(contents.data(), "RIFF", 4) == 0 &&
                        std::memcmp(contents.data() + 8, "WEBP", 4) == 0;
    if (isWebp) {
        if (!WebPGetInfo(contents.data(), contents.size(), &w, &h) || !fallbackDimensionsFit(w, h)) return {};
        webpPixels.reset(WebPDecodeRGBA(contents.data(), contents.size(), &w, &h));
        if (!webpPixels || !fallbackDimensionsFit(w, h)) return {};
        src = webpPixels.get();
    }
#endif
    if (!src) {
        const auto bytes = static_cast<int>(contents.size());
        int channels = 0;
        if (stbi_info_from_memory(contents.data(), bytes, &w, &h, &channels) && fallbackDimensionsFit(w, h)) {
            stbiPixels.reset(stbi_load_from_memory(contents.data(), bytes, &w, &h, &channels, 4));
            if (stbiPixels && fallbackDimensionsFit(w, h)) src = stbiPixels.get();
        }
    }
#if defined(QDNX_HAVE_LIBJPEG)
    if (!src && contents[0] == 0xff && contents[1] == 0xd8 && contents[2] == 0xff) {
        Error failKind = Error::PreviewFormat;
        if (decodeJpegStreaming(contents, jpegWork, failKind) &&
            jpegWork.image.width > 0 && jpegWork.image.height > 0 && !jpegWork.image.rgba.empty()) {
            w = jpegWork.image.width;
            h = jpegWork.image.height;
            src = reinterpret_cast<const unsigned char*>(jpegWork.image.rgba.data());
        }
    }
#endif
    if (!src) return {};

    RecentCoverImage result;
    result.fid.assign(fid);
    result.width = outW;
    result.height = outH;
    result.rgba.resize(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH) * 4u);

    // Fill with dark matte background for pillarboxed portrait videos (matches official Quark PC cards).
    for (std::size_t i = 0; i < result.rgba.size(); i += 4) {
        result.rgba[i + 0] = 17;
        result.rgba[i + 1] = 21;
        result.rgba[i + 2] = 29;
        result.rgba[i + 3] = 255;
    }

    int dstX0 = 0, dstY0 = 0, dstW = outW, dstH = outH;
    int cropX0 = 0, cropY0 = 0, cropW = w, cropH = h;
    if (h > w) {
        // Portrait thumbnail: fit height and center horizontally with dark side matte.
        dstW = std::clamp(static_cast<int>((static_cast<std::int64_t>(outH) * w + h / 2) / h), 1, outW);
        dstX0 = (outW - dstW) / 2;
    } else {
        // Landscape thumbnail: center-crop to exact 16:9 cover fill.
        const std::int64_t lhs = static_cast<std::int64_t>(w) * outH;
        const std::int64_t rhs = static_cast<std::int64_t>(h) * outW;
        if (lhs > rhs) {
            cropW = std::clamp(static_cast<int>((static_cast<std::int64_t>(h) * outW + outH / 2) / outH), 1, w);
            cropX0 = (w - cropW) / 2;
        } else if (rhs > lhs) {
            cropH = std::clamp(static_cast<int>((static_cast<std::int64_t>(w) * outH + outW / 2) / outW), 1, h);
            cropY0 = (h - cropH) / 2;
        }
    }

    for (int oy = 0; oy < dstH; ++oy) {
        const int sy0 = cropY0 + static_cast<int>((static_cast<std::int64_t>(oy) * cropH) / dstH);
        const int sy1 = std::min(cropY0 + cropH,
                                 std::max(sy0 + 1, cropY0 + static_cast<int>((static_cast<std::int64_t>(oy + 1) * cropH) / dstH)));
        for (int ox = 0; ox < dstW; ++ox) {
            const int sx0 = cropX0 + static_cast<int>((static_cast<std::int64_t>(ox) * cropW) / dstW);
            const int sx1 = std::min(cropX0 + cropW,
                                     std::max(sx0 + 1, cropX0 + static_cast<int>((static_cast<std::int64_t>(ox + 1) * cropW) / dstW)));
            std::uint64_t sumR = 0, sumG = 0, sumB = 0, count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const auto* row = src + static_cast<std::size_t>(sy) * static_cast<std::size_t>(w) * 4u;
                for (int sx = sx0; sx < sx1; ++sx) {
                    const auto* px = row + static_cast<std::size_t>(sx) * 4u;
                    const unsigned a = px[3];
                    sumR += (static_cast<std::uint64_t>(px[0]) * a + 17ULL * (255U - a)) / 255U;
                    sumG += (static_cast<std::uint64_t>(px[1]) * a + 21ULL * (255U - a)) / 255U;
                    sumB += (static_cast<std::uint64_t>(px[2]) * a + 29ULL * (255U - a)) / 255U;
                    ++count;
                }
            }
            if (count > 0) {
                auto* dst = result.rgba.data() +
                            (static_cast<std::size_t>(dstY0 + oy) * static_cast<std::size_t>(outW) +
                             static_cast<std::size_t>(dstX0 + ox)) * 4u;
                dst[0] = static_cast<std::uint8_t>((sumR + count / 2) / count);
                dst[1] = static_cast<std::uint8_t>((sumG + count / 2) / count);
                dst[2] = static_cast<std::uint8_t>((sumB + count / 2) / count);
                dst[3] = 255;
            }
        }
    }

    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](std::uint8_t b) {
        hash ^= b;
        hash *= 1099511628211ULL;
    };
    for (const char ch : fid) mix(static_cast<std::uint8_t>(ch));
    mix(static_cast<std::uint8_t>(outW & 0xff));
    mix(static_cast<std::uint8_t>(outH & 0xff));
    for (std::size_t i = 0; i < result.rgba.size(); i += 16) mix(result.rgba[i]);
    result.generation = hash ? hash : 1ULL;
    return result;
}

} // namespace qdnx
