#include "qdnx_media.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>

#if defined(__SWITCH__)
#include <cerrno>
#include <switch.h>
#include <sys/reent.h>
#include <sys/types.h>
#undef quad
#endif
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#if defined(__SWITCH__)
// Newlib exposes getentropy(), but libnx does not supply this reentrant hook.
// Use the same OS-seeded ChaCha generator as the native application.
extern "C" int _getentropy_r(struct _reent* context, void* buffer, std::size_t size) {
    if (size > 256 || (!buffer && size)) {
        _REENT_ERRNO(context) = EIO;
        return -1;
    }
    if (size) randomGet(buffer, size);
    return 0;
}
#endif

namespace qdnx {
namespace {

constexpr std::size_t Chunk = 128 * 1024, Slots = 6;
constexpr std::size_t ReadBudget = 24 * 1024 * 1024, HeapBudget = 48 * 1024 * 1024;
constexpr unsigned StoreBudget = 12 * 1024 * 1024;
constexpr int MaxAxis = 2048;
constexpr int MaxPages = 100000;

// Fitz's store is a soft cache limit, not a cap on decoded pixels and temporary
// allocations. This allocator bounds all Fitz-owned allocations in the session.
struct Heap {
    struct alignas(std::max_align_t) Block { std::size_t size; };
    std::size_t used = 0;
    bool denied = false;

    static bool fits(Heap& heap, std::size_t base, std::size_t bytes) {
        if (bytes > HeapBudget - base || HeapBudget - base - bytes < sizeof(Block)) {
            heap.denied = true;
            return false;
        }
        return true;
    }

    static void* alloc(void* p, std::size_t bytes) {
        auto& heap = *static_cast<Heap*>(p);
        if (!fits(heap, heap.used, bytes)) return nullptr;
        auto* block = static_cast<Block*>(std::malloc(bytes + sizeof(Block)));
        if (!block) { heap.denied = true; return nullptr; }
        block->size = bytes;
        heap.used += bytes + sizeof(Block);
        return block + 1;
    }

    static void free(void* p, void* address) {
        if (!address) return;
        auto* block = static_cast<Block*>(address) - 1;
        static_cast<Heap*>(p)->used -= block->size + sizeof(Block);
        std::free(block);
    }

    static void* resize(void* p, void* address, std::size_t bytes) {
        if (!address) return alloc(p, bytes);
        if (!bytes) { free(p, address); return nullptr; }
        auto& heap = *static_cast<Heap*>(p);
        auto* block = static_cast<Block*>(address) - 1;
        const auto base = heap.used - block->size - sizeof(Block);
        if (!fits(heap, base, bytes)) return nullptr;
        auto* next = static_cast<Block*>(std::realloc(block, bytes + sizeof(Block)));
        if (!next) { heap.denied = true; return nullptr; }
        next->size = bytes;
        heap.used = base + bytes + sizeof(Block);
        return next + 1;
    }
};

struct HttpBytes {
    struct Block {
        std::uint64_t start = 0, last = 0;
        std::vector<std::uint8_t> data;
    };
    Client& client;
    RemoteFile file;
    std::array<Block, Slots> cache{};
    const std::atomic_bool* cancel = nullptr;
    PreviewLoad* progress = nullptr;
    Problem failure;
    std::size_t downloaded = 0;
    std::uint64_t counter = 0;
    unsigned char empty = 0;

    HttpBytes(Client& client, RemoteFile file) : client(client), file(std::move(file)) {}

    bool stopped() const { return cancel && cancel->load(); }

    Block* resolve(std::uint64_t pos) try {
        if (stopped()) { failure = {Error::Cancelled}; return nullptr; }
        if (!cancel || failure || pos >= file.size()) return nullptr;
        const auto start = pos - pos % Chunk;
        Block* least = &cache.front();
        for (auto& current : cache) {
            if (!current.data.empty() && current.start == start) {
                current.last = ++counter;
                return &current;
            }
            if (current.last < least->last) least = &current;
        }
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(Chunk, file.size() - start));
        if (count > ReadBudget - downloaded) { failure = {Error::PdfLimit}; return nullptr; }
        // No fz_throw in this C++ scope. Release the Result and its RAII members
        // normally before returning to the C callback that may longjmp.
        auto bytes = client.readRemote(file, start, count, *cancel, nullptr, progress);
        if (!bytes) { failure = bytes.error; return nullptr; }
        downloaded += bytes.value.size();
        least->data = std::move(bytes.value);
        least->start = start;
        least->last = ++counter;
        return least;
    } catch (const std::bad_alloc&) {
        failure = {Error::PdfLimit};
        return nullptr;
    }

    static int read(fz_context* ctx, fz_stream* stream, std::size_t) {
        auto& self = *static_cast<HttpBytes*>(stream->state);
        auto* block = self.resolve(static_cast<std::uint64_t>(stream->pos));
        if (self.failure) fz_throw(ctx, FZ_ERROR_SYSTEM, "PDF byte range read failed");
        if (!block) return EOF;
        const auto skip = static_cast<std::size_t>(static_cast<std::uint64_t>(stream->pos) - block->start);
        stream->rp = block->data.data() + skip;
        stream->wp = block->data.data() + block->data.size();
        stream->pos = static_cast<std::int64_t>(block->start + block->data.size());
        return *stream->rp++;
    }

    static void seek(fz_context* ctx, fz_stream* stream, std::int64_t offset, int origin) {
        auto& self = *static_cast<HttpBytes*>(stream->state);
        const auto size = static_cast<std::int64_t>(self.file.size());
        const auto base = origin == SEEK_END ? size : origin == SEEK_CUR ? fz_tell(ctx, stream) : 0;
        if ((origin != SEEK_END && origin != SEEK_CUR && origin != SEEK_SET) ||
            base < 0 || base > size || offset < -base || offset > size - base)
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "PDF seek outside source");
        stream->pos = base + offset;
        stream->rp = stream->wp = &self.empty;
    }
};

void discardMessage(void*, const char*) {}

}

class PdfDocument {
public:
    PdfDocument(Client& client, RemoteFile file) : bytes_(client, std::move(file)) {}
    ~PdfDocument() {
        resetParser();
        fz_drop_context(ctx_);
    }

    ResultOf<PreviewData> render(int number, const std::atomic_bool& cancel, PreviewLoad* progress) {
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (!ctx_) {
            alloc_ = {&heap_, Heap::alloc, Heap::resize, Heap::free};
            ctx_ = fz_new_context(&alloc_, nullptr, StoreBudget);
            if (!ctx_) return {{}, {Error::PdfLimit}};
            fz_set_error_callback(ctx_, discardMessage, nullptr);
            fz_set_warning_callback(ctx_, discardMessage, nullptr);
        }
        bytes_.cancel = &cancel;
        bytes_.progress = progress;
        bytes_.failure = {};
        bytes_.downloaded = 0;
        heap_.denied = false;
        auto result = draw(number);
        bytes_.cancel = nullptr;
        bytes_.progress = nullptr;
        if (cancel.load()) result.error = {Error::Cancelled};
        else if (bytes_.failure) result.error = bytes_.failure;
        if (result.error) {
            // A network error or cancelled repair can leave Fitz's reader at EOF.
            // A retry uses a fresh parser, still backed by the same validated file.
            resetParser();
            return {{}, result.error};
        }
        return result;
    }

private:
    HttpBytes bytes_;
    Heap heap_;
    fz_alloc_context alloc_{};
    fz_context* ctx_ = nullptr;
    pdf_document* doc_ = nullptr;
    int pages_ = 0;

    void resetParser() {
        if (!doc_) return;
        pdf_drop_document(ctx_, doc_);
        doc_ = nullptr;
        pages_ = 0;
        fz_empty_store(ctx_);
    }

    Problem exception() const {
        const auto code = fz_caught(ctx_);
        fz_report_error(ctx_); // callback discards raw diagnostics
        return {heap_.denied || code == FZ_ERROR_LIMIT ? Error::PdfLimit : Error::PdfFormat};
    }

    ResultOf<PreviewData> draw(int number) {
        fz_stream* stream = nullptr;
        fz_page* page = nullptr;
        fz_pixmap* pix = nullptr;
        fz_device* device = nullptr;
        Problem problem;
        fz_var(stream); fz_var(page); fz_var(pix); fz_var(device); fz_var(problem);
        if (bytes_.progress) bytes_.progress->stage(PreviewPhase::Parse);
        fz_try(ctx_) {
            if (!doc_) {
                stream = fz_new_stream(ctx_, &bytes_, HttpBytes::read, nullptr);
                stream->seek = HttpBytes::seek;
                stream->rp = stream->wp = &bytes_.empty;
                doc_ = pdf_open_document_with_stream(ctx_, stream);
                if (pdf_needs_password(ctx_, doc_)) problem = {Error::PdfPassword};
                else pages_ = pdf_count_pages(ctx_, doc_);
            }
            if (bytes_.stopped()) problem = {Error::Cancelled};
            if (!problem && (pages_ > MaxPages || number < 0 || number >= pages_))
                problem = {pages_ > MaxPages ? Error::PdfLimit : Error::PdfFormat};
            if (!problem) {
                page = fz_load_page(ctx_, reinterpret_cast<fz_document*>(doc_), number);
                const auto extent = fz_bound_page(ctx_, page);
                const float width = extent.x1 - extent.x0, height = extent.y1 - extent.y0;
                if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(extent.x0) ||
                    !std::isfinite(extent.y0) || width < .01f || height < .01f || width > 200000.f || height > 200000.f)
                    fz_throw(ctx_, FZ_ERROR_LIMIT, "PDF page dimensions exceed the preview limit");
                const float fit = std::min((layout::PdfViewport.w - 12.f) / width, (layout::PdfViewport.h - 12.f) / height);
                const float scale = std::min(fit * 3.f, static_cast<float>(MaxAxis) / std::max(width, height));
                const int w = std::clamp(static_cast<int>(std::ceil(width * scale)), 1, MaxAxis);
                const int h = std::clamp(static_cast<int>(std::ceil(height * scale)), 1, MaxAxis);
                const fz_matrix transform{scale, 0, 0, scale, -extent.x0 * scale, -extent.y0 * scale};
                if (bytes_.stopped()) problem = {Error::Cancelled};
                else {
                    if (bytes_.progress) bytes_.progress->stage(PreviewPhase::Render);
                    pix = fz_new_pixmap_with_bbox(ctx_, fz_device_rgb(ctx_), {0, 0, w, h}, nullptr, 0);
                    fz_clear_pixmap_with_value(ctx_, pix, 255);
                    device = fz_new_draw_device(ctx_, fz_identity, pix);
                    // Static page contents only: no JavaScript, interactive annotation or external link actions.
                    fz_run_page_contents(ctx_, page, device, transform, nullptr);
                    fz_close_device(ctx_, device);
                }
            }
        }
        fz_always(ctx_) {
            fz_drop_device(ctx_, device);
            fz_drop_page(ctx_, page);
            fz_drop_stream(ctx_, stream);
        }
        fz_catch(ctx_) { problem = exception(); }

        PreviewData data;
        if (!problem && !bytes_.failure && !bytes_.stopped() && pix) {
            const int w = fz_pixmap_width(ctx_, pix), h = fz_pixmap_height(ctx_, pix);
            const auto* rgb = fz_pixmap_samples(ctx_, pix);
            const int stride = fz_pixmap_stride(ctx_, pix);
            if (w < 1 || h < 1 || w > MaxAxis || h > MaxAxis || !rgb || stride < w * 3 ||
                fz_pixmap_components(ctx_, pix) != 3) problem = {Error::PdfFormat};
            else {
                data.kind = PreviewKind::Pdf;
                data.pdf.count = pages_;
                data.pdf.request.page = number;
                data.image.width = w;
                data.image.height = h;
                try { data.image.rgba.resize(static_cast<std::size_t>(w) * h); }
                catch (const std::bad_alloc&) { problem = {Error::PdfLimit}; }
                for (int y = 0; y < h && !problem; ++y) {
                    if (bytes_.stopped()) { problem = {Error::Cancelled}; break; }
                    const auto* src = rgb + static_cast<std::size_t>(stride) * y;
                    auto* dst = data.image.rgba.data() + static_cast<std::size_t>(w) * y;
                    for (int x = 0; x < w; ++x, src += 3)
                        dst[x] = 0xff000000u | (static_cast<unsigned>(src[2]) << 16) |
                                   (static_cast<unsigned>(src[1]) << 8) | src[0];
                }
            }
        }
        fz_drop_pixmap(ctx_, pix);
        return {std::move(data), problem};
    }
};

ResultOf<PreviewData> loadPdf(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                             PdfRequest request, PreviewLoad* progress) {
    if (previewKind(entry) != PreviewKind::Pdf) return {{}, {Error::PreviewFormat}};
    if (!request.document) {
        auto file = client.openRemote(entry, cancel);
        if (!file) return {{}, file.error};
        if (file.value.size() < 8) return {{}, {Error::PdfFormat}};
        if (file.value.size() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return {{}, {Error::PdfLimit}};
        try { request.document = std::make_shared<PdfDocument>(client, std::move(file.value)); }
        catch (const std::bad_alloc&) { return {{}, {Error::PdfLimit}}; }
    }
    auto result = request.document->render(request.page, cancel, progress);
    if (result) result.value.pdf.request.document = std::move(request.document);
    return result;
}

}
