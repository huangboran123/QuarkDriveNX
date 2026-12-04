#pragma once
#include "qdnx_native_http.hpp"
#include "qdnx_http_identity.hpp"
#include "qdnx_playstats.hpp"
#include <atomic>
#include <type_traits>
#include <curl/curl.h>
#if defined(__SWITCH__)
#include <sys/socket.h>
#endif

namespace qdnx::detail {
namespace nh=nativehttp;
inline constexpr Tick IoDeadline=18'000'000;
struct Interrupt { int (*callback)(void*)=nullptr; void* opaque=nullptr; };
inline bool stopped(const std::atomic_bool& stop,const Interrupt& cb) {
    return stop.load() || (cb.callback && cb.callback(cb.opaque));
}
#if defined(__SWITCH__)
inline int tuneMediaSocket(void*, curl_socket_t fd, curlsocktype purpose) {
    if (purpose == CURLSOCKTYPE_IPCXN) {
        int rcvbuf = 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    }
    return CURL_SOCKOPT_OK;
}
#endif
template<class Access, class = void> struct CdnShareOf {
    static CURLSH* get(typename Access::Account&) { return nullptr; }
};
template<class Access>
struct CdnShareOf<Access, std::void_t<decltype(Access::cdnShare(std::declval<typename Access::Account&>()))>> {
    static CURLSH* get(typename Access::Account& c) { return Access::cdnShare(c); }
};

// libcurl authenticated I/O mounts the existing cookie engine only on the
// existing Quark cookie whitelist. One request is kept open across AVIO reads.
template<class Access> class LinearHttp {
    using Client=typename Access::Account;
    using RemoteFile=typename Access::File;
    static constexpr std::size_t ReceiveBuffer=128*1024;
    CURLM* multi_=curl_multi_init();
    CURL* easy_=nullptr;
    curl_slist* headers_=nullptr;
    nh::Headers reply_;
    nh::Delivery<ReceiveBuffer> delivery_;
    bool added_=false,paused_=false,done_=false,verified_=false,exact_=true;
    std::uint64_t start_=0,received_=0,limit_=0;
    Tick began_=0;
    Problem trouble_;
    Client& client_;
    RemoteFile& file_;
    PlaybackIo* io_;
    const std::atomic_bool& stop_;
    Interrupt interrupt_;
    nh::SegmentResponse* segment_;

    static std::size_t header(char* data,std::size_t unit,std::size_t count,void* ptr) {
        auto& self=*static_cast<LinearHttp*>(ptr);
        if(stopped(self.stop_,self.interrupt_))return 0;
        const auto n=unit*count;
        try {self.reply_.line({data,n});}catch(...){self.trouble_={Error::Network};return 0;}
        return n;
    }
    static std::size_t write(char* data,std::size_t unit,std::size_t count,void* ptr) {
        auto& self=*static_cast<LinearHttp*>(ptr);
        if(stopped(self.stop_,self.interrupt_))return 0;
        const auto n=unit*count;
        if(!self.verified_){
            const auto& h=self.reply_.values;
            if(!self.reply_.complete() || isRedirect(h.status))return 0;
            try{
                auto verdict=self.segment_ ? self.segment_->accept(h,self.start_,Access::etag(self.file_)) : [&] {
                    auto span=nh::continuation(h,self.file_.size(),self.start_,Access::etag(self.file_));
                    return ResultOf<nh::SegmentSpan>{{std::move(span.value),true},span.error};
                }();
                if(!verdict){self.trouble_=verdict.error;return 0;}
                self.limit_=verdict.value.slice.length;
                self.exact_=verdict.value.exact;
                if(Access::etag(self.file_).empty())Access::etag(self.file_)=std::move(verdict.value.slice.etag);
                self.verified_=true;
            }catch(...){self.trouble_={Error::Network};return 0;}
        }
        if(n>self.limit_-self.received_){
            self.trouble_={self.exact_?Error::Changed:Error::PreviewLimit,
                           self.segment_?self.reply_.values.status:0};return 0;
        }
        const auto accepted=self.delivery_.take(reinterpret_cast<unsigned char*>(data),n);
        if(accepted==nh::Delivery<ReceiveBuffer>::Pause){self.paused_=true;return CURL_WRITEFUNC_PAUSE;}
        if(accepted==nh::Delivery<ReceiveBuffer>::Overflow){self.trouble_={Error::Changed};return 0;}
        self.received_+=n;
        if(self.io_)self.io_->receive(n);
        return n;
    }
    static int progress(void* ptr,curl_off_t,curl_off_t,curl_off_t,curl_off_t){
        const auto& self=*static_cast<LinearHttp*>(ptr);
        return stopped(self.stop_,self.interrupt_)?1:0;
    }
    void closeRequest(RangeResult result=RangeResult::Accepted) {
        if(added_ && io_){
            TransferTiming t{};t.elapsed=clockUs()-began_;t.received=received_;t.connected=reply_.complete();
            t.measured=true;
            long reused=0;curl_easy_getinfo(easy_,CURLINFO_NUM_CONNECTS,&reused);
            t.newConnections=static_cast<unsigned>(std::max(reused,0L));
            io_->range((segment_?segment_->statsOffset:0)+start_,static_cast<std::size_t>(received_),result,reply_.values.status,t);
        }
        if(added_)curl_multi_remove_handle(multi_,easy_);
        if(easy_)curl_easy_cleanup(easy_);
        if(headers_)curl_slist_free_all(headers_);
        easy_=nullptr;headers_=nullptr;added_=paused_=done_=verified_=false;
        delivery_.reset();reply_.reset();trouble_={};received_=limit_=0;exact_=true;
    }
    bool start(std::uint64_t offset){
        closeRequest();
        if(!multi_ || !Access::allows(file_,Access::address(file_))){trouble_={Error::Link};return false;}
        const bool cookies=mediaCookies(Access::address(file_));
        auto* shared=cookies?Access::cookieJar(client_):nullptr;
        if(cookies && !shared){trouble_={Error::HttpStartup};return false;}
        easy_=curl_easy_init();
        if(!easy_){trouble_={Error::HttpStartup};return false;}
        auto append=[&](const char* value){
            auto* h=curl_slist_append(headers_,value);if(!h)return false;headers_=h;return true;
        };
        const auto match=Access::etag(file_).empty()?std::string{}:"If-Range: "+Access::etag(file_);
        if(!append("Accept: */*") || !append("Accept-Encoding: identity") || !append("Accept-Language: zh-CN,zh;q=0.9") ||
           (!match.empty() && !append(match.c_str()))){trouble_={Error::HttpStartup};return false;}
        const auto bytes=std::to_string(offset)+"-";
        CURLcode rc=CURLE_OK;
        auto set=[&](CURLoption option,auto value){if(rc==CURLE_OK)rc=curl_easy_setopt(easy_,option,value);};
        set(CURLOPT_URL,Access::address(file_).c_str());set(CURLOPT_RANGE,bytes.c_str());
        set(CURLOPT_PROTOCOLS,static_cast<long>(CURLPROTO_HTTPS));set(CURLOPT_FOLLOWLOCATION,0L);
        set(CURLOPT_HTTP_VERSION,static_cast<long>(CURL_HTTP_VERSION_1_1));set(CURLOPT_PROXY,"");
        set(CURLOPT_SSL_VERIFYPEER,1L);set(CURLOPT_SSL_VERIFYHOST,2L);set(CURLOPT_SSLVERSION,static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CONNECTTIMEOUT_MS,9000L);set(CURLOPT_NOSIGNAL,1L);set(CURLOPT_VERBOSE,0L);
        set(CURLOPT_BUFFERSIZE,static_cast<long>(ReceiveBuffer));
        set(CURLOPT_TCP_NODELAY,1L);set(CURLOPT_TCP_KEEPALIVE,1L);
#if defined(__SWITCH__)
        set(CURLOPT_SOCKOPTFUNCTION,tuneMediaSocket);
#endif
        set(CURLOPT_REFERER,"https://pan.quark.cn/");set(CURLOPT_USERAGENT,DriveUserAgent);
        set(CURLOPT_HTTPHEADER,headers_);set(CURLOPT_HEADERFUNCTION,header);set(CURLOPT_HEADERDATA,this);
        set(CURLOPT_WRITEFUNCTION,write);set(CURLOPT_WRITEDATA,this);set(CURLOPT_NOPROGRESS,0L);
        set(CURLOPT_XFERINFOFUNCTION,progress);set(CURLOPT_XFERINFODATA,this);
        if(shared){set(CURLOPT_SHARE,shared);set(CURLOPT_COOKIEFILE,"");}
        else if(auto* cdn=CdnShareOf<Access>::get(client_)){set(CURLOPT_SHARE,cdn);}
        if(rc!=CURLE_OK || curl_multi_add_handle(multi_,easy_)!=CURLM_OK){trouble_={Error::HttpStartup};return false;}
        added_=true;start_=offset;began_=clockUs();return true;
    }
    void completion(){
        int queued=0;
        while(auto* msg=curl_multi_info_read(multi_,&queued)){
            if(msg->easy_handle!=easy_ || msg->msg!=CURLMSG_DONE)continue;
            done_=true;
            if(trouble_ || isRedirect(reply_.values.status))continue;
            if(stopped(stop_,interrupt_))trouble_={Error::Cancelled};
            else if(msg->data.result==CURLE_PEER_FAILED_VERIFICATION || msg->data.result==CURLE_SSL_CONNECT_ERROR)
                trouble_={Error::Tls};
            else if(auto p=httpProblem(Route::Media,reply_.values.status);reply_.values.status>=400)trouble_=p;
            else if(msg->data.result!=CURLE_OK)trouble_={Error::Network};
            else if(!verified_ || (exact_ && received_!=limit_))
                trouble_={Error::Changed,segment_?reply_.values.status:0};
        }
    }
public:
    LinearHttp(Client& c,RemoteFile& f,PlaybackIo* stats,const std::atomic_bool& stop,Interrupt cb,
               nh::SegmentResponse* segment=nullptr)
        :client_(c),file_(f),io_(stats),stop_(stop),interrupt_(cb),segment_(segment){}
    ~LinearHttp(){closeRequest(trouble_?RangeResult::Failed:RangeResult::Accepted);if(multi_)curl_multi_cleanup(multi_);}
    LinearHttp(const LinearHttp&)=delete;
    LinearHttp& operator=(const LinearHttp&)=delete;
    bool cancelled() const {return stopped(stop_,interrupt_);}
    bool rangedVerified() const {return verified_ && exact_ && reply_.values.status==206;}
    void seek(){closeRequest(trouble_?RangeResult::Failed:RangeResult::Accepted);}
    void discard(){closeRequest(RangeResult::Failed);}
    ResultOf<int> read(std::uint64_t offset,unsigned char* out,int count,Tick expires=0){
        const auto began=clockUs();
        const auto deadline=expires?std::min(expires,began+IoDeadline):began+IoDeadline;
        unsigned redirects=0,retries=0;
        for(;;){
            if(stopped(stop_,interrupt_)){closeRequest(RangeResult::Failed);return {0,{Error::Cancelled}};}
            if(expires && clockUs()>=expires){discard();return {0,{Error::Timeout}};}
            if(!added_ && !start(offset))return {0,trouble_};
            delivery_.begin(out,static_cast<std::size_t>(count));
            if(!delivery_.writing() && paused_ && delivery_.canReceive()){
                paused_=false; // may reenter write() before returning
                if(curl_easy_pause(easy_,CURLPAUSE_CONT)!=CURLE_OK && !trouble_)trouble_={Error::Network};
            }
            while(!delivery_.writing() && !done_ && !trouble_ && !stopped(stop_,interrupt_)){
                int running=0;
                if(curl_multi_perform(multi_,&running)!=CURLM_OK){trouble_={Error::Network};break;}
                completion();
                if(delivery_.writing() || done_ || trouble_)break;
                if(clockUs()>=deadline){trouble_={Error::Timeout};break;}
                if(curl_multi_poll(multi_,nullptr,0,30,nullptr)!=CURLM_OK){trouble_={Error::Network};break;}
            }
            delivery_.end();
            if(delivery_.writing())return {static_cast<int>(delivery_.writing()),{}};
            if(stopped(stop_,interrupt_)){closeRequest(RangeResult::Failed);return {0,{Error::Cancelled}};}
            const auto status=reply_.values.status;
            if(done_ && isRedirect(status)){
                auto next=reply_.values.invalid?std::string{}:segment_ && segment_->resolve ?
                    segment_->resolve(Access::address(file_),reply_.values.location) :
                    redirectTo(Route::Media,Access::address(file_),reply_.values.location);
                if(++redirects>6 || next.empty() || !Access::allows(file_,next))
                    return {0,{Error::Link}};
                closeRequest(RangeResult::Redirected);forget(Access::address(file_));Access::address(file_)=std::move(next);
                continue;
            }
            if(done_ && !trouble_ && verified_ && (!exact_ || received_==limit_)){
                // Only reopen here if the server explicitly ended a capped range.
                if(offset!=start_+received_)return {0,{Error::Changed}};
                const bool atEnd=segment_ ? (!segment_->size || offset>=*segment_->size) : offset>=file_.size();
                closeRequest();
                if(atEnd)return {0,{}};
                continue;
            }
            const auto failure=trouble_?trouble_:Problem{Error::Network};
            closeRequest(RangeResult::Failed);
            if((status==401 || status==403) && Access::renew(client_,file_,stop_))continue;
            if(failure.kind==Error::Network && (!segment_ || !offset || segment_->ranged()) &&
               retries++==0 && clockUs()<deadline)continue;
            return {0,failure};
        }
    }
};

}
