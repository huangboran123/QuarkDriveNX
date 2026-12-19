#include "qdnx_switch.hpp"
#include "qdnx_http_identity.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>

#include "util.hpp"

namespace qdnx {
namespace {

constexpr const char* WebAgent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                 "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";
constexpr std::size_t MaxJson = 512 * 1024;
constexpr char DownloadPath[] = "/switch/QuarkDriveNX/downloads";
constexpr std::size_t SdStageBytes = 2 * 1024 * 1024;
constexpr std::size_t SdMaxQueuedBytes = 8 * 1024 * 1024;
constexpr std::size_t ParallelFlushBytes = 1024 * 1024;

int tuneMediaSocket(void*, curl_socket_t fd, curlsocktype purpose) {
    if (purpose == CURLSOCKTYPE_IPCXN) {
        int rcvbuf = 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    }
    return CURL_SOCKOPT_OK;
}

struct Exchange {
    HttpResponse result;
    const std::atomic_bool& cancel;
    BodySink* sink;
    bool skipped = false, overflow = false;
    bool endHeaders = false, startedBody = false;
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; }

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                             text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    return text;
}

bool headerValue(std::string_view s, std::size_t max) {
    return s.size() <= max && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return c >= 32 && c < 127;
    });
}

void assignHeader(std::string& slot, std::string_view value, bool& invalid, std::size_t max = 1024) {
    if (!headerValue(value, max) || (!slot.empty() && slot != value)) invalid = true;
    else slot.assign(value);
}

bool parseHeaderLine(HttpHeaders& h, bool& endHeaders, bool startedBody, std::string_view raw) {
    if (raw.substr(0, 5) == "HTTP/") {
        if (startedBody) return false;
        forget(h.location);
        h = {};
        endHeaders = false;
        const auto sp = raw.find(' ');
        if (sp != std::string_view::npos) {
            const auto code = number(raw.substr(sp + 1, 3));
            if (code && *code >= 100 && *code <= 599) h.status = static_cast<long>(*code);
        }
        return true;
    }
    if (raw.empty()) { endHeaders = true; return true; }
    if (endHeaders) return true; // trailers are not download metadata
    const auto colon = raw.find(':');
    if (colon == std::string_view::npos || colon > 32) return true;
    std::string name(raw.substr(0, colon));
    std::transform(name.begin(), name.end(), name.begin(), lower);
    const auto value = trim(raw.substr(colon + 1));
    if (name == "location") assignHeader(h.location, value, h.invalid, 8192);
    else if (name == "content-range") assignHeader(h.range, value, h.invalid, 128);
    else if (name == "content-length") {
        const auto length = number(value);
        if (!length || (h.length && *h.length != *length)) h.invalid = true;
        else h.length = length;
    }
    else if (name == "content-type") assignHeader(h.type, value, h.invalid);
    else if (name == "content-encoding") assignHeader(h.encoding, value, h.invalid, 64);
    // A real filename may appear here in UTF-8. Only keep the ASCII disposition token.
    else if (name == "content-disposition") {
        const auto token = trim(value.substr(0, value.find(';')));
        assignHeader(h.disposition, token, h.invalid, 64);
    }
    else if (name == "etag") assignHeader(h.etag, value, h.invalid);
    return true;
}

std::size_t headers(char* bytes, std::size_t unit, std::size_t count, void* data) {
    auto& ctx = *static_cast<Exchange*>(data);
    const auto n = unit * count;
    if (ctx.cancel.load()) return 0;
    const auto raw = trim(std::string_view(bytes, n));
    return parseHeaderLine(ctx.result.headers, ctx.endHeaders, ctx.startedBody, raw) ? n : 0;
}

std::size_t receive(char* bytes, std::size_t unit, std::size_t count, void* opaque) {
    auto& ctx = *static_cast<Exchange*>(opaque);
    const auto n = unit * count;
    if (ctx.cancel.load()) return 0;
    const auto& h = ctx.result.headers;
    if (h.status < 200 || h.status >= 300) { ctx.skipped = true; return 0; }
    if (ctx.sink) {
        if (!ctx.startedBody && !ctx.sink->prepare(h)) return 0;
        ctx.startedBody = true;
        return ctx.sink->write(bytes, n) ? n : 0;
    }
    if (n > MaxJson - ctx.result.body.size()) { ctx.overflow = true; return 0; }
    ctx.startedBody = true;
    ctx.result.body.append(bytes, n);
    return n;
}

int transferring(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Exchange*>(data)->cancel.load() ? 1 : 0;
}

Problem transportError(CURLcode code) {
    switch (code) {
    case CURLE_OPERATION_TIMEDOUT: return {Error::Timeout};
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_SSL_CACERT_BADFILE: return {Error::Tls};
    case CURLE_PARTIAL_FILE: return {Error::Changed};
    default: return {Error::Network};
    }
}

TransferTiming transferTiming(CURL* easy) {
    const auto info = [easy](CURLINFO key) -> std::uint64_t {
        curl_off_t value = 0;
        return curl_easy_getinfo(easy, key, &value) == CURLE_OK && value > 0 ?
            static_cast<std::uint64_t>(value) : 0;
    };
    TransferTiming t;
    const auto dns = info(CURLINFO_NAMELOOKUP_TIME_T);
    const auto connect = info(CURLINFO_CONNECT_TIME_T);
    const auto appConnect = info(CURLINFO_APPCONNECT_TIME_T);
    long created = 0;
    if (curl_easy_getinfo(easy, CURLINFO_NUM_CONNECTS, &created) == CURLE_OK && created > 0)
        t.newConnections = static_cast<unsigned>(created);
    t.firstByte = info(CURLINFO_STARTTRANSFER_TIME_T);
    t.elapsed = info(CURLINFO_TOTAL_TIME_T);
    t.received = info(CURLINFO_SIZE_DOWNLOAD_T);
    t.connected = t.firstByte > 0 || connect > 0;
    t.measured = true;
    if (t.newConnections) {
        t.dns = dns;
        t.tcp = connect > dns ? connect - dns : 0;
        t.tls = appConnect > connect ? appConnect - connect : 0;
    }
    return t;
}

struct HeaderDelete {
    void operator()(curl_slist* p) const { if (p) curl_slist_free_all(p); }
};

bool ensureDir(const char* path) {
    if (mkdir(path, 0755) == 0) return true;
    if (errno != EEXIST) return false;
    struct stat st{};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// libnx fsFs*() IPC wrappers send raw pointers with fixed size FS_MAX_PATH (0x301),
// and Horizon OS FS validates both mapping bounds and trailing NUL at buf[0x300].
struct FsPath {
    char buf[FS_MAX_PATH]{};
    bool set(std::string_view path) {
        if (path.empty() || path.size() >= FS_MAX_PATH) return false;
        std::memcpy(buf, path.data(), path.size());
        buf[path.size()] = '\0';
        return true;
    }
};

Result writeFileSafe(FsFile* file, std::uint64_t offset, const char* data, std::size_t size) {
    constexpr std::size_t MaxChunk = 512 * 1024;
    std::size_t done = 0;
    while (done < size) {
        const std::size_t step = std::min(size - done, MaxChunk);
        Result rc = fsFileWrite(file, static_cast<s64>(offset + done), data + done, step, FsWriteOption_None);
        if (R_FAILED(rc) && R_VALUE(rc) == 0xD401u) {
            // Kernel InvalidCurrentMemory on raw IPC buffer: bounce through aligned stack memory (like libnx fsdev_write_safe).
            alignas(16) char bounce[4096];
            std::size_t sub = 0;
            while (sub < step) {
                const std::size_t piece = std::min(step - sub, sizeof(bounce));
                std::memcpy(bounce, data + done + sub, piece);
                rc = fsFileWrite(file, static_cast<s64>(offset + done + sub), bounce, piece, FsWriteOption_None);
                if (R_FAILED(rc)) return rc;
                sub += piece;
            }
        } else if (R_FAILED(rc)) {
            return rc;
        }
        done += step;
    }
    return 0;
}

std::string asciiFallbackName(std::string_view clean) {
    std::string ext;
    const auto dot = clean.rfind('.');
    if (dot != std::string_view::npos && dot > 0 && clean.size() - dot <= 12) {
        const std::string_view tail = clean.substr(dot);
        const bool ok = std::all_of(tail.begin() + 1, tail.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        });
        if (ok) ext.assign(tail);
    }
    auto id = nonce();
    if (id.size() > 8) id.resize(8);
    return "download_" + id + ext;
}

}

std::string nonce() {
    std::uint8_t v[16];
    randomGet(v, sizeof(v));
    v[6] = (v[6] & 0x0f) | 0x40;
    v[8] = (v[8] & 0x3f) | 0x80;
    std::string id;
    constexpr char hex[] = "0123456789abcdef";
    id.reserve(36);
    for (unsigned i = 0; i < sizeof(v); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) id += '-';
        id += hex[v[i] >> 4];
        id += hex[v[i] & 15];
    }
    return id;
}

CurlHttp::~CurlHttp() {
    if (media_) curl_easy_cleanup(media_);
    if (session_) curl_easy_cleanup(session_);
    if (cdnShare_) curl_share_cleanup(cdnShare_);
#if defined(QDNX_NATIVE_NET)
    if (cookies_) curl_share_cleanup(cookies_);
#endif
}

bool CurlHttp::init() {
    session_ = curl_easy_init();
    media_ = curl_easy_init();
    if (!session_ || !media_) return false;
    using Locks = std::array<std::mutex, CURL_LOCK_DATA_LAST>;
    const auto lock = +[](CURL*, curl_lock_data what, curl_lock_access, void* p) {
        (*static_cast<Locks*>(p))[static_cast<unsigned>(what)].lock();
    };
    const auto unlock = +[](CURL*, curl_lock_data what, void* p) {
        (*static_cast<Locks*>(p))[static_cast<unsigned>(what)].unlock();
    };
    // Cookie-free DNS + TLS session cache for cross-origin CDN handles.
    cdnShare_ = curl_share_init();
    if (cdnShare_ && (curl_share_setopt(cdnShare_, CURLSHOPT_USERDATA, &cdnLock_) != CURLSHE_OK ||
                      curl_share_setopt(cdnShare_, CURLSHOPT_LOCKFUNC, lock) != CURLSHE_OK ||
                      curl_share_setopt(cdnShare_, CURLSHOPT_UNLOCKFUNC, unlock) != CURLSHE_OK ||
                      curl_share_setopt(cdnShare_, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS) != CURLSHE_OK ||
                      curl_share_setopt(cdnShare_, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION) != CURLSHE_OK)) {
        curl_share_cleanup(cdnShare_);
        cdnShare_ = nullptr;
    }
#if defined(QDNX_NATIVE_NET)
    cookies_ = curl_share_init();
    // Leave the normal API operational if an older libcurl cannot create a
    // share. The first-party media reader will fail closed, never export cookies.
    if (cookies_ && (curl_share_setopt(cookies_, CURLSHOPT_USERDATA, &cookiesLock_) != CURLSHE_OK ||
                     curl_share_setopt(cookies_, CURLSHOPT_LOCKFUNC, lock) != CURLSHE_OK ||
                     curl_share_setopt(cookies_, CURLSHOPT_UNLOCKFUNC, unlock) != CURLSHE_OK ||
                     curl_share_setopt(cookies_, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE) != CURLSHE_OK ||
                     curl_easy_setopt(session_, CURLOPT_SHARE, cookies_) != CURLE_OK)) {
        curl_share_cleanup(cookies_);
        cookies_ = nullptr;
    } else if (cookies_) {
        curl_share_setopt(cookies_, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(cookies_, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    }
#endif
    return true;
}

void CurlHttp::clear() {
    if (!session_) return;
    curl_easy_reset(session_);
#if defined(QDNX_NATIVE_NET)
    if (cookies_) curl_easy_setopt(session_, CURLOPT_SHARE, cookies_);
#endif
    curl_easy_setopt(session_, CURLOPT_COOKIELIST, "ALL");
}

std::string CurlHttp::snapshot() {
    curl_slist* lines = nullptr;
    if (!session_ || curl_easy_getinfo(session_, CURLINFO_COOKIELIST, &lines) != CURLE_OK) return {};
    std::string out, entry;
    bool oversized = false;
    for (auto* line = lines; line; line = line->next) {
        if (!line->data) continue;
        if (!oversized && sessionCookie(line->data, entry)) {
            if (out.size() + entry.size() + 1 > SessionLimit) oversized = true;
            else { out += entry; out += '\n'; }
        }
        wipe(line->data, std::strlen(line->data));
    }
    curl_slist_free_all(lines);
    forget(entry);
    if (oversized) forget(out);
    return out;
}

bool CurlHttp::restore(std::string_view records) {
    if (!session_ || records.empty() || records.size() > SessionLimit) return false;
    clear();
    if (curl_easy_setopt(session_, CURLOPT_COOKIEFILE, "") != CURLE_OK) return false;
    std::string entry;
    bool inserted = false;
    while (!records.empty()) {
        const auto end = records.find('\n');
        if (end == std::string_view::npos || !sessionCookie(records.substr(0, end), entry) ||
            curl_easy_setopt(session_, CURLOPT_COOKIELIST, entry.c_str()) != CURLE_OK) {
            forget(entry);
            clear();
            return false;
        }
        records.remove_prefix(end + 1);
        inserted = true;
    }
    forget(entry);
    return inserted;
}

HttpResponse CurlHttp::send(const HttpRequest& r, const std::atomic_bool& cancel, BodySink* sink) {
    if (cancel.load()) return {{}, {}, {Error::Cancelled}};
    if (!routeAllows(r.route, r.url)) return {{}, {}, {Error::Link}};
    const bool media = r.route == Route::Media;
    const bool avatar = r.route == Route::Avatar;
    const bool binary = media || avatar;
    const bool quarkImage = avatar && mediaCookies(r.url);
    const bool withCookies = !binary || (media && mediaCookies(r.url)) || quarkImage;
    CURL* easy = withCookies ? session_ : media_;
    if (!easy) return {{}, {}, {Error::HttpStartup}};
    curl_easy_reset(easy);
    Exchange ctx{{}, cancel, sink};
    curl_slist* list = nullptr;
    auto header = [&list](const char* line) {
        auto* extra = curl_slist_append(list, line);
        if (extra) list = extra;
        return extra != nullptr;
    };
    const auto ifRange = r.ifRange.empty() ? "" : "If-Range: " + r.ifRange;
    const auto* accept = avatar ? "Accept: image/jpeg, image/png, image/webp, image/*;q=0.5" :
                         media ? "Accept: */*" : "Accept: application/json, text/plain, */*";
    const bool built = header(accept) &&
                       header("Accept-Language: zh-CN,zh;q=0.9") &&
                       (r.route != Route::Drive || header("Origin: https://pan.quark.cn")) &&
                       (r.body.empty() || header("Content-Type: application/json")) &&
                       (!binary || header("Accept-Encoding: identity")) &&
                       (ifRange.empty() || header(ifRange.c_str()));
    std::unique_ptr<curl_slist, HeaderDelete> owned(list);
    if (!built) return {{}, {}, {Error::HttpStartup, 0, CURLE_OUT_OF_MEMORY}};

    CURLcode setup = CURLE_OK;
    const auto set = [easy, &setup](CURLoption key, auto value) {
        if (setup == CURLE_OK) setup = curl_easy_setopt(easy, key, value);
    };
    set(CURLOPT_URL, r.url.c_str());
    set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_PROXY, "");
    set(CURLOPT_VERBOSE, 0L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
    set(CURLOPT_CAINFO, static_cast<const char*>(nullptr));
    set(CURLOPT_CAPATH, static_cast<const char*>(nullptr));
    const auto timeout = r.timeoutMs > 0 ? r.timeoutMs : media ? 0L : 18000L;
    set(CURLOPT_CONNECTTIMEOUT_MS, timeout > 0 ? std::min(10000L, timeout) : 10000L);
    set(CURLOPT_TIMEOUT_MS, timeout);
    set(CURLOPT_LOW_SPEED_LIMIT, 64L);
    set(CURLOPT_LOW_SPEED_TIME, 25L);
    set(CURLOPT_BUFFERSIZE, media ? 128L * 1024 : 16L * 1024);
    set(CURLOPT_TCP_NODELAY, 1L);
    set(CURLOPT_TCP_KEEPALIVE, 1L);
    if (media) set(CURLOPT_SOCKOPTFUNCTION, tuneMediaSocket);
    set(CURLOPT_HTTPHEADER, list);
    if (!avatar || quarkImage) set(CURLOPT_REFERER, "https://pan.quark.cn/");
    set(CURLOPT_USERAGENT, media || r.route == Route::Drive || quarkImage ? DriveUserAgent : WebAgent);
    set(CURLOPT_HEADERFUNCTION, headers);
    set(CURLOPT_HEADERDATA, &ctx);
    set(CURLOPT_WRITEFUNCTION, receive);
    set(CURLOPT_WRITEDATA, &ctx);
    set(CURLOPT_NOPROGRESS, 0L);
    set(CURLOPT_XFERINFOFUNCTION, transferring);
    set(CURLOPT_XFERINFODATA, &ctx);
    // CURLOPT_COOKIEJAR is never set. Cross-provider downloads use another handle with no cookies.
    if (withCookies) {
        set(CURLOPT_COOKIEFILE, "");
#if defined(QDNX_NATIVE_NET)
        if (cookies_) set(CURLOPT_SHARE, cookies_);
#endif
    } else if (cdnShare_) {
        set(CURLOPT_SHARE, cdnShare_);
    }
    if (!binary) set(CURLOPT_ACCEPT_ENCODING, "");
    if (!r.range.empty()) set(CURLOPT_RANGE, r.range.c_str());
    if (!r.body.empty()) {
        set(CURLOPT_POST, 1L);
        set(CURLOPT_POSTFIELDS, r.body.c_str());
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(r.body.size()));
    }

    if (setup != CURLE_OK) {
        curl_easy_reset(easy);
        return {{}, {}, {Error::HttpStartup, 0, setup}};
    }
    const auto code = curl_easy_perform(easy);
    long status = 0;
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
    if (ctx.result.headers.status != status) ctx.result.headers.invalid = true;
    ctx.result.headers.status = status;
    if (r.measure) ctx.result.timing = transferTiming(easy);
    curl_easy_reset(easy);
    if (cancel.load()) ctx.result.error = {Error::Cancelled};
    else if (ctx.overflow) ctx.result.error = {Error::Format};
    else if (code != CURLE_OK && !(code == CURLE_WRITE_ERROR && ctx.skipped))
        ctx.result.error = transportError(code);
    return std::move(ctx.result);
}

Problem CurlHttp::downloadParallel(const ParallelDownloadSpec& spec, Output& out, Progress& progress,
                                   const std::atomic_bool& cancel, Tick* writeUs, Tick (*now)()) {
    if (cancel.load()) return {Error::Cancelled};
    if (!routeAllows(Route::Media, spec.url) || !spec.totalSize || !spec.chunkBytes || !spec.connections)
        return {Error::Link};
    if (!out.supportsRandomWrite()) return {Error::Write};
    if (spec.etag.empty() || !headerValue(spec.etag, 1024)) return {Error::NoRange};
    const bool withCookies = mediaCookies(spec.url);
#if defined(QDNX_NATIVE_NET)
    if (withCookies && !cookies_) return {Error::HttpStartup};
#else
    if (withCookies) return {Error::HttpStartup};
#endif

    struct Chunk {
        std::uint64_t start = 0;
        std::uint64_t end = 0;
        unsigned retries = 0;
    };
    struct ParallelLeg {
        CURL* easy = nullptr;
        bool active = false;
        Chunk chunk{};
        std::string rangeStr;
        HttpHeaders headers{};
        bool endHeaders = false;
        bool startedBody = false;
        std::uint64_t chunkGot = 0;
        std::uint64_t chunkFlushed = 0;
        std::vector<char> stage;
        Problem error{};
        const ParallelDownloadSpec* spec = nullptr;
        Output* out = nullptr;
        Progress* progress = nullptr;
        const std::atomic_bool* cancel = nullptr;
        Tick* writeUs = nullptr;
        Tick (*now)() = nullptr;

        static Problem flush(ParallelLeg& leg) {
            if (leg.stage.empty()) return {};
            const auto t0 = leg.writeUs && leg.now ? leg.now() : 0;
            const auto err = leg.out->writeAt(leg.chunk.start + leg.chunkFlushed, leg.stage.data(), leg.stage.size());
            if (leg.writeUs && leg.now) *leg.writeUs += leg.now() - t0;
            if (err) return err;
            leg.chunkFlushed += leg.stage.size();
            leg.stage.clear();
            return {};
        }

        static std::size_t onHeader(char* bytes, std::size_t unit, std::size_t count, void* opaque) {
            auto& leg = *static_cast<ParallelLeg*>(opaque);
            const auto n = unit * count;
            if (leg.cancel->load()) return 0;
            const auto raw = trim(std::string_view(bytes, n));
            return parseHeaderLine(leg.headers, leg.endHeaders, leg.startedBody, raw) ? n : 0;
        }

        static std::size_t onWrite(char* bytes, std::size_t unit, std::size_t count, void* opaque) {
            auto& leg = *static_cast<ParallelLeg*>(opaque);
            const auto n = unit * count;
            if (leg.cancel->load()) { leg.error = {Error::Cancelled}; return 0; }
            const auto expected = leg.chunk.end - leg.chunk.start + 1;
            if (!leg.startedBody) {
                const auto& h = leg.headers;
                if (h.status == 200) { leg.error = {Error::NoRange, 200}; return 0; }
                if (isRedirect(h.status)) { leg.error = {Error::Changed, h.status}; return 0; }
                if (h.status != 206) {
                    leg.error = httpProblem(Route::Media, h.status);
                    if (!leg.error) leg.error = {Error::Changed, h.status};
                    return 0;
                }
                const auto checked = checkSlice(h, leg.spec->totalSize, leg.chunk.start, leg.chunk.end, leg.spec->etag);
                if (!checked) { leg.error = checked.error; return 0; }
                if (checked.value.length != expected) { leg.error = {Error::Changed, 206}; return 0; }
                leg.startedBody = true;
            }
            if (!n) return 0;
            if (n > expected - leg.chunkGot) { leg.error = {Error::Changed}; return 0; }
            leg.stage.insert(leg.stage.end(), bytes, bytes + n);
            leg.chunkGot += n;
            leg.progress->done.fetch_add(n, std::memory_order_relaxed);
            if (leg.stage.size() >= ParallelFlushBytes) {
                if (auto err = flush(leg)) { leg.error = err; return 0; }
            }
            return n;
        }

        static int onProgress(void* opaque, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
            return static_cast<ParallelLeg*>(opaque)->cancel->load() ? 1 : 0;
        }
    };

    std::deque<Chunk> pending;
    for (std::uint64_t pos = 0; pos < spec.totalSize;) {
        const auto len = std::min<std::uint64_t>(spec.chunkBytes, spec.totalSize - pos);
        pending.push_back({pos, pos + len - 1, 0});
        pos += len;
    }
    const std::size_t maxLegs = std::min<std::size_t>({spec.connections, std::size_t{4}, pending.size()});

    curl_slist* rawHeaders = nullptr;
    auto addHeader = [&rawHeaders](const char* line) {
        auto* next = curl_slist_append(rawHeaders, line);
        if (next) rawHeaders = next;
        return next != nullptr;
    };
    const std::string ifRange = "If-Range: " + spec.etag;
    const bool builtHeaders = addHeader("Accept: */*") &&
                              addHeader("Accept-Language: zh-CN,zh;q=0.9") &&
                              addHeader("Accept-Encoding: identity") &&
                              addHeader(ifRange.c_str());
    std::unique_ptr<curl_slist, HeaderDelete> reqHeaders(rawHeaders);
    if (!builtHeaders) return {Error::HttpStartup, 0, CURLE_OUT_OF_MEMORY};

    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!multi) return {Error::HttpStartup};
    curl_multi_setopt(multi.get(), CURLMOPT_MAXCONNECTS, static_cast<long>(maxLegs * 2));

    std::vector<std::unique_ptr<ParallelLeg>> legs;
    legs.reserve(maxLegs);
    struct Cleanup {
        CURLM* m;
        std::vector<std::unique_ptr<ParallelLeg>>& all;
        ~Cleanup() {
            for (auto& leg : all) {
                if (!leg) continue;
                if (leg->active && leg->easy) curl_multi_remove_handle(m, leg->easy);
                if (leg->easy) curl_easy_cleanup(leg->easy);
                forget(leg->headers.location);
            }
        }
    } cleanup{multi.get(), legs};

    for (std::size_t i = 0; i < maxLegs; ++i) {
        auto leg = std::make_unique<ParallelLeg>();
        leg->spec = &spec;
        leg->out = &out;
        leg->progress = &progress;
        leg->cancel = &cancel;
        leg->writeUs = writeUs;
        leg->now = now;
        leg->stage.reserve(ParallelFlushBytes + 128 * 1024);
        leg->easy = curl_easy_init();
        if (!leg->easy) return {Error::HttpStartup};

        CURLcode rc = CURLE_OK;
        const auto set = [&](CURLoption opt, auto val) {
            if (rc == CURLE_OK) rc = curl_easy_setopt(leg->easy, opt, val);
        };
        set(CURLOPT_URL, spec.url.c_str());
        set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
        set(CURLOPT_FOLLOWLOCATION, 0L);
        set(CURLOPT_PROXY, "");
        set(CURLOPT_VERBOSE, 0L);
        set(CURLOPT_NOSIGNAL, 1L);
        set(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
        set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CAINFO, static_cast<const char*>(nullptr));
        set(CURLOPT_CAPATH, static_cast<const char*>(nullptr));
        set(CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        set(CURLOPT_LOW_SPEED_LIMIT, 64L);
        set(CURLOPT_LOW_SPEED_TIME, 25L);
        set(CURLOPT_BUFFERSIZE, 128L * 1024);
        set(CURLOPT_TCP_NODELAY, 1L);
        set(CURLOPT_TCP_KEEPALIVE, 1L);
        set(CURLOPT_SOCKOPTFUNCTION, tuneMediaSocket);
        set(CURLOPT_HTTPHEADER, reqHeaders.get());
        set(CURLOPT_REFERER, "https://pan.quark.cn/");
        set(CURLOPT_USERAGENT, DriveUserAgent);
        set(CURLOPT_HEADERFUNCTION, ParallelLeg::onHeader);
        set(CURLOPT_HEADERDATA, leg.get());
        set(CURLOPT_WRITEFUNCTION, ParallelLeg::onWrite);
        set(CURLOPT_WRITEDATA, leg.get());
        set(CURLOPT_NOPROGRESS, 0L);
        set(CURLOPT_XFERINFOFUNCTION, ParallelLeg::onProgress);
        set(CURLOPT_XFERINFODATA, leg.get());
        set(CURLOPT_PRIVATE, leg.get());
        if (withCookies) {
#if defined(QDNX_NATIVE_NET)
            set(CURLOPT_SHARE, cookies_);
            set(CURLOPT_COOKIEFILE, "");
#endif
        } else if (cdnShare_) {
            set(CURLOPT_SHARE, cdnShare_);
        }
        if (rc != CURLE_OK) return {Error::HttpStartup, 0, rc};
        legs.push_back(std::move(leg));
    }

    std::size_t activeCount = 0;
    auto dispatch = [&](ParallelLeg& leg) -> Problem {
        if (pending.empty()) return {};
        leg.chunk = pending.front();
        pending.pop_front();
        leg.rangeStr = std::to_string(leg.chunk.start) + "-" + std::to_string(leg.chunk.end);
        forget(leg.headers.location);
        leg.headers = {};
        leg.endHeaders = false;
        leg.startedBody = false;
        leg.chunkGot = 0;
        leg.chunkFlushed = 0;
        leg.stage.clear();
        leg.error = {};
        if (curl_easy_setopt(leg.easy, CURLOPT_RANGE, leg.rangeStr.c_str()) != CURLE_OK ||
            curl_multi_add_handle(multi.get(), leg.easy) != CURLM_OK) {
            return {Error::HttpStartup};
        }
        leg.active = true;
        ++activeCount;
        return {};
    };

    for (auto& leg : legs) {
        if (auto err = dispatch(*leg)) return err;
    }

    Problem fatal{};
    std::uint64_t completedBytes = 0;
    while (activeCount > 0 && !fatal && !cancel.load()) {
        int running = 0;
        const auto action = curl_multi_perform(multi.get(), &running);
        if (action == CURLM_CALL_MULTI_PERFORM) continue;
        if (action != CURLM_OK) { fatal = {Error::Network}; break; }

        int queued = 0;
        bool dispatched = false;
        while (auto* msg = curl_multi_info_read(multi.get(), &queued)) {
            if (msg->msg != CURLMSG_DONE) continue;
            char* priv = nullptr;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &priv);
            auto* leg = reinterpret_cast<ParallelLeg*>(priv);
            if (!leg) continue;

            const CURLcode code = msg->data.result;
            long status = 0;
            curl_easy_getinfo(leg->easy, CURLINFO_RESPONSE_CODE, &status);
            if (leg->headers.status != status) leg->headers.invalid = true;
            leg->headers.status = status;

            curl_multi_remove_handle(multi.get(), leg->easy);
            leg->active = false;
            --activeCount;

            if (fatal || cancel.load()) continue;

            const auto expected = leg->chunk.end - leg->chunk.start + 1;
            if (code == CURLE_OK && !leg->error && leg->startedBody && !leg->headers.invalid &&
                leg->chunkGot == expected) {
                if (auto err = ParallelLeg::flush(*leg)) { fatal = err; continue; }
                completedBytes += expected;
                if (!pending.empty()) {
                    if (auto err = dispatch(*leg)) { fatal = err; continue; }
                    dispatched = true;
                }
            } else {
                Problem p{};
                if (cancel.load()) p = {Error::Cancelled};
                else if (leg->error) p = leg->error;
                else if (status == 200) p = {Error::NoRange, 200};
                else if (isRedirect(status)) p = {Error::Changed, status};
                else if (status >= 400) p = httpProblem(Route::Media, status);
                else if (code != CURLE_OK) p = transportError(code);
                else p = {Error::Changed, status};

                const bool retryable = (p.kind == Error::Network || p.kind == Error::Timeout) &&
                                       leg->chunk.retries < 2 && !cancel.load();
                if (retryable) {
                    const auto unflushed = leg->chunkGot - leg->chunkFlushed;
                    if (unflushed) progress.done.fetch_sub(unflushed, std::memory_order_relaxed);
                    completedBytes += leg->chunkFlushed;
                    leg->stage.clear();
                    if (leg->chunkFlushed < expected) {
                        pending.push_front({leg->chunk.start + leg->chunkFlushed, leg->chunk.end,
                                            leg->chunk.retries + 1});
                    }
                    if (!pending.empty()) {
                        if (auto err = dispatch(*leg)) { fatal = err; continue; }
                        dispatched = true;
                    }
                } else {
                    fatal = p;
                }
            }
        }
        if (activeCount == 0 || fatal || cancel.load()) break;
        if (dispatched) continue;
        if (curl_multi_poll(multi.get(), nullptr, 0, 20, nullptr) != CURLM_OK) {
            fatal = {Error::Network};
            break;
        }
    }

    if (cancel.load()) return {Error::Cancelled};
    if (fatal) return fatal;
    if (completedBytes != spec.totalSize) return {Error::Changed};
    return {};
}

#if defined(QDNX_RANGE_DIAG)
void CurlHttp::measureRanges(RangeBatch& legs, std::size_t count, const std::atomic_bool& cancel) {
    if (!count || count > legs.size()) return;
    const auto fail = [&](Problem p) {
        for (std::size_t i = 0; i < count; ++i) legs[i].reply.error = p;
    };
    if (cancel.load()) { fail({Error::Cancelled}); return; }

    // An isolated pool: never touch the easy handles used by normal saves or
    // playback. Force separate HTTP/1.1 sockets, not HTTP/2 streams or reuse.
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!multi) { fail({Error::HttpStartup}); return; }
    std::array<Exchange,2> ctx{{{{}, cancel, nullptr}, {{}, cancel, nullptr}}};
    std::array<std::unique_ptr<curl_slist,HeaderDelete>,2> requestHeaders;
    const auto cleanupEasy = [](CURL* p) { curl_easy_cleanup(p); };
    std::array<std::unique_ptr<CURL,decltype(cleanupEasy)>,2> easy{{{nullptr, cleanupEasy}, {nullptr, cleanupEasy}}};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& r = legs[i].request;
        if (r.route != Route::Media || !routeAllows(Route::Media, r.url) || r.url != legs[0].request.url ||
            !r.body.empty() || r.range.empty() || r.timeoutMs <= 0 || !legs[i].sink ||
            (!r.ifRange.empty() && !headerValue(r.ifRange, 1024))) { fail({Error::Link}); return; }
        const bool withCookies = mediaCookies(r.url);
        if (withCookies && !cookies_) { fail({Error::HttpStartup}); return; }
        ctx[i].sink = legs[i].sink;
        easy[i].reset(curl_easy_init());
        if (!easy[i]) { fail({Error::HttpStartup}); return; }
        const auto append = [&](const char* line) {
            auto* list = curl_slist_append(requestHeaders[i].get(), line);
            if (!list) return false;
            requestHeaders[i].release();
            requestHeaders[i].reset(list);
            return true;
        };
        if (!append("Accept: */*") || !append("Accept-Language: zh-CN,zh;q=0.9") || !append("Accept-Encoding: identity") ||
            (!r.ifRange.empty() && !append(("If-Range: " + r.ifRange).c_str()))) {
            fail({Error::HttpStartup}); return;
        }
        CURLcode code = CURLE_OK;
        const auto set = [&](CURLoption option, auto value) {
            if (code == CURLE_OK) code = curl_easy_setopt(easy[i].get(), option, value);
        };
        set(CURLOPT_URL, r.url.c_str());
        set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
        set(CURLOPT_FOLLOWLOCATION, 0L);
        set(CURLOPT_PROXY, "");
        set(CURLOPT_VERBOSE, 0L);
        set(CURLOPT_NOSIGNAL, 1L);
        set(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
        set(CURLOPT_FRESH_CONNECT, 1L);
        set(CURLOPT_FORBID_REUSE, 1L);
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
        set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CAINFO, static_cast<const char*>(nullptr));
        set(CURLOPT_CAPATH, static_cast<const char*>(nullptr));
        set(CURLOPT_CONNECTTIMEOUT_MS, std::min(10000L, r.timeoutMs));
        set(CURLOPT_TIMEOUT_MS, r.timeoutMs);
        set(CURLOPT_BUFFERSIZE, 128L * 1024);
        set(CURLOPT_TCP_NODELAY, 1L);
        set(CURLOPT_SOCKOPTFUNCTION, tuneMediaSocket);
        set(CURLOPT_HTTPHEADER, requestHeaders[i].get());
        set(CURLOPT_REFERER, "https://pan.quark.cn/");
        set(CURLOPT_USERAGENT, DriveUserAgent);
        set(CURLOPT_RANGE, r.range.c_str());
        set(CURLOPT_HEADERFUNCTION, headers);
        set(CURLOPT_HEADERDATA, &ctx[i]);
        set(CURLOPT_WRITEFUNCTION, receive);
        set(CURLOPT_WRITEDATA, &ctx[i]);
        set(CURLOPT_NOPROGRESS, 0L);
        set(CURLOPT_XFERINFOFUNCTION, transferring);
        set(CURLOPT_XFERINFODATA, &ctx[i]);
        if (withCookies) {
            set(CURLOPT_SHARE, cookies_);
            set(CURLOPT_COOKIEFILE, ""); // Only existing first-party session, no export or cookie jar.
        } else if (cdnShare_) {
            set(CURLOPT_SHARE, cdnShare_);
        }
        if (code != CURLE_OK) { fail({Error::HttpStartup, 0, code}); return; }
    }

    std::size_t added = 0;
    for (; added < count; ++added)
        if (curl_multi_add_handle(multi.get(), easy[added].get()) != CURLM_OK) break;
    if (added != count) {
        for (std::size_t i = 0; i < added; ++i) curl_multi_remove_handle(multi.get(), easy[i].get());
        fail({Error::HttpStartup});
        return;
    }
    std::array<bool,2> finished{};
    std::array<CURLcode,2> codes{};
    while (!cancel.load()) {
        int running = 0;
        const auto action = curl_multi_perform(multi.get(), &running);
        if (action == CURLM_CALL_MULTI_PERFORM) continue;
        if (action != CURLM_OK) break;
        int queued = 0;
        bool bad = false;
        while (auto* event = curl_multi_info_read(multi.get(), &queued)) if (event->msg == CURLMSG_DONE) {
            for (std::size_t i = 0; i < count; ++i) if (easy[i].get() == event->easy_handle) {
                finished[i] = true;
                codes[i] = event->data.result;
                bad |= codes[i] != CURLE_OK || ctx[i].result.headers.status != 206;
                break;
            }
        }
        if (!running || bad || curl_multi_poll(multi.get(), nullptr, 0, 70, nullptr) != CURLM_OK) break;
    }

    for (std::size_t i = 0; i < count; ++i) {
        auto& r = ctx[i].result;
        long status = 0;
        curl_easy_getinfo(easy[i].get(), CURLINFO_RESPONSE_CODE, &status);
        if (r.headers.status != status) r.headers.invalid = true;
        r.headers.status = status;
        if (cancel.load()) r.error = {Error::Cancelled};
        else if (!finished[i]) r.error = {Error::Network};
        else if (codes[i] != CURLE_OK && !(codes[i] == CURLE_WRITE_ERROR && ctx[i].skipped))
            r.error = transportError(codes[i]);
        r.timing = transferTiming(easy[i].get());
        legs[i].reply = std::move(r);
        curl_multi_remove_handle(multi.get(), easy[i].get());
    }
}
#endif

SdOutput::SdOutput(std::string_view name) : clean_(cloud::safeFileName(name)) {}

SdOutput::~SdOutput() {
    stopWriter(true);
    if (opened_) fsFileClose(&file_);
    if (!temp_.empty() && fs_) {
        FsPath p;
        if (p.set(temp_) && R_SUCCEEDED(fsFsDeleteFile(fs_, p.buf))) {
            // Persist the removal so an aborted download leaves no half-written .part behind.
            (void)fsFsCommit(fs_);
        }
    }
}

void SdOutput::stopWriter(bool abort) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (abort) aborted_ = true;
        closing_ = true;
    }
    cv_.notify_all();
    if (writer_.joinable()) writer_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    queuedBytes_ = 0;
}

void SdOutput::writerLoop() {
    for (;;) {
        WriteJob job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return aborted_ || !queue_.empty() || closing_; });
            if (aborted_) return;
            if (queue_.empty()) {
                if (closing_) return;
                continue;
            }
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        const Result rc = job.data.empty() ? 0 : writeFileSafe(&file_, job.offset, job.data.data(), job.data.size());
        const bool ok = R_SUCCEEDED(rc);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            queuedBytes_ -= job.data.size();
            if (!ok && !writeError_) writeError_ = {Error::Write, 0, rc};
        }
        cv_.notify_all();
        if (!ok) return;
    }
}

Problem SdOutput::enqueue(std::uint64_t offset, std::vector<char>&& block) {
    const auto n = block.size();
    if (!n) return {};
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] {
        return aborted_ || static_cast<bool>(writeError_) || queuedBytes_ < SdMaxQueuedBytes || queue_.empty();
    });
    if (writeError_) return writeError_;
    if (aborted_) return {Error::Write};
    queue_.push_back({offset, std::move(block)});
    queuedBytes_ += n;
    written_ += n;
    lock.unlock();
    cv_.notify_one();
    return {};
}

Problem SdOutput::open(std::uint64_t size) {
    if (size > cloud::MaxFile) return {Error::TooLarge};
    if (!ensureDir("sdmc:/switch") || !ensureDir(cloud::Directory) || !ensureDir(cloud::DownloadDirectory))
        return {Error::Write};
    fs_ = fsdevGetDeviceFileSystem("sdmc");
    FsPath dirPath;
    if (!fs_ || !dirPath.set(DownloadPath)) return {Error::NoSpace};
    s64 free = 0;
    if (R_FAILED(fsFsGetFreeSpace(fs_, dirPath.buf, &free)) ||
        free < 0 || static_cast<std::uint64_t>(free) < size + 1024 * 1024) return {Error::NoSpace};
    auto path = std::string(DownloadPath) + "/qdnx-" + nonce() + ".part";
    FsPath tempPath;
    if (!tempPath.set(path)) return {Error::Write};
    // Preallocate full file size so random-offset parallel writes avoid FAT cluster thrashing.
    bool preallocated = R_SUCCEEDED(fsFsCreateFile(fs_, tempPath.buf, static_cast<s64>(size), 0));
    if (!preallocated) {
        Result rc = fsFsCreateFile(fs_, tempPath.buf, 0, 0);
        if (R_FAILED(rc)) return {Error::Write, 0, rc};
    }
    temp_ = std::move(path);
    Result openRc = fsFsOpenFile(fs_, tempPath.buf, FsOpenMode_Write | FsOpenMode_Append, &file_);
    if (R_FAILED(openRc)) return {Error::Write, 0, openRc};
    if (!preallocated && size > 0) {
        (void)fsFileSetSize(&file_, static_cast<s64>(size));
    }
    opened_ = true;
    expected_ = size;
    seqOffset_ = 0;
    written_ = 0;
    writeError_ = {};
    closing_ = false;
    aborted_ = false;
    queuedBytes_ = 0;
    stage_.clear();
    try {
        writer_ = std::thread(&SdOutput::writerLoop, this);
    } catch (...) {
        fsFileClose(&file_);
        opened_ = false;
        return {Error::ThreadCreate};
    }
    return {};
}

Problem SdOutput::write(const char* data, std::size_t bytes) {
    if (!opened_ || bytes > expected_ - (seqOffset_ + stage_.size())) return {Error::Write};
    while (bytes > 0) {
        if (stage_.empty()) {
            stage_.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(SdStageBytes, expected_ - seqOffset_)));
        }
        const auto room = SdStageBytes > stage_.size() ? SdStageBytes - stage_.size() : 0;
        const auto take = room ? std::min(bytes, room) : bytes;
        stage_.insert(stage_.end(), data, data + take);
        data += take;
        bytes -= take;
        if (stage_.size() >= SdStageBytes) {
            const auto off = seqOffset_;
            seqOffset_ += stage_.size();
            std::vector<char> block;
            block.swap(stage_);
            if (auto err = enqueue(off, std::move(block))) return err;
        }
    }
    return {};
}

Problem SdOutput::writeAt(std::uint64_t offset, const char* data, std::size_t bytes) {
    if (!opened_ || offset > expected_ || bytes > expected_ - offset) return {Error::Write};
    if (!bytes) return {};
    std::vector<char> block(data, data + bytes);
    return enqueue(offset, std::move(block));
}

ResultOf<std::string> SdOutput::finish() {
    if (!opened_) return {{}, {Error::Write}};
    if (!stage_.empty()) {
        const auto off = seqOffset_;
        seqOffset_ += stage_.size();
        std::vector<char> block;
        block.swap(stage_);
        if (auto err = enqueue(off, std::move(block))) {
            stopWriter(true);
            return {{}, err};
        }
    }
    stopWriter(false);
    if (writeError_) return {{}, writeError_};
    if (expected_ != written_) return {{}, {Error::Write}};
    if (const Result rc = fsFileFlush(&file_); R_FAILED(rc)) return {{}, {Error::Write, 0, rc}};
    s64 actual = 0;
    if (const Result rc = fsFileGetSize(&file_, &actual);
        R_FAILED(rc) || actual < 0 || static_cast<std::uint64_t>(actual) != expected_) {
        return {{}, {Error::Write, 0, R_FAILED(rc) ? rc : 0}};
    }
    fsFileClose(&file_);
    opened_ = false;
    // SD card directory metadata lives in a write-back cache. libnx requires a commit after
    // file writes/closes; without it fsFsRenameFile can succeed while the entry never reaches
    // the medium, leaving the "saved" file missing from other browsers or after a reboot.
    if (const Result rc = fsFsCommit(fs_); R_FAILED(rc)) return {{}, {Error::Write, 0, rc}};
    FsPath tempPath;
    if (!tempPath.set(temp_)) return {{}, {Error::Write}};
    Result lastRenameRc = 0;
    auto tryRename = [&](std::string_view baseName, unsigned limit, std::string& savedName) -> bool {
        for (unsigned suffix = 0; suffix < limit; ++suffix) {
            auto name = cloud::sizedName(baseName, suffix);
            FsPath destPath;
            if (!destPath.set(std::string(DownloadPath) + "/" + name)) return false;
            FsDirEntryType type;
            if (R_SUCCEEDED(fsFsGetEntryType(fs_, destPath.buf, &type))) continue;
            const Result rc = fsFsRenameFile(fs_, tempPath.buf, destPath.buf);
            if (R_SUCCEEDED(rc)) {
                // Commit the rename and confirm the final entry is visible before reporting success.
                const Result commitRc = fsFsCommit(fs_);
                if (R_FAILED(commitRc)) { lastRenameRc = commitRc; return false; }
                FsDirEntryType savedType{};
                if (R_FAILED(fsFsGetEntryType(fs_, destPath.buf, &savedType))) return false;
                savedName = std::move(name);
                return true;
            }
            lastRenameRc = rc;
            if (R_FAILED(fsFsGetEntryType(fs_, destPath.buf, &type))) return false;
        }
        return false;
    };
    std::string finalName;
    if (tryRename(clean_, 1000, finalName) || tryRename(asciiFallbackName(clean_), 100, finalName)) {
        temp_.clear();
        return {std::move(finalName), {}};
    }
    return {{}, {Error::Write, 0, lastRenameRc}};
}

}
