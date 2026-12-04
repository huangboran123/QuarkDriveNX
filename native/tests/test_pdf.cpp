#include "memory_origin.hpp"
#include "qdnx_input.hpp"

#include <array>
#include <iomanip>
#include <sstream>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

using namespace qdnx;
using C = TouchCommand;
using namespace std::chrono_literals;

// Real vector pages and xref table. Unreferenced padding separates real objects
// so opening/turning pages must skip gaps rather than download the entire file.
std::string fixture(std::size_t padding) {
    std::array<std::size_t, 8> offsets{};
    std::string doc = "%PDF-1.5\n";
    const auto obj = [&](int i, std::string data) {
        offsets[i] = doc.size();
        doc += std::to_string(i) + " 0 obj\n" + std::move(data) + "\nendobj\n";
    };
    const auto stream = [&](int i, std::string ops) {
        const auto size = ops.size();
        obj(i, "<< /Length " + std::to_string(size) + " >>\nstream\n" + std::move(ops) + "\nendstream");
    };
    obj(1, "<< /Type /Catalog /Pages 2 0 R >>");
    obj(2, "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>");
    obj(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] /Resources << >> /Contents 5 0 R >>");
    obj(4, "<< /Type /Page /Parent 2 0 R /MediaBox [40 50 340 250] /Rotate 90 /Resources << >> /Contents 6 0 R >>");
    stream(5, "1 0 0 rg 0 0 200 300 re f");
    stream(7, std::string(padding, ' '));
    stream(6, "q 300 0 0 200 40 50 cm BI /W 1 /H 1 /BPC 8 /CS /RGB /F /AHx ID 0000FF> EI Q");
    std::ostringstream idx;
    idx << "xref\n0 8\n0000000000 65535 f \n";
    for (std::size_t i = 1; i < offsets.size(); ++i)
        idx << std::setw(10) << std::setfill('0') << offsets[i] << " 00000 n \n";
    idx << "trailer\n<< /Size 8 /Root 1 0 R >>\nstartxref\n" << doc.size() << "\n%%EOF\n";
    return doc + idx.str();
}

std::vector<std::uint8_t> protectedFixture(const std::string& original) {
    auto* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    REQUIRE(ctx);
    auto* input = fz_open_memory(ctx, reinterpret_cast<const unsigned char*>(original.data()), original.size());
    auto* doc = pdf_open_document_with_stream(ctx, input);
    auto* buffer = fz_new_buffer(ctx, 1024);
    auto* output = fz_new_output_with_buffer(ctx, buffer);
    auto options = pdf_default_write_options;
    options.do_encrypt = PDF_ENCRYPT_AES_128;
    std::snprintf(options.upwd_utf8, sizeof(options.upwd_utf8), "%s", "fixture-only");
    pdf_write_document(ctx, doc, output, &options);
    fz_close_output(ctx, output);
    unsigned char* bytes = nullptr;
    const auto size = fz_buffer_storage(ctx, buffer, &bytes);
    std::vector<std::uint8_t> result(bytes, bytes + size);
    fz_drop_output(ctx, output);
    fz_drop_buffer(ctx, buffer);
    pdf_drop_document(ctx, doc);
    fz_drop_stream(ctx, input);
    fz_drop_context(ctx);
    return result;
}

int main() {
    MemoryOrigin origin;
    Client client(origin, requestId);
    const auto doc = fixture(16 * 1024 * 1024);
    origin.file.assign(doc.begin(), doc.end());
    const Entry entry{"test-file", "大文件.PDF", origin.file.size(), false};
    std::atomic_bool cancel{false};
    PreviewLoad progress;
    progress.reset();
    auto a = loadPdf(client, entry, cancel, {}, &progress);
    const auto loaded = progress.snapshot();
    REQUIRE(loaded.bytes == origin.received && loaded.bytes > 0 && !loaded.reading && loaded.percent() == -1);
    REQUIRE(a && a.value.kind == PreviewKind::Pdf && a.value.pdf.count == 2 && a.value.pdf.request.page == 0);
    REQUIRE(origin.received < 512 * 1024 && origin.reads >= 2 && origin.links == 1);
    REQUIRE(a.value.image.width > 1000 && a.value.image.height > 1400 && a.value.image.height <= 2048);
    REQUIRE(a.value.image.rgba[a.value.image.rgba.size() / 2] == 0xff0000ffu);
    auto b = loadPdf(client, entry, cancel, {a.value.pdf.request.document, 1});
    REQUIRE(b && b.value.pdf.request.page == 1 && b.value.pdf.count == 2 && origin.links == 1);
    REQUIRE(b.value.image.height > b.value.image.width); // page rotation is respected
    REQUIRE(b.value.image.rgba[b.value.image.rgba.size() / 2] == 0xffff0000u);
    const auto reads = origin.reads.load();
    REQUIRE(loadPdf(client, entry, cancel, {a.value.pdf.request.document, 0}));
    REQUIRE(origin.reads == reads && origin.received < 512 * 1024);

    origin.mode = MemoryOrigin::Reply::Whole;
    REQUIRE(loadPdf(client, entry, cancel).error.kind == Error::NoRange);
    origin.mode = MemoryOrigin::Reply::BadRange;
    REQUIRE(loadPdf(client, entry, cancel).error.kind == Error::Changed);
    origin.mode = MemoryOrigin::Reply::Range;
    origin.firstByteDelay = 80ms;
    std::thread interruption([&] { std::this_thread::sleep_for(20ms); cancel.store(true); });
    auto interrupted = loadPdf(client, entry, cancel);
    interruption.join();
    REQUIRE(interrupted.error.kind == Error::Cancelled);
    cancel = false;
    origin.firstByteDelay = {};
    origin.file = protectedFixture(fixture(0));
    REQUIRE(loadPdf(client, {"test-file", "有密码.pdf", origin.file.size(), false}, cancel).error.kind == Error::PdfPassword);
    origin.file.assign(40, 'x');
    REQUIRE(loadPdf(client, {"test-file", "损坏.pdf", origin.file.size(), false}, cancel).error.kind == Error::PdfFormat);

    using namespace layout;
    const auto point = [](Box box) { return Point{box.middle(), box.y + box.h / 2}; };
    const auto tap = [&](const View& v, Box box) { return touchAction(v, point(box), point(box)).command; };
    View v;
    v.screen = Screen::Preview;
    v.mediaKind = PreviewKind::Pdf;
    v.preview = &a.value;
    REQUIRE(tap(v, PdfNext) == C::PdfNext && tap(v, PdfPrevious) == C::None);
    REQUIRE(tap(v, PdfZoomIn) == C::PdfZoomIn && tap(v, PdfZoomOut) == C::None);
    REQUIRE(touchAction(v, {440, 320}, {260, 325}).command == C::PdfNext);
    v.preview = &b.value;
    REQUIRE(tap(v, PdfNext) == C::None && tap(v, PdfPrevious) == C::PdfPrevious);
    const auto fit = pdfPaper(1080, 1620, v.pdfCamera);
    REQUIRE(fit.h <= PdfViewport.h && fit.y >= PdfViewport.y);
    v.pdfCamera.level = PdfMaxZoom;
    const auto pan = touchAction(v, {440, 320}, {388, 180});
    REQUIRE(pan.command == C::PdfPan && pan.delta.x == -52 && pan.delta.y == -140);
    TouchInput touch;
    REQUIRE(touch.update(v, 1, {440, 320}).command == C::None);
    const auto dragging = touch.update(v, 1, {435, 315});
    REQUIRE(dragging.command == C::PdfPan && dragging.delta.x == -5 && dragging.delta.y == -5);
    REQUIRE(touch.update(v, 0, {}).command == C::None);
    REQUIRE(tap(v, PdfZoomIn) == C::None && tap(v, PdfZoomOut) == C::PdfZoomOut && tap(v, PdfFit) == C::PdfFit);
    v.pdfCamera.x = -9999; v.pdfCamera.y = 9999;
    clampPdfPan(1080, 1620, v.pdfCamera);
    const auto zoomed = pdfPaper(1080, 1620, v.pdfCamera);
    REQUIRE(zoomed.h > PdfViewport.h && zoomed.bottom() >= PdfViewport.bottom() - 1 && zoomed.y <= PdfViewport.y + 1);
    REQUIRE(zoomed.right() >= PdfViewport.right() - 1);
    v.working = true;
    REQUIRE(tap(v, PdfPrevious) == C::None && tap(v, FooterBack) == C::Back);
    std::cout << "PDF: two pages, rotation, verified byte-range cache, password, corrupt files, cancellation, gestures and zoom\n";
}
