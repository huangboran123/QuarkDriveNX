#include "memory_origin.hpp"
#include "qdnx_input.hpp"
#include "qdnx_layout.hpp"

#include <fstream>
#include <iterator>

using namespace qdnx;
using namespace std::chrono_literals;

std::string content(const PreviewData& preview) {
    std::string text;
    for (const auto& line : preview.lines) { text += line; text += '\n'; }
    return text;
}

int main(int argc, char** argv) {
    REQUIRE(argc == 2);
    std::atomic_bool cancel{false};
    MemoryOrigin web;
    Client client(web, requestId);
    const auto open = [&](const char* name) {
        std::ifstream stream(std::string(argv[1]) + "/" + name, std::ios::binary);
        web.file.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        REQUIRE(!web.file.empty());
        return Entry{"test-file", name, web.file.size(), false};
    };
    const auto word = open("body.docx");
    REQUIRE(previewKind(word) == PreviewKind::Docx);
    REQUIRE(previewKind({"test-file", "旧文件.doc", {}, false}) == PreviewKind::None);
    REQUIRE(previewKind({"test-file", "宏.docm", {}, false}) == PreviewKind::None);
    PreviewLoad progress;
    progress.reset();
    auto first = loadOffice(client, word, cancel, {}, &progress);
    const auto loaded = progress.snapshot();
    REQUIRE(loaded.bytes == web.received && loaded.bytes > 0 && !loaded.reading && loaded.percent() == -1);
    if (!first) std::cerr << explain(first.error) << '\n';
    REQUIRE(first && first.value.kind == PreviewKind::Docx && first.value.office.count == 1);
    const auto paragraphs = content(first.value);
    REQUIRE(paragraphs == "正文 & 实验    行内\n下一行\n表格文字\n");
    REQUIRE(web.received < 512 * 1024 && web.reads >= 2);
    web.mode = MemoryOrigin::Reply::Whole;
    REQUIRE(loadOffice(client, word, cancel).error.kind == Error::NoRange);
    web.mode = MemoryOrigin::Reply::BadRange;
    REQUIRE(loadOffice(client, word, cancel).error.kind == Error::Changed);
    web.mode = MemoryOrigin::Reply::Range;
    web.firstByteDelay = 70ms;
    std::thread stop([&] { std::this_thread::sleep_for(16ms); cancel.store(true); });
    auto aborted = loadOffice(client, word, cancel);
    stop.join();
    REQUIRE(aborted.error.kind == Error::Cancelled);
    cancel = false;
    web.firstByteDelay = {};

    const auto workbook = open("book.xlsx");
    const auto before = web.links.load();
    auto one = loadOffice(client, workbook, cancel);
    REQUIRE(one && one.value.office.title == "二季度" && one.value.office.count == 2);
    const auto cells = content(one.value);
    const std::string expected = "A9: 共享文字\nC9: 富文本\nD9: TRUE\nE9: 5\nF9: [公式无缓存]\n";
    if (cells != expected) std::cerr << cells;
    REQUIRE(cells == expected);
    auto two = loadOffice(client, workbook, cancel, {one.value.office.request.document, 1});
    REQUIRE(two && two.value.office.title == "一季度" && content(two.value) == "A1: 行内字符串\n");
    REQUIRE(web.links == before + 1);
    REQUIRE(!loadOffice(client, workbook, cancel, {one.value.office.request.document, 2}));

    const auto deck = open("slides.pptx");
    auto slide1 = loadOffice(client, deck, cancel);
    REQUIRE(slide1 && slide1.value.office.title == "幻灯片 1" && slide1.value.office.count == 2 &&
            content(slide1.value) == "演示第一页\n第二行\n");
    auto slide2 = loadOffice(client, deck, cancel, {slide1.value.office.request.document, 1});
    REQUIRE(slide2 && content(slide2.value) == "演示第二页\n第二行\n");
    REQUIRE(loadOffice(client, open("locked.docx"), cancel).error.kind == Error::OfficeProtected);
    REQUIRE(loadOffice(client, open("broken.docx"), cancel).error.kind == Error::OfficeFormat);
    REQUIRE(loadOffice(client, open("dtd.docx"), cancel).error.kind == Error::OfficeFormat);
    REQUIRE(loadOffice(client, open("deep.docx"), cancel).error.kind == Error::OfficeLimit);
    REQUIRE(loadOffice(client, open("oversize.docx"), cancel).error.kind == Error::OfficeLimit);
    auto bounded = loadOffice(client, open("truncated.docx"), cancel);
    REQUIRE(bounded && bounded.value.truncated && !bounded.value.lines.empty());
    auto empty = loadOffice(client, open("empty.docx"), cancel);
    REQUIRE(empty && empty.value.lines.empty());

    using namespace layout;
    using C = TouchCommand;
    auto tap = [](const View& v, Box box) {
        const Point p{box.middle(), box.y + box.h / 2};
        return touchAction(v, p, p).command;
    };
    View v;
    v.screen = Screen::Preview;
    v.mediaKind = PreviewKind::Pptx;
    v.preview = &slide1.value;
    REQUIRE(tap(v, TextPrev) == C::None && tap(v, TextNext) == C::TextNext);
    v.preview = &slide2.value;
    REQUIRE(tap(v, TextPrev) == C::TextPrevious && tap(v, TextNext) == C::None);
    REQUIRE(touchAction(v, {360, 320}, {355, 235}).command == C::Scroll);
    REQUIRE(touchAction(v, {360, 320}, {240, 315}).command == C::None);
    v.working = true;
    REQUIRE(tap(v, TextPrev) == C::None && tap(v, FooterBack) == C::Back);
    std::cout << "Office preview: real ZIP deflate, verified byte ranges, DOCX paragraphs, curated XLSX and PPTX order, XML caps and gestures\n";
}
