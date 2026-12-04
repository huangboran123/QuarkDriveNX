#include "qdnx_media.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <new>
#include <unordered_map>

#include <archive.h>
#include <archive_entry.h>
#include <tinyxml2.h>

#include "util.hpp"

namespace qdnx {
namespace {

using tinyxml2::XMLDocument;
using tinyxml2::XMLElement;
constexpr std::size_t BlockBytes = 128 * 1024, ChunkCount = 6;
constexpr std::size_t CompressedBudget = 16 * 1024 * 1024;
constexpr std::size_t PartLimit = 2 * 1024 * 1024, CentralLimit = 1024 * 1024;
constexpr std::size_t EntryLimit = 4096, SectionLimit = 256, StringLimit = 50000;
constexpr std::size_t LineLimit = 5000, CellLimit = 16000;

class ZipSource {
public:
    ZipSource(Client& client, RemoteFile file) : client_(client), file_(std::move(file)) {}

    void begin(const std::atomic_bool& cancel, PreviewLoad* progress) {
        cancel_ = &cancel; progress_ = progress; problem = {}; read_ = 0; pos_ = 0;
    }
    void clear() { cancel_ = nullptr; progress_ = nullptr; }
    bool stopped() const { return cancel_ && cancel_->load(); }
    Problem problem;

    Problem validate() {
        if (file_.size() < 8) return {Error::OfficeFormat};
        if (file_.size() > 0xffffffffull) return {Error::OfficeLimit}; // ZIP64 is outside this preview's limits.
        const auto* start = block(0);
        if (!start) return problem ? problem : Problem{Error::OfficeFormat};
        static constexpr unsigned char Ole[]{0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1};
        if (std::memcmp(start->bytes.data(), Ole, sizeof(Ole)) == 0) return {Error::OfficeProtected};
        if (std::memcmp(start->bytes.data(), "PK\x03\x04", 4) != 0 || file_.size() < 22)
            return {Error::OfficeFormat};
        // Bound the central directory before libarchive builds its internal index.
        const auto tailSize = static_cast<std::size_t>(std::min<std::uint64_t>(file_.size(), 65535 + 22));
        const auto tailPos = file_.size() - tailSize;
        std::vector<std::uint8_t> tail(tailSize);
        for (std::size_t dest = 0; dest < tailSize;) {
            const auto* part = block(tailPos + dest);
            if (!part) return problem ? problem : Problem{Error::OfficeFormat};
            const auto skip = static_cast<std::size_t>(tailPos + dest - part->first);
            const auto take = std::min(tailSize - dest, part->bytes.size() - skip);
            std::memcpy(tail.data() + dest, part->bytes.data() + skip, take);
            dest += take;
        }
        const auto u16 = [&](std::size_t at) -> unsigned { return tail[at] | (static_cast<unsigned>(tail[at + 1]) << 8); };
        const auto u32 = [&](std::size_t at) -> std::uint64_t { return u16(at) | (std::uint64_t(u16(at + 2)) << 16); };
        for (std::size_t i = tailSize - 22 + 1; i-- > 0;) {
            if (u32(i) != 0x06054b50 || i + 22 + u16(i + 20) != tailSize) continue;
            const auto entries = u16(i + 10);
            const auto bytes = u32(i + 12), offset = u32(i + 16);
            if (entries > EntryLimit || bytes > CentralLimit || offset == 0xffffffffull) return {Error::OfficeLimit};
            if (u16(i + 4) || u16(i + 6) || u16(i + 8) != entries || !entries || bytes < entries * 46ull ||
                offset + bytes != tailPos + i) return {Error::OfficeFormat};
            return {};
        }
        return {Error::OfficeFormat};
    }

    static la_ssize_t read(archive*, void* data, const void** out) {
        auto& self = *static_cast<ZipSource*>(data);
        *out = nullptr;
        if (self.stopped()) { self.problem = {Error::Cancelled}; return -1; }
        if (self.problem) return -1;
        if (self.pos_ == self.file_.size()) return 0;
        const auto* part = self.block(self.pos_);
        if (!part) return -1;
        const auto skip = static_cast<std::size_t>(self.pos_ - part->first);
        *out = part->bytes.data() + skip;
        const auto take = part->bytes.size() - skip;
        self.pos_ += take;
        return static_cast<la_ssize_t>(take);
    }

    static la_int64_t seek(archive*, void* data, la_int64_t offset, int where) {
        auto& self = *static_cast<ZipSource*>(data);
        const auto size = static_cast<la_int64_t>(self.file_.size());
        const auto base = where == SEEK_END ? size : where == SEEK_CUR ? static_cast<la_int64_t>(self.pos_) : 0;
        if (where != SEEK_END && where != SEEK_CUR && where != SEEK_SET) return ARCHIVE_FATAL;
        if (offset < -base || offset > size - base) return ARCHIVE_FATAL;
        self.pos_ = static_cast<std::uint64_t>(base + offset);
        return base + offset;
    }

    // A seekable ZIP reader can skip compressed media without inflating it.
    static la_int64_t skip(archive*, void* data, la_int64_t length) {
        auto& self = *static_cast<ZipSource*>(data);
        if (length <= 0) return 0;
        const auto take = std::min<std::uint64_t>(static_cast<std::uint64_t>(length), self.file_.size() - self.pos_);
        self.pos_ += take;
        return static_cast<la_int64_t>(take);
    }

    void rewind() { pos_ = 0; }

private:
    struct Block { std::uint64_t first = 0, used = 0; std::vector<std::uint8_t> bytes; };
    Client& client_;
    RemoteFile file_;
    const std::atomic_bool* cancel_ = nullptr;
    PreviewLoad* progress_ = nullptr;
    std::array<Block, ChunkCount> cache_{};
    std::uint64_t pos_ = 0, sequence_ = 0;
    std::size_t read_ = 0;

    Block* block(std::uint64_t pos) try {
        if (stopped()) { problem = {Error::Cancelled}; return nullptr; }
        if (!cancel_ || problem || pos >= file_.size()) return nullptr;
        const auto first = pos - pos % BlockBytes;
        auto* least = &cache_.front();
        for (auto& item : cache_) {
            if (!item.bytes.empty() && item.first == first) { item.used = ++sequence_; return &item; }
            if (item.used < least->used) least = &item;
        }
        const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(BlockBytes, file_.size() - first));
        if (size > CompressedBudget - read_) { problem = {Error::OfficeLimit}; return nullptr; }
        auto data = client_.readRemote(file_, first, size, *cancel_, nullptr, progress_);
        if (!data) { problem = data.error; return nullptr; }
        read_ += data.value.size();
        least->bytes = std::move(data.value);
        least->first = first;
        least->used = ++sequence_;
        return least;
    } catch (const std::bad_alloc&) {
        problem = {Error::OfficeLimit};
        return nullptr;
    }
};

struct Part {
    std::string path, xml;
    bool required = true, found = false;
};

Problem extract(ZipSource& source, std::vector<Part>& parts) {
    const auto error = [&] { return source.problem ? source.problem : Problem{Error::OfficeFormat}; };
    const std::unique_ptr<archive, decltype(&archive_read_free)> a(archive_read_new(), archive_read_free);
    if (!a) return {Error::OfficeLimit};
    source.rewind();
    if (archive_read_support_format_zip_seekable(a.get()) != ARCHIVE_OK ||
        archive_read_set_callback_data(a.get(), &source) != ARCHIVE_OK ||
        archive_read_set_read_callback(a.get(), ZipSource::read) != ARCHIVE_OK ||
        archive_read_set_seek_callback(a.get(), ZipSource::seek) != ARCHIVE_OK ||
        archive_read_set_skip_callback(a.get(), ZipSource::skip) != ARCHIVE_OK || archive_read_open1(a.get()) != ARCHIVE_OK)
        return error();
    std::array<char, 16384> data{};
    std::size_t entries = 0, wanted = parts.size();
    while (wanted) {
        if (source.stopped()) return {Error::Cancelled};
        archive_entry* entry = nullptr;
        const auto rc = archive_read_next_header(a.get(), &entry);
        if (rc == ARCHIVE_EOF) break;
        if (rc < ARCHIVE_WARN || !entry) return error();
        if (++entries > EntryLimit) return {Error::OfficeLimit};
        const char* name = archive_entry_pathname(entry);
        if (!name) continue;
        auto part = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return p.path == name; });
        if (part == parts.end()) continue;
        if (part->found || archive_entry_filetype(entry) != AE_IFREG) return {Error::OfficeFormat};
        if (archive_entry_is_encrypted(entry) > 0) return {Error::OfficeProtected};
        const auto size = archive_entry_size(entry);
        if (size > static_cast<la_int64_t>(PartLimit)) return {Error::OfficeLimit};
        if (size > 0) part->xml.reserve(static_cast<std::size_t>(size));
        for (;;) {
            if (source.stopped()) return {Error::Cancelled};
            const auto bytes = archive_read_data(a.get(), data.data(), data.size());
            if (bytes < 0) return error();
            if (!bytes) break;
            if (static_cast<std::size_t>(bytes) > PartLimit - part->xml.size()) return {Error::OfficeLimit};
            part->xml.append(data.data(), static_cast<std::size_t>(bytes));
        }
        if (size >= 0 && static_cast<std::size_t>(size) != part->xml.size()) return {Error::OfficeFormat};
        part->found = true;
        --wanted;
    }
    if (source.problem) return source.problem;
    for (const auto& part : parts) if (part.required && !part.found) return {Error::OfficeFormat};
    return {};
}

std::string_view sv(const char* value) { return value ? std::string_view(value) : std::string_view{}; }
std::string_view local(std::string_view name) {
    const auto colon = name.rfind(':');
    return colon == name.npos ? name : name.substr(colon + 1);
}
std::string_view tag(const XMLElement* element) { return element ? local(sv(element->Name())) : std::string_view{}; }

const XMLElement* child(const XMLElement* element, std::string_view name) {
    if (element) for (auto* node = element->FirstChildElement(); node; node = node->NextSiblingElement())
        if (tag(node) == name) return node;
    return nullptr;
}
std::string_view value(const XMLElement* element) { return element ? sv(element->GetText()) : std::string_view{}; }
std::string_view attr(const XMLElement* element, const char* name) { return element ? sv(element->Attribute(name)) : std::string_view{}; }

constexpr std::string_view Relationships = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr std::string_view StrictRelationships = "http://purl.oclc.org/ooxml/officeDocument/relationships";

std::string_view relationshipId(const XMLElement* element) {
    for (auto* a = element->FirstAttribute(); a; a = a->Next()) {
        const auto name = sv(a->Name());
        const auto colon = name.find(':');
        if (colon == name.npos || name.substr(colon + 1) != "id") continue;
        const auto key = "xmlns:" + std::string(name.substr(0, colon));
        for (auto* node = static_cast<const tinyxml2::XMLNode*>(element); node; node = node->Parent()) {
            const auto* ancestor = node->ToElement();
            if (!ancestor) continue;
            const auto* uri = ancestor->Attribute(key.c_str());
            if (!uri) continue;
            if (sv(uri) == Relationships || sv(uri) == StrictRelationships) return sv(a->Value());
            break;
        }
    }
    return {};
}

Problem parse(XMLDocument& doc, const std::string& text, std::string_view root) {
    if (text.empty() || text.find('\0') != text.npos) return {Error::OfficeFormat};
    // Bound the DOM and recursion before parsing. Quotes, comments and CDATA can
    // contain angle brackets; declarations other than comments/CDATA/PI are rejected.
    std::size_t pos = 0, nodes = 0, depth = 0;
    const std::string_view bytes(text);
    while ((pos = bytes.find('<', pos)) != bytes.npos) {
        if (pos + 1 >= bytes.size()) return {Error::OfficeFormat};
        const char lead = bytes[pos + 1];
        if (lead == '!' || lead == '?') {
            const auto token = bytes.substr(pos);
            std::string_view end;
            std::size_t start = 0;
            if (token.substr(0, 4) == "<!--") { end = "-->"; start = 4; }
            else if (token.substr(0, 9) == "<![CDATA[") { end = "]]>"; start = 9; }
            else if (lead == '?') { end = "?>"; start = 2; }
            else return {Error::OfficeFormat};
            const auto finish = token.find(end, start);
            if (finish == token.npos) return {Error::OfficeFormat};
            pos += finish + end.size();
        } else {
            char quote = 0;
            std::size_t stop = pos + 1;
            for (; stop < bytes.size(); ++stop) {
                const auto ch = bytes[stop];
                if (quote) { if (ch == quote) quote = 0; }
                else if (ch == '\'' || ch == '"') quote = ch;
                else if (ch == '>') break;
                else if (ch == '<') return {Error::OfficeFormat};
            }
            if (stop == bytes.size()) return {Error::OfficeFormat};
            if (lead == '/') {
                if (!depth) return {Error::OfficeFormat};
                --depth;
            } else if (++nodes > 120000 || (bytes[stop - 1] != '/' && ++depth > 96)) {
                return {Error::OfficeLimit};
            }
            pos = stop + 1;
        }
    }
    if (doc.Parse(text.data(), text.size()) != tinyxml2::XML_SUCCESS || tag(doc.RootElement()) != root)
        return {doc.ErrorID() == tinyxml2::XML_ELEMENT_DEPTH_EXCEEDED ? Error::OfficeLimit : Error::OfficeFormat};
    return {};
}

std::string internalPath(std::string_view base, std::string_view target, std::string_view subtree) {
    if (target.empty() || target.size() > 240) return {};
    std::string path = target.front() == '/' ? std::string(target.substr(1)) : std::string(base) + std::string(target);
    if (path.compare(0, subtree.size(), subtree) || path.size() < 5 || path.substr(path.size() - 4) != ".xml") return {};
    std::string_view rest(path);
    while (!rest.empty()) {
        const auto slash = rest.find('/');
        const auto name = rest.substr(0, slash);
        if (name.empty() || name == "." || name == "..") return {};
        for (const auto c : name) {
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '-' || c == '.')) return {};
        }
        if (slash == rest.npos) break;
        rest.remove_prefix(slash + 1);
    }
    return path;
}

bool relation(std::string_view full, std::string_view kind) {
    const auto at = full.rfind('/');
    return at != full.npos && full.substr(at + 1) == kind &&
           (full.substr(0, at) == Relationships || full.substr(0, at) == StrictRelationships);
}

struct Text {
    std::string data;
    std::size_t lines = 0;
    bool limited = false;

    void append(std::string_view text) {
        for (; !text.empty() && !limited;) {
            const auto r = cloud::utf8(text);
            const auto display = r.value == 0xfffd && r.length == 1 ? std::string_view("�") : text.substr(0, r.length);
            if (display.size() > TextLimit - data.size() || (r.value == '\n' && lines == LineLimit)) { limited = true; return; }
            if (r.value == '\n') ++lines;
            data.append(display);
            text.remove_prefix(r.length);
        }
    }
    void line() { append("\n"); }
};

void paragraph(const XMLElement* node, Text& text, const std::atomic_bool& cancel) {
    for (auto* p = node->FirstChildElement(); p && !text.limited && !cancel.load(); p = p->NextSiblingElement()) {
        const auto name = tag(p);
        if (name == "t") text.append(value(p));
        else if (name == "br" || name == "cr") text.line();
        else if (name == "tab") text.append("\t");
        else if (name != "del" && name != "moveFrom" && name != "drawing" && name != "object" && name != "Fallback")
            paragraph(p, text, cancel);
    }
}

void wordBlocks(const XMLElement* parent, Text& text, const std::atomic_bool& cancel) {
    for (auto* n = parent->FirstChildElement(); n && !text.limited && !cancel.load(); n = n->NextSiblingElement()) {
        const auto name = tag(n);
        if (name == "p") { paragraph(n, text, cancel); text.line(); }
        else if (name == "tbl" || name == "tr" || name == "tc" || name == "sdt" || name == "sdtContent" ||
                 name == "customXml" || name == "ins" || name == "moveTo") wordBlocks(n, text, cancel);
    }
}

void slideBlocks(const XMLElement* parent, Text& text, const std::atomic_bool& cancel) {
    for (auto* n = parent->FirstChildElement(); n && !text.limited && !cancel.load(); n = n->NextSiblingElement()) {
        const auto name = tag(n);
        if (name == "p") { paragraph(n, text, cancel); text.line(); }
        else if (name != "extLst" && name != "Fallback" && name != "pic" && name != "oleObj")
            slideBlocks(n, text, cancel);
    }
}

bool cellAddress(std::string_view s) {
    if (s.empty() || s.size() > 12) return false;
    std::size_t a = 0;
    while (a < s.size() && s[a] >= 'A' && s[a] <= 'Z') ++a;
    if (a == 0 || a == s.size() || a > 3) return false;
    for (; a < s.size(); ++a) if (s[a] < '0' || s[a] > '9') return false;
    return true;
}

void sheet(const XMLElement* rows, const std::vector<std::string>& shared, Text& text, const std::atomic_bool& cancel) {
    std::size_t cells = 0;
    for (auto* row = rows->FirstChildElement(); row && !text.limited && !cancel.load(); row = row->NextSiblingElement()) {
        if (tag(row) != "row") continue;
        for (auto* cell = row->FirstChildElement(); cell && !text.limited && !cancel.load(); cell = cell->NextSiblingElement()) {
            if (tag(cell) != "c") continue;
            if (++cells > CellLimit) { text.limited = true; break; }
            std::string_view literal = value(child(cell, "v"));
            const auto type = attr(cell, "t");
            Text inlineValue;
            if (type == "s") {
                const auto id = qdnx::number(literal);
                literal = id && *id < shared.size() ? std::string_view(shared[*id]) : std::string_view("[共享文字不可用]");
            } else if (type == "inlineStr") {
                if (const auto* in = child(cell, "is")) {
                    for (auto* t = in->FirstChildElement(); t && !inlineValue.limited && !cancel.load(); t = t->NextSiblingElement()) {
                        if (tag(t) == "t") inlineValue.append(value(t));
                        else if (tag(t) == "r") inlineValue.append(value(child(t, "t")));
                    }
                }
                literal = inlineValue.data;
            } else if (type == "b") {
                if (literal == "0") literal = "FALSE";
                if (literal == "1") literal = "TRUE";
            }
            if (literal.empty() && child(cell, "f")) literal = "[公式无缓存]";
            if (literal.empty()) continue;
            const auto ref = attr(cell, "r");
            if (cellAddress(ref)) { text.append(ref); text.append(": "); }
            text.append(literal);
            text.line();
            if (inlineValue.limited) text.limited = true;
        }
    }
}

}

class OfficeDocument {
public:
    OfficeDocument(Client& client, RemoteFile file, PreviewKind kind) : zip_(client, std::move(file)), kind_(kind) {}

    ResultOf<PreviewData> render(std::size_t index, const std::atomic_bool& cancel, PreviewLoad* progress) {
        zip_.begin(cancel, progress);
        struct Reset { ZipSource& zip; ~Reset() { zip.clear(); } } reset{zip_};
        if (progress) progress->stage(PreviewPhase::Parse);
        if (!ready_) {
            if (const auto error = zip_.validate()) return {{}, error};
            if (const auto error = prepare(cancel)) return {{}, error};
            ready_ = true;
        }
        if (index >= sections_.size()) return {{}, {Error::OfficeFormat}};
        Text text;
        {
            std::vector<Part> parts{{sections_[index].path, {}}};
            if (const auto error = extract(zip_, parts)) return {{}, error};
            XMLDocument xml;
            const auto root = kind_ == PreviewKind::Docx ? "document" : kind_ == PreviewKind::Xlsx ? "worksheet" : "sld";
            if (const auto error = parse(xml, parts.front().xml, root)) return {{}, error};
            const auto* element = xml.RootElement();
            if (kind_ == PreviewKind::Docx) {
                const auto* body = child(element, "body");
                if (!body) return {{}, {Error::OfficeFormat}};
                wordBlocks(body, text, cancel);
            } else if (kind_ == PreviewKind::Xlsx) {
                const auto* grid = child(element, "sheetData");
                if (!grid) return {{}, {Error::OfficeFormat}};
                sheet(grid, shared_, text, cancel);
            } else if (const auto* shapes = child(child(element, "cSld"), "spTree")) {
                slideBlocks(shapes, text, cancel);
            } else return {{}, {Error::OfficeFormat}};
        }
        if (cancel.load()) return {{}, {Error::Cancelled}};
        if (progress) progress->stage(PreviewPhase::Render);
        auto result = textPreview(text.data, text.limited);
        if (!result) return {{}, {Error::OfficeFormat}};
        result.value.kind = kind_;
        result.value.office.request.section = index;
        result.value.office.count = sections_.size();
        result.value.office.title = sections_[index].name;
        return result;
    }

private:
    struct Section { std::string name, path; };
    ZipSource zip_;
    PreviewKind kind_;
    bool ready_ = false;
    std::vector<Section> sections_;
    std::vector<std::string> shared_;

    Problem prepare(const std::atomic_bool& cancel) {
        if (kind_ == PreviewKind::Docx) { sections_ = {{"正文", "word/document.xml"}}; return {}; }
        const bool excel = kind_ == PreviewKind::Xlsx;
        const std::string_view base = excel ? "xl/" : "ppt/", subtree = excel ? "xl/worksheets/" : "ppt/slides/";
        std::unordered_map<std::string, std::string> targets;
        std::vector<Section> order;
        std::string sharedPath;
        {
            std::vector<Part> parts{{excel ? "xl/workbook.xml" : "ppt/presentation.xml", {}},
                {excel ? "xl/_rels/workbook.xml.rels" : "ppt/_rels/presentation.xml.rels", {}}};
            if (const auto error = extract(zip_, parts)) return error;
            XMLDocument rels, content;
            if (const auto error = parse(rels, parts[1].xml, "Relationships")) return error;
            if (const auto error = parse(content, parts[0].xml, excel ? "workbook" : "presentation")) return error;
            for (auto* r = rels.RootElement()->FirstChildElement(); r; r = r->NextSiblingElement()) {
                if (cancel.load()) return {Error::Cancelled};
                const auto mode = attr(r, "TargetMode");
                if (tag(r) != "Relationship" || (!mode.empty() && mode != "Internal")) continue;
                const auto type = attr(r, "Type"), target = attr(r, "Target"), id = attr(r, "Id");
                if (excel && relation(type, "sharedStrings")) {
                    sharedPath = internalPath(base, target, base);
                } else if (relation(type, excel ? "worksheet" : "slide") && !id.empty() && id.size() <= 96) {
                    auto path = internalPath(base, target, subtree);
                    if (!path.empty()) {
                        if (targets.size() >= EntryLimit) return {Error::OfficeLimit};
                        if (!targets.emplace(id, std::move(path)).second) return {Error::OfficeFormat};
                    }
                }
            }
            const auto* list = child(content.RootElement(), excel ? "sheets" : "sldIdLst");
            if (!list) return {Error::OfficeFormat};
            for (auto* n = list->FirstChildElement(); n; n = n->NextSiblingElement()) {
                if (cancel.load()) return {Error::Cancelled};
                if (tag(n) != (excel ? "sheet" : "sldId")) continue;
                const auto id = relationshipId(n);
                if (id.empty() || id.size() > 96) continue;
                const auto path = targets.find(std::string(id));
                if (path == targets.end()) continue;
                if (order.size() >= SectionLimit) return {Error::OfficeLimit};
                const auto name = excel ? attr(n, "name") : std::string_view{};
                const auto fallback = std::string(excel ? "工作表 " : "幻灯片 ") + std::to_string(order.size() + 1);
                order.push_back({name.empty() || name.size() > 128 ? fallback : std::string(name), path->second});
            }
        }
        if (order.empty()) return {Error::OfficeFormat};
        std::vector<std::string> strings;
        if (!sharedPath.empty()) {
            std::vector<Part> parts{{std::move(sharedPath), {}}};
            if (const auto error = extract(zip_, parts)) return error;
            XMLDocument xml;
            if (const auto error = parse(xml, parts.front().xml, "sst")) return error;
            std::size_t total = 0;
            for (auto* si = xml.RootElement()->FirstChildElement(); si; si = si->NextSiblingElement()) {
                if (cancel.load()) return {Error::Cancelled};
                if (tag(si) != "si") continue;
                if (strings.size() >= StringLimit) return {Error::OfficeLimit};
                Text text;
                for (auto* t = si->FirstChildElement(); t && !text.limited; t = t->NextSiblingElement()) {
                    if (tag(t) == "t") text.append(value(t));
                    else if (tag(t) == "r") text.append(value(child(t, "t")));
                }
                if (text.limited || text.data.size() > PartLimit - total) return {Error::OfficeLimit};
                total += text.data.size();
                strings.push_back(std::move(text.data));
            }
        }
        sections_ = std::move(order);
        shared_ = std::move(strings);
        return {};
    }
};

ResultOf<PreviewData> loadOffice(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                 OfficeRequest request, PreviewLoad* progress) try {
    const auto kind = previewKind(entry);
    if (!isOffice(kind)) return {{}, {Error::PreviewFormat}};
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (!request.document) {
        auto file = client.openRemote(entry, cancel);
        if (!file) return {{}, file.error};
        request.document = std::make_shared<OfficeDocument>(client, std::move(file.value), kind);
    }
    auto result = request.document->render(request.section, cancel, progress);
    if (result) result.value.office.request.document = std::move(request.document);
    return result;
} catch (const std::bad_alloc&) {
    return {{}, {Error::OfficeLimit}};
}

}
