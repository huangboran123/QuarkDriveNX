// Provider boundary for wiliwili's native libmpv/FFmpeg stream path.
// No proxy, separate worker, disk writes, packet cache or account export.
#include "qdnx_native_io.hpp"
#include "qdnx_native_http.hpp"
#include "qdnx_linear_http.hpp"
#include "qdnx_switch.hpp"
#if defined(QDNX_HLS_ONE_GET)
#include "qdnx_hls_stream.hpp"
#endif

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
}
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

struct URLContext;
struct mbedtls_x509_crt;
extern "C" int ffio_open_whitelist(AVIOContext**,const char*,int,const AVIOInterruptCB*,AVDictionary**,const char*,const char*);
extern "C" int __real_ffurl_open_whitelist(URLContext**,const char*,int,const AVIOInterruptCB*,AVDictionary**,
                                          const char*,const char*,URLContext*);
extern "C" int __real_avio_open2(AVIOContext**,const char*,int,const AVIOInterruptCB*,AVDictionary**);
extern "C" int __real_avio_close(AVIOContext*);
extern "C" int __real_mbedtls_x509_crt_parse_file(mbedtls_x509_crt*,const char*);
extern "C" int mbedtls_x509_crt_parse_der(mbedtls_x509_crt*,const unsigned char*,std::size_t);

namespace qdnx {
struct AuthorizedMediaAccess {
    using Account=Client;using File=RemoteFile;
    static std::string& address(RemoteFile& f){return f.address_;}
    static std::string& etag(RemoteFile& f){return f.etag_;}
#if defined(QDNX_HLS_ONE_GET)
    static RemoteFile segment(std::string_view url){
        RemoteFile f;
        f.address_=url;f.hlsPart_=true;
        return f;
    }
#endif
    static bool allows(const RemoteFile& f,std::string_view url){
        return routeAllows(Route::Media,url) && (!f.hlsPart_ || hlsMediaUrl(url));
    }
    static void delivered(RemoteFile& f){f.read_=true;}
    static bool renew(Client& c,RemoteFile& f,const std::atomic_bool& cancel){
        if(f.renewed_ || f.hlsPart_ || f.id_.empty() || !f.read_)return false;
        f.renewed_=true;
        auto fresh=c.openRemote({f.id_,{},f.size_,false},cancel);
        if(!fresh)return false;
        forget(f.address_);f.address_=std::move(fresh.value.address_);return true;
    }
    static CURLSH* cookieJar(Client& c) {
        auto* h=dynamic_cast<CurlHttp*>(&c.transport_);
        return h?h->cookies_:nullptr;
    }
    static CURLSH* cdnShare(Client& c) {
        auto* h=dynamic_cast<CurlHttp*>(&c.transport_);
        return h?h->cdnShare_:nullptr;
    }
};

namespace {
namespace nh=nativehttp;
using Access=AuthorizedMediaAccess;
constexpr int AvioBytes=128*1024;
constexpr int CertFailure=-0x3000; // mbedTLS X.509 failure, never treat missing trust as success
std::atomic<NativeMediaPath> mediaPath{NativeMediaPath::Idle};
std::atomic<std::uint64_t> nextSource{1};

// libavformat invokes all nested network opens synchronously on the reader.
// Keep the signed HTTPS host pinned even inside redirect/reconnect/seek.
// Serialize only our native FFmpeg network operations, never UI/render.
std::atomic<const void*> policyThread{nullptr};
const std::string* policyHost=nullptr;
bool privateFfHere(){
    auto* t=policyThread.load(std::memory_order_acquire);
    return t && t==threadGetSelf();
}
bool safeLowerUrl(std::string_view lower, const char* whitelist, URLContext* parent){
    if(!privateFfHere() || !policyHost || !whitelist || whitelist!=std::string_view(nh::Protocols))
        return false;
    if(!parent)return routeAllows(Route::Media,lower) && !mediaCookies(lower) && hostOf(lower)==*policyHost;
    if(nh::socketFor(lower,*policyHost,"tcp://")){
        // A TLS stream may use TCP; an HTTP redirect may not downgrade to it.
        // libavformat's URLContext AVClass name is its protocol scheme.
        const AVClass* cls=nullptr;
        std::memcpy(&cls,parent,sizeof(cls));
        auto* name=cls&&cls->item_name?cls->item_name(parent):nullptr;
        return name && std::string_view(name)=="tls";
    }
    if(!nh::socketFor(lower,*policyHost,"tls://"))return false;
    uint8_t* location=nullptr;
    const auto found=av_opt_get(parent,"location",AV_OPT_SEARCH_CHILDREN,&location);
    const std::string_view target=location?reinterpret_cast<char*>(location):"";
    const bool ok=found>=0 && routeAllows(Route::Media,target) && !mediaCookies(target) &&
                  hostOf(target)==*policyHost;
    if(location){std::memset(location,0,target.size());av_free(location);}
    return ok;
}
int systemTrust(mbedtls_x509_crt* cert) {
    if(!privateFfHere() || !cert || R_FAILED(sslInitialize(1)))return CertFailure;
    struct End{~End(){sslExit();}} end;
    u32 selector=static_cast<u32>(SslCaCertificateId_All),bytes=0,count=0;
    if(R_FAILED(sslGetCertificateBufSize(&selector,1,&bytes)) || bytes<sizeof(SslBuiltInCertificateInfo) ||
       bytes>2*1024*1024)return CertFailure;
    std::vector<std::uint64_t> block((bytes+7)/8);
    if(R_FAILED(sslGetCertificates(block.data(),bytes,&selector,1,&count)) ||
       !count || count>bytes/sizeof(SslBuiltInCertificateInfo))return CertFailure;
    const auto* a=reinterpret_cast<const SslBuiltInCertificateInfo*>(block.data());
    const auto base=reinterpret_cast<std::uintptr_t>(block.data());
    unsigned imported=0;
    for(unsigned i=0;i<count;++i){
        const auto start=reinterpret_cast<std::uintptr_t>(a[i].cert_data);
        const auto n=a[i].cert_size;
        if(a[i].status!=SslTrustedCertStatus_EnabledTrusted || start<base || start-base>bytes ||
           !n || n>bytes-(start-base))continue;
        if(!mbedtls_x509_crt_parse_der(cert,a[i].cert_data,static_cast<std::size_t>(n)))++imported;
    }
    return imported?0:CertFailure;
}
bool stopped(const std::atomic_bool& stop,const AVIOInterruptCB& cb){
    return stop.load() || (cb.callback && cb.callback(cb.opaque));
}

using LinearHttp=detail::LinearHttp<AuthorizedMediaAccess>;

struct Reading {
    PlaybackIo* io;
    explicit Reading(PlaybackIo* value):io(value){if(io)io->readActive(true);}
    ~Reading(){if(io)io->readActive(false);}
};

bool strongTag(std::string_view tag) {
    return tag.size() >= 2 && tag.front() == '"' && tag.back() == '"' &&
           std::all_of(tag.begin() + 1, tag.end() - 1, [](unsigned char c) {
               return c > 32 && c < 127 && c != '"';
           });
}

// Bounded 4-connection RAM sliding-window prefetcher (4 x 2 MiB = 8 MiB)
// for seekable original media playback. Keeps persistent HTTP/1.1 legs
// saturated ahead of the demuxer while strictly enforcing route, ETag,
// Content-Range, and cookie-isolation invariants.
class ParallelPrefetchReader {
    static constexpr std::size_t NumSlots = 4;
    static constexpr std::size_t SlotBytes = 2 * 1024 * 1024;

    enum class State { Empty, Loading, Ready, Failed };
    struct Slot {
        State state = State::Empty;
        std::uint64_t start = 0;
        std::uint64_t end = 0;
        std::size_t expected = 0;
        std::size_t filled = 0;
        std::vector<unsigned char> data;
        // Feeder-thread-only fields:
        CURL* easy = nullptr;
        bool active = false;
        std::uint64_t reqStart = 0;
        std::string rangeStr;
        nh::Headers headers;
        bool verified = false;
        Problem netError{};
        unsigned retries = 0;
        ParallelPrefetchReader* owner = nullptr;
    };

    Client& client_;
    std::string url_;
    std::string etag_;
    std::uint64_t totalSize_ = 0;
    PlaybackIo* io_ = nullptr;
    const std::atomic_bool& cancel_;
    detail::Interrupt interrupt_;
    bool withCookies_ = false;
    CURLSH* shared_ = nullptr;

    std::atomic_bool stop_{false};
    std::mutex mu_;
    std::condition_variable cv_;
    std::array<Slot, NumSlots> slots_{};
    std::uint64_t cursor_ = 0;
    std::uint64_t nextOffset_ = 0;
    Problem fatalError_{};
    bool feederDone_ = false;
    std::thread feeder_;

    bool shouldStop() const { return stop_.load(std::memory_order_relaxed) || cancel_.load(std::memory_order_relaxed); }

    static std::size_t onHeader(char* bytes, std::size_t unit, std::size_t count, void* ptr) {
        auto& s = *static_cast<Slot*>(ptr);
        if (s.owner->shouldStop()) return 0;
        const auto n = unit * count;
        try { s.headers.line({bytes, n}); } catch (...) { s.netError = {Error::Network}; return 0; }
        return n;
    }

    static std::size_t onWrite(char* bytes, std::size_t unit, std::size_t count, void* ptr) {
        auto& s = *static_cast<Slot*>(ptr);
        if (s.owner->shouldStop()) return 0;
        const auto n = unit * count;
        if (!s.verified) {
            const auto& h = s.headers.values;
            if (!s.headers.complete() || isRedirect(h.status)) {
                s.netError = {Error::Changed, h.status};
                return 0;
            }
            if (h.status == 200) { s.netError = {Error::NoRange, 200}; return 0; }
            if (h.status != 206) {
                s.netError = httpProblem(Route::Media, h.status);
                if (!s.netError) s.netError = {Error::Changed, h.status};
                return 0;
            }
            const auto checked = checkSlice(h, s.owner->totalSize_, s.reqStart, s.end, s.owner->etag_);
            if (!checked) { s.netError = checked.error; return 0; }
            if (checked.value.length != s.end - s.reqStart + 1) {
                s.netError = {Error::Changed, 206};
                return 0;
            }
            s.verified = true;
        }
        if (!n) return 0;
        if (n > s.expected - s.filled) { s.netError = {Error::Changed}; return 0; }
        std::memcpy(s.data.data() + s.filled, bytes, n);
        {
            std::lock_guard<std::mutex> lock(s.owner->mu_);
            s.filled += n;
        }
        if (s.owner->io_) s.owner->io_->receive(n);
        s.owner->cv_.notify_all();
        return n;
    }

    static int onProgress(void* ptr, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        return static_cast<Slot*>(ptr)->owner->shouldStop() ? 1 : 0;
    }

    void feederLoop() {
        struct HeaderFree { void operator()(curl_slist* p) const { if (p) curl_slist_free_all(p); } };
        curl_slist* raw = nullptr;
        auto append = [&raw](const char* line) {
            auto* next = curl_slist_append(raw, line);
            if (next) raw = next;
            return next != nullptr;
        };
        const std::string ifRange = "If-Range: " + etag_;
        const bool built = append("Accept: */*") && append("Accept-Encoding: identity") &&
                           append("Accept-Language: zh-CN,zh;q=0.9") && append(ifRange.c_str());
        std::unique_ptr<curl_slist, HeaderFree> reqHeaders(raw);

        std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
        struct Guard {
            ParallelPrefetchReader* self;
            CURLM* m;
            ~Guard() {
                for (auto& s : self->slots_) {
                    if (m && s.active && s.easy) curl_multi_remove_handle(m, s.easy);
                    if (s.easy) curl_easy_cleanup(s.easy);
                    s.easy = nullptr;
                    s.active = false;
                    s.headers.reset();
                }
                {
                    std::lock_guard<std::mutex> lock(self->mu_);
                    self->feederDone_ = true;
                }
                self->cv_.notify_all();
            }
        } guard{this, multi.get()};

        if (!built || !multi) {
            std::lock_guard<std::mutex> lock(mu_);
            fatalError_ = {Error::HttpStartup};
            return;
        }
        curl_multi_setopt(multi.get(), CURLMOPT_MAXCONNECTS, static_cast<long>(NumSlots * 2));

        for (auto& s : slots_) {
            s.owner = this;
            s.easy = curl_easy_init();
            if (!s.easy) {
                std::lock_guard<std::mutex> lock(mu_);
                fatalError_ = {Error::HttpStartup};
                return;
            }
            CURLcode rc = CURLE_OK;
            auto set = [&](CURLoption opt, auto val) { if (rc == CURLE_OK) rc = curl_easy_setopt(s.easy, opt, val); };
            set(CURLOPT_URL, url_.c_str());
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
            set(CURLOPT_CONNECTTIMEOUT_MS, 9000L);
            set(CURLOPT_LOW_SPEED_LIMIT, 64L);
            set(CURLOPT_LOW_SPEED_TIME, 18L);
            set(CURLOPT_BUFFERSIZE, 128L * 1024);
            set(CURLOPT_TCP_NODELAY, 1L);
            set(CURLOPT_TCP_KEEPALIVE, 1L);
#if defined(__SWITCH__)
            set(CURLOPT_SOCKOPTFUNCTION, detail::tuneMediaSocket);
#endif
            set(CURLOPT_HTTPHEADER, reqHeaders.get());
            set(CURLOPT_REFERER, "https://pan.quark.cn/");
            set(CURLOPT_USERAGENT, DriveUserAgent);
            set(CURLOPT_HEADERFUNCTION, onHeader);
            set(CURLOPT_HEADERDATA, &s);
            set(CURLOPT_WRITEFUNCTION, onWrite);
            set(CURLOPT_WRITEDATA, &s);
            set(CURLOPT_NOPROGRESS, 0L);
            set(CURLOPT_XFERINFOFUNCTION, onProgress);
            set(CURLOPT_XFERINFODATA, &s);
            set(CURLOPT_PRIVATE, &s);
            if (withCookies_) {
                set(CURLOPT_SHARE, shared_);
                set(CURLOPT_COOKIEFILE, "");
            } else if (shared_) {
                set(CURLOPT_SHARE, shared_);
            }
            if (rc != CURLE_OK) {
                std::lock_guard<std::mutex> lock(mu_);
                fatalError_ = {Error::HttpStartup, 0, rc};
                return;
            }
        }

        std::size_t activeCount = 0;
        auto scheduleSlot = [&](Slot& s, std::uint64_t from, std::uint64_t to, bool resume) -> bool {
            if (!resume) {
                std::lock_guard<std::mutex> lock(mu_);
                s.state = State::Loading;
                s.start = from;
                s.end = to;
                s.expected = static_cast<std::size_t>(to - from + 1);
                s.filled = 0;
                s.retries = 0;
            }
            s.reqStart = resume ? (s.start + s.filled) : from;
            s.rangeStr = std::to_string(s.reqStart) + "-" + std::to_string(s.end);
            s.headers.reset();
            s.verified = false;
            s.netError = {};
            if (curl_easy_setopt(s.easy, CURLOPT_RANGE, s.rangeStr.c_str()) != CURLE_OK ||
                curl_multi_add_handle(multi.get(), s.easy) != CURLM_OK) {
                return false;
            }
            s.active = true;
            ++activeCount;
            return true;
        };

        while (!shouldStop()) {
            bool launched = false;
            bool hasFatal = false;
            {
                std::lock_guard<std::mutex> lock(mu_);
                hasFatal = static_cast<bool>(fatalError_);
            }
            if (!hasFatal) {
                for (auto& s : slots_) {
                    if (s.active || nextOffset_ >= totalSize_) continue;
                    bool recycle = false;
                    {
                        std::lock_guard<std::mutex> lock(mu_);
                        recycle = (s.state == State::Empty) || (s.state == State::Ready && s.end < cursor_);
                    }
                    if (!recycle) continue;
                    const auto from = nextOffset_;
                    const auto len = std::min<std::uint64_t>(SlotBytes, totalSize_ - from);
                    const auto to = from + len - 1;
                    if (!scheduleSlot(s, from, to, false)) {
                        std::lock_guard<std::mutex> lock(mu_);
                        if (!fatalError_) fatalError_ = {Error::HttpStartup};
                        hasFatal = true;
                        break;
                    }
                    nextOffset_ = to + 1;
                    launched = true;
                }
            }
            if (hasFatal) break;

            if (activeCount == 0) {
                std::unique_lock<std::mutex> lock(mu_);
                if (shouldStop()) break;
                const bool canRecycle = nextOffset_ < totalSize_ &&
                    std::any_of(slots_.begin(), slots_.end(), [&](const Slot& s) {
                        return s.state == State::Empty || (s.state == State::Ready && s.end < cursor_);
                    });
                if (!canRecycle) cv_.wait_for(lock, std::chrono::milliseconds(50));
                continue;
            }

            int running = 0;
            const auto action = curl_multi_perform(multi.get(), &running);
            if (action == CURLM_CALL_MULTI_PERFORM) continue;
            if (action != CURLM_OK) {
                std::lock_guard<std::mutex> lock(mu_);
                if (!fatalError_) fatalError_ = {Error::Network};
                break;
            }

            int queued = 0;
            bool completedAny = false;
            while (auto* msg = curl_multi_info_read(multi.get(), &queued)) {
                if (msg->msg != CURLMSG_DONE) continue;
                char* priv = nullptr;
                curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &priv);
                auto* s = reinterpret_cast<Slot*>(priv);
                if (!s) continue;

                const CURLcode code = msg->data.result;
                long status = 0;
                curl_easy_getinfo(s->easy, CURLINFO_RESPONSE_CODE, &status);
                if (s->headers.values.status != status) s->headers.values.invalid = true;
                s->headers.values.status = status;

                curl_multi_remove_handle(multi.get(), s->easy);
                s->active = false;
                --activeCount;
                completedAny = true;

                if (shouldStop()) continue;

                if (code == CURLE_OK && !s->netError && s->verified &&
                    !s->headers.values.invalid && s->filled == s->expected) {
                    {
                        std::lock_guard<std::mutex> lock(mu_);
                        s->state = State::Ready;
                    }
                    cv_.notify_all();
                } else {
                    Problem p{};
                    if (s->netError) p = s->netError;
                    else if (status == 200) p = {Error::NoRange, 200};
                    else if (isRedirect(status)) p = {Error::Changed, status};
                    else if (status >= 400) p = httpProblem(Route::Media, status);
                    else if (code == CURLE_OPERATION_TIMEDOUT) p = {Error::Timeout};
                    else if (code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_CONNECT_ERROR) p = {Error::Tls};
                    else if (code != CURLE_OK) p = {Error::Network};
                    else p = {Error::Changed, status};

                    const bool retryable = (p.kind == Error::Network || p.kind == Error::Timeout) &&
                                           s->retries < 2 && s->filled < s->expected && !shouldStop();
                    if (retryable) {
                        ++s->retries;
                        if (!scheduleSlot(*s, s->start, s->end, true)) {
                            std::lock_guard<std::mutex> lock(mu_);
                            s->state = State::Failed;
                            if (!fatalError_) fatalError_ = {Error::HttpStartup};
                            cv_.notify_all();
                        }
                    } else {
                        std::lock_guard<std::mutex> lock(mu_);
                        s->state = State::Failed;
                        if (!fatalError_) fatalError_ = p;
                        cv_.notify_all();
                    }
                }
            }
            if (completedAny || launched || shouldStop()) continue;
            if (activeCount > 0) {
                if (curl_multi_poll(multi.get(), nullptr, 0, 20, nullptr) != CURLM_OK) {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (!fatalError_) fatalError_ = {Error::Network};
                    break;
                }
            }
        }
    }

public:
    ParallelPrefetchReader(Client& c, RemoteFile& f, PlaybackIo* stats, const std::atomic_bool& cancel,
                           detail::Interrupt cb, std::uint64_t startOffset)
        : client_(c), url_(Access::address(f)), etag_(Access::etag(f)), totalSize_(f.size()),
          io_(stats), cancel_(cancel), interrupt_(cb), cursor_(startOffset), nextOffset_(startOffset) {}

    ~ParallelPrefetchReader() {
        stop();
        forget(url_);
    }

    ParallelPrefetchReader(const ParallelPrefetchReader&) = delete;
    ParallelPrefetchReader& operator=(const ParallelPrefetchReader&) = delete;

    bool start() {
        if (!routeAllows(Route::Media, url_) || !totalSize_ || etag_.empty() || nextOffset_ >= totalSize_)
            return false;
        withCookies_ = mediaCookies(url_);
        shared_ = withCookies_ ? Access::cookieJar(client_) : Access::cdnShare(client_);
        if (withCookies_ && !shared_) return false;
        try {
            for (auto& s : slots_) s.data.resize(SlotBytes);
            feeder_ = std::thread(&ParallelPrefetchReader::feederLoop, this);
        } catch (...) {
            return false;
        }
        return true;
    }

    void stop() {
        stop_.store(true, std::memory_order_relaxed);
        cv_.notify_all();
        if (feeder_.joinable()) feeder_.join();
    }

    bool trySeek(std::uint64_t dest) {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& s : slots_) {
            if ((s.state == State::Loading || s.state == State::Ready) &&
                dest >= s.start && dest <= s.end) {
                cursor_ = dest;
                cv_.notify_all();
                return true;
            }
        }
        return false;
    }

    ResultOf<int> read(std::uint64_t pos, unsigned char* out, int count) {
        if (detail::stopped(cancel_, interrupt_)) {
            stop_.store(true, std::memory_order_relaxed);
            cv_.notify_all();
            return {0, {Error::Cancelled}};
        }
        if (pos >= totalSize_) return {0, {}};
        const auto deadline = clockUs() + detail::IoDeadline;
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            if (detail::stopped(cancel_, interrupt_)) {
                stop_.store(true, std::memory_order_relaxed);
                lock.unlock();
                cv_.notify_all();
                return {0, {Error::Cancelled}};
            }
            Slot* hit = nullptr;
            for (auto& s : slots_) {
                if ((s.state == State::Loading || s.state == State::Ready) &&
                    pos >= s.start && pos <= s.end) {
                    hit = &s;
                    break;
                }
            }
            if (hit) {
                const auto rel = static_cast<std::size_t>(pos - hit->start);
                if (hit->filled > rel) {
                    const auto avail = hit->filled - rel;
                    const auto n = std::min<std::size_t>(static_cast<std::size_t>(count), avail);
                    std::memcpy(out, hit->data.data() + rel, n);
                    cursor_ = pos + n;
                    lock.unlock();
                    cv_.notify_all();
                    return {static_cast<int>(n), {}};
                }
                if (hit->state == State::Ready) return {0, {Error::Changed}};
            }
            if (fatalError_) return {0, fatalError_};
            if (feederDone_) return {0, {Error::Network}};
            if (clockUs() >= deadline) {
                stop_.store(true, std::memory_order_relaxed);
                lock.unlock();
                cv_.notify_all();
                return {0, {Error::Timeout}};
            }
            cv_.wait_for(lock, std::chrono::milliseconds(25));
        }
    }
};

class MediaCursor {
    static constexpr std::uint64_t ParallelMinFile = 8ULL * 1024 * 1024;
    std::unique_ptr<LinearHttp> compat_;
    std::unique_ptr<ParallelPrefetchReader> parallel_;
    bool eligible_;
    bool parallelDisabled_ = false;
    Problem error_{};
    std::uint64_t position_ = 0;
    std::uint64_t seqStart_ = 0;
    std::uint64_t seqRead_ = 0;

    void failed(Problem p){
        error_=p;
        if(notify && p.kind!=Error::Cancelled)notify(owner,p);
    }
public:
    Client& client;
    RemoteFile file;
    PlaybackIo* io;
    const std::atomic_bool& cancel;
    AVIOInterruptCB interrupt{};
    void* owner=nullptr;
    void(*notify)(void*,Problem)=nullptr;
    MediaCursor(Client& c,RemoteFile f,PlaybackIo* stats,const std::atomic_bool& stop,bool direct)
        :eligible_(direct),client(c),file(std::move(f)),io(stats),cancel(stop){}
    ~MediaCursor(){parallel_.reset();}
#if defined(QDNX_SPEED_DIAG)
    Problem failure() const { return error_; }
#endif
    void reset(){
        parallel_.reset();compat_.reset();interrupt={};position_=0;seqStart_=0;seqRead_=0;parallelDisabled_=false;error_={};
    }
    int read(unsigned char* out,int count){
        if(stopped(cancel,interrupt))return AVERROR_EXIT;
        if(count<=0)return AVERROR(EINVAL);
        if(position_>=file.size())return AVERROR_EOF;
        if(error_)return AVERROR(EIO);
        const auto n=static_cast<int>(std::min<std::uint64_t>(file.size()-position_,count));
        Reading observe(io);
        if(parallel_){
            const auto v=parallel_->read(position_,out,n);
            if(v){
                position_+=v.value;seqRead_+=v.value;
                if(v.value)Access::delivered(file);
                return v.value?v.value:AVERROR_EOF;
            }
            if(v.error.kind==Error::Cancelled){
                parallel_.reset();failed(v.error);return AVERROR_EXIT;
            }
            // Fall back seamlessly to LinearHttp (which also supports 401/403 URL renewal).
            parallel_.reset();
            parallelDisabled_=true;
        }
        if(stopped(cancel,interrupt))return AVERROR_EXIT;
        if(!compat_)compat_=std::make_unique<LinearHttp>(client,file,io,cancel,detail::Interrupt{interrupt.callback,interrupt.opaque});
        mediaPath=eligible_?NativeMediaPath::AuthorizedHttps:NativeMediaPath::AuthorizedHls;
        const auto v=compat_->read(position_,out,n);
        if(!v){failed(v.error);return v.error.kind==Error::Cancelled?AVERROR_EXIT:AVERROR(EIO);}
        position_+=v.value;seqRead_+=v.value;
        if(v.value)Access::delivered(file);
        const std::uint64_t promoteAfter=seqStart_==0?512ULL*1024:256ULL*1024;
        if(eligible_ && !parallelDisabled_ && file.size()>=ParallelMinFile && position_<file.size() &&
           seqRead_>=promoteAfter && compat_->rangedVerified() && strongTag(Access::etag(file))){
            compat_->seek();
            parallel_=std::make_unique<ParallelPrefetchReader>(
                client,file,io,cancel,detail::Interrupt{interrupt.callback,interrupt.opaque},position_);
            if(!parallel_->start()){
                parallel_.reset();
                parallelDisabled_=true;
            }
        }
        return v.value?v.value:AVERROR_EOF;
    }
    std::int64_t seek(std::int64_t off,int whence){
        if(stopped(cancel,interrupt))return AVERROR_EXIT;
        const auto size=static_cast<std::int64_t>(file.size());
        if(whence&AVSEEK_SIZE)return size;
        whence&=~AVSEEK_FORCE;
        const auto base=whence==SEEK_CUR?static_cast<std::int64_t>(position_):whence==SEEK_END?size:0;
        if((whence!=SEEK_SET&&whence!=SEEK_CUR&&whence!=SEEK_END)||off<-base||off>size-base)return AVERROR(EINVAL);
        const auto dest=base+off;
        if(dest==static_cast<std::int64_t>(position_))return dest;
        if(parallel_){
            if(parallel_->trySeek(static_cast<std::uint64_t>(dest))){
                position_=static_cast<std::uint64_t>(dest);error_={};return dest;
            }
            parallel_.reset();
        }
        if(compat_)compat_->seek();
        position_=static_cast<std::uint64_t>(dest);seqStart_=position_;seqRead_=0;error_={};return dest;
    }
};

#if defined(QDNX_HLS_ONE_GET)
class HlsCursor {
    detail::HlsStream<Access> stream_;
    PlaybackIo* io_;
    void* owner_;
    void(*notify_)(void*,Problem);
public:
    HlsCursor(Client& client,RemoteFile file,std::size_t index,HlsPartFormat format,PlaybackIo* io,
              const std::atomic_bool& cancel,
              const AVIOInterruptCB& interrupt,void* owner,void(*notify)(void*,Problem))
        : stream_(client,std::move(file),io,cancel,{interrupt.callback,interrupt.opaque},index,hlsMediaRedirect,format),
          io_(io),owner_(owner),notify_(notify) {}
    Problem prime(){Reading active(io_);return stream_.prime();}
    bool seekable()const{return stream_.seekable();}
    int read(unsigned char* dst,int count){
        Reading active(io_);
        const auto got=stream_.read(dst,count);
        if(got)return got.value?got.value:AVERROR_EOF;
        if(got.error.kind==Error::Cancelled)return AVERROR_EXIT;
        if(notify_)notify_(owner_,got.error);
        return AVERROR(EIO);
    }
    std::int64_t seek(std::int64_t off,int whence){
        if(stream_.cancelled())return AVERROR_EXIT;
        const auto total=stream_.size();
        if(whence&AVSEEK_SIZE)return total?static_cast<std::int64_t>(*total):AVERROR(ENOSYS);
        if(!total || !stream_.seekable())return AVERROR(ESPIPE);
        whence&=~AVSEEK_FORCE;
        const auto size=static_cast<std::int64_t>(*total);
        const auto base=whence==SEEK_CUR?static_cast<std::int64_t>(stream_.position()):whence==SEEK_END?size:0;
        if((whence!=SEEK_SET&&whence!=SEEK_CUR&&whence!=SEEK_END)||off<-base||off>size-base)return AVERROR(EINVAL);
        const auto dest=base+off;
        return stream_.reposition(static_cast<std::uint64_t>(dest))?dest:AVERROR(EIO);
    }
};
#endif

std::mutex registry;
struct Slot {void* cursor; void(*release)(void*); AVIOContext** home;};
std::map<std::string,NativeMediaInput::Impl*,std::less<>> roots;
std::map<AVIOContext*,Slot> handles;

template<class Cursor> int readMedia(void* p,unsigned char* data,int n){
    try{return static_cast<Cursor*>(p)->read(data,n);}catch(...){return AVERROR(ENOMEM);}
}
template<class Cursor> std::int64_t seekMedia(void* p,std::int64_t n,int w){
    try{return static_cast<Cursor*>(p)->seek(n,w);}catch(...){return AVERROR(ENOMEM);}
}
template<class Cursor>
AVIOContext* makeIo(Cursor* cursor,void(*release)(void*),AVIOContext** home=nullptr,bool seekable=true){
    auto* b=static_cast<unsigned char*>(av_malloc(AvioBytes));if(!b)return nullptr;
    auto* ctx=avio_alloc_context(b,AvioBytes,0,cursor,readMedia<Cursor>,nullptr,seekable?seekMedia<Cursor>:nullptr);
    if(!ctx){av_free(b);return nullptr;}
    try {handles.emplace(ctx,Slot{cursor,release,home});}
    catch(...){av_freep(&ctx->buffer);avio_context_free(&ctx);return nullptr;}
    if(home)*home=ctx;
    return ctx;
}
}

struct NativeMediaInput::Impl {
    std::shared_ptr<PlaybackIo> statistics;
    MediaCursor cursor;
    const std::string uri;
    AVIOContext* pb=nullptr;
    std::atomic<int> kind{0};
    std::atomic<long> http{0};

    Impl(Client& c,RemoteFile f,std::shared_ptr<PlaybackIo> stats,const std::atomic_bool& cancel)
        :statistics(std::move(stats)),cursor(c,std::move(f),statistics.get(),cancel,true),
         uri(std::string(nh::Opaque)+std::to_string(nextSource.fetch_add(1))+"/video"){
        cursor.owner=this;
        cursor.notify=[](void* opaque,Problem p){
            auto& self=*static_cast<Impl*>(opaque);self.http=p.http;self.kind=static_cast<int>(p.kind);
        };
        std::lock_guard<std::mutex> l(registry);roots.emplace(uri,this);mediaPath=NativeMediaPath::Idle;
    }
    ~Impl(){
        if(pb)closeNativeIo(pb);
        std::lock_guard<std::mutex> l(registry);roots.erase(uri);mediaPath=NativeMediaPath::Idle;
    }
};

NativeMediaInput::NativeMediaInput(Client& c,RemoteFile f,std::shared_ptr<PlaybackIo> stats,const std::atomic_bool& stop)
    :impl_(std::make_unique<Impl>(c,std::move(f),std::move(stats),stop)){}
NativeMediaInput::~NativeMediaInput()=default;
const std::string& NativeMediaInput::uri()const{return impl_->uri;}
std::int64_t NativeMediaInput::size()const{return static_cast<std::int64_t>(impl_->cursor.file.size());}
Problem NativeMediaInput::error()const{return {static_cast<Error>(impl_->kind.load()),impl_->http.load()};}
NativeMediaPath nativeMediaPath(){return mediaPath.load();}

#if defined(QDNX_SPEED_DIAG)
ResultOf<netdiag::Sample> sampleQuarkSpeed(Client& client, const Entry& entry, const std::atomic_bool& cancel,
                                        Progress& progress, std::atomic<Tick>& started) {
    auto remote = client.openRemote(entry, cancel);
    if (!remote) return {{}, remote.error};
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (!remote.value.size()) return {{}, {Error::Format}};

    // This task runs only with the home browser idle. Reuse the original-file
    // playback reader and discard the payload, without mpv or an SD output.
    struct ClearPath { ~ClearPath() { mediaPath.store(NativeMediaPath::Idle); } } clear;
    netdiag::Budget budget{remote.value.size(), clockUs()};
    progress.total.store(budget.target());
    started.store(budget.start);
    MediaCursor cursor(client, std::move(remote.value), nullptr, cancel, true);
    cursor.interrupt = {[](void* p) { return static_cast<netdiag::Budget*>(p)->timedOut(clockUs()) ? 1 : 0; }, &budget};
    std::array<unsigned char, 64 * 1024> block;
    std::uint64_t bytes = 0;
    while (!cancel.load()) {
        const auto allowed = budget.allowance(bytes, clockUs(), block.size());
        if (!allowed) break;
        const auto n = cursor.read(block.data(), static_cast<int>(allowed));
        if (n <= 0) {
            if (cancel.load()) return {{}, {Error::Cancelled}};
            if (budget.timedOut(clockUs())) break;
            auto problem = cursor.failure();
            return {{}, problem ? problem : Problem{Error::Network}};
        }
        if (static_cast<std::size_t>(n) > allowed) return {{}, {Error::Changed}};
        bytes += static_cast<std::uint64_t>(n);
        progress.done.store(bytes);
    }
    if (cancel.load()) return {{}, {Error::Cancelled}};
    if (!bytes) return {{}, {Error::Timeout}};
    return {{bytes, std::max<Tick>(1, clockUs() - budget.start)}, {}};
}
#endif

int openOpaque(AVIOContext** out,const char* uri,int flags,const AVIOInterruptCB* cancel){
    if(!out)return AVERROR(EINVAL);
    *out=nullptr;
    if((flags&AVIO_FLAG_READ_WRITE)!=AVIO_FLAG_READ)return AVERROR(EACCES);
    std::lock_guard<std::mutex> l(registry);
    const auto at=roots.find(std::string_view(uri));
    if(at==roots.end() || at->second->pb || at->second->cursor.cancel.load())return AVERROR(EACCES);
    auto& session=*at->second;
    if(cancel)session.cursor.interrupt=*cancel;
    *out=makeIo(&session.cursor,[](void* p){static_cast<MediaCursor*>(p)->reset();},&session.pb);
    return *out?0:AVERROR(ENOMEM);
}
ResultOf<AVIOContext*> openNativeSegment(Client& c,RemoteFile file,PlaybackIo* stats,
        const std::atomic_bool& cancel,void* owner,void(*notify)(void*,Problem),bool seekable){
    try{
        auto cursor=std::make_unique<MediaCursor>(c,std::move(file),stats,cancel,false);
        cursor->owner=owner;cursor->notify=notify;
        std::lock_guard<std::mutex> l(registry);
        if(auto* ctx=makeIo(cursor.get(),[](void* p){delete static_cast<MediaCursor*>(p);},nullptr,seekable)){
            cursor.release();return {ctx,{}};
        }
    }catch(...){}
    return {nullptr,{Error::PreviewLimit}};
}
#if defined(QDNX_HLS_ONE_GET)
ResultOf<AVIOContext*> openNativeHlsStream(Client& c,std::string_view address,std::size_t index,HlsPartFormat format,
        PlaybackIo* stats,
        const std::atomic_bool& cancel,const AVIOInterruptCB& interrupt,void* owner,void(*notify)(void*,Problem)){
    try{
        auto cursor=std::make_unique<HlsCursor>(c,Access::segment(address),index,format,stats,cancel,interrupt,owner,notify);
        mediaPath=NativeMediaPath::AuthorizedHls;
        if(const auto error=cursor->prime())return {nullptr,error};
        std::lock_guard<std::mutex> l(registry);
        if(auto* ctx=makeIo(cursor.get(),[](void* p){delete static_cast<HlsCursor*>(p);},nullptr,cursor->seekable())){
            cursor.release();return {ctx,{}};
        }
    }catch(...){}
    return {nullptr,{Error::PreviewLimit}};
}
#endif
bool closeNativeIo(AVIOContext* ctx){
    Slot entry{};
    {
        std::lock_guard<std::mutex> l(registry);
        const auto hit=handles.find(ctx);if(hit==handles.end())return false;
        entry=hit->second;handles.erase(hit);
        if(entry.home)*entry.home=nullptr;
    }
    av_freep(&ctx->buffer);avio_context_free(&ctx);
    entry.release(entry.cursor);
    return true;
}
}

extern "C" int __wrap_avio_open2(AVIOContext** o,const char* name,int flags,const AVIOInterruptCB* cb,AVDictionary** opts){
    if(name && qdnx::nativehttp::isOpaque(name)){
        try{return qdnx::openOpaque(o,name,flags,cb);}catch(...){return AVERROR(ENOMEM);}
    }
    return __real_avio_open2(o,name,flags,cb,opts);
}
extern "C" int __wrap_avio_close(AVIOContext* io){
    return qdnx::closeNativeIo(io)?0:__real_avio_close(io);
}
extern "C" int __wrap_ffurl_open_whitelist(URLContext** o,const char* url,int flags,const AVIOInterruptCB* cb,
                                        AVDictionary** opts,const char* white,const char* black,URLContext* parent){
    if(qdnx::privateFfHere() || (white && white==std::string_view(qdnx::nativehttp::Protocols))){
        try{if(!url || !qdnx::safeLowerUrl(url,white,parent)){if(o)*o=nullptr;return AVERROR(EACCES);}}
        catch(...){if(o)*o=nullptr;return AVERROR(ENOMEM);}
    }
    return __real_ffurl_open_whitelist(o,url,flags,cb,opts,white,black,parent);
}
extern "C" int __wrap_mbedtls_x509_crt_parse_file(mbedtls_x509_crt* cert,const char* path){
    if(path && std::string_view(path)==qdnx::nativehttp::Trust){
        try{return qdnx::systemTrust(cert);}catch(...){return -0x3000;}
    }
    return __real_mbedtls_x509_crt_parse_file(cert,path);
}
extern "C" void __wrap_av_log(void* arg,int level,const char* fmt,...){
    // Third-party network logs can carry signed locations. Do not emit or
    // retain any real URL; numeric failure remains available to the UI.
    if(qdnx::privateFfHere())return;
    va_list args;va_start(args,fmt);av_vlog(arg,level,fmt,args);va_end(args);
}
