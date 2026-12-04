#pragma once

#include "qdnx_wire.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <utility>

namespace qdnx::nativehttp {

// This prefix is never resolved via DNS. The loadfile command only has this
// opaque handle; the signed address and account stay in the provider adapter.
inline constexpr std::string_view Opaque{"https://qdnx-media.invalid/"};
inline constexpr char Protocols[] = "https,tls,tcp";
inline constexpr char Trust[] = "qdnx:system-trust";

inline bool isOpaque(std::string_view uri) { return uri.substr(0, Opaque.size()) == Opaque; }

inline bool socketFor(std::string_view uri, std::string_view host, std::string_view scheme) {
    // FFmpeg constructs the lower URL from the current HTTP redirect. Accept
    // only TLS to the exact authorized DNS name and TCP from that TLS layer.
    if (host.empty() || uri.substr(0,scheme.size()) != scheme) return false;
    uri.remove_prefix(scheme.size());
    if (uri.size() != host.size()+4 || uri.substr(host.size()) != ":443") return false;
    return std::equal(host.begin(),host.end(),uri.begin(),[](char a,char b){
        return a==(b>='A' && b<='Z' ? char(b+('a'-'A')) : b);
    });
}

inline std::string_view trim(std::string_view s) {
    while(!s.empty() && (s.front()==' ' || s.front()=='\t')) s.remove_prefix(1);
    while(!s.empty() && (s.back()==' ' || s.back()=='\t' || s.back()=='\r' || s.back()=='\n')) s.remove_suffix(1);
    return s;
}

class Headers {
    bool complete_=false;
public:
    HttpHeaders values;
    ~Headers(){forget(values.location);}
    void reset(){forget(values.location);values={};complete_=false;}
    bool complete() const {return complete_;}
    void line(std::string_view line) {
        line=trim(line);
        if(line.substr(0,5)=="HTTP/"){
            reset();
            const auto space=line.find(' ');
            if(space!=std::string_view::npos)
                if(auto code=number(line.substr(space+1,3)); code && *code>=100 && *code<=599) values.status=*code;
            return;
        }
        if(complete_)return;
        if(line.empty()){complete_=true;return;}
        const auto split=line.find(':');
        if(split==std::string_view::npos || split>32)return;
        auto key=std::string(line.substr(0,split));
        for(auto& c:key)if(c>='A'&&c<='Z')c=char(c+('a'-'A'));
        auto value=trim(line.substr(split+1));
        auto put=[&](std::string& dest,std::size_t max){
            if(value.size()>max || !std::all_of(value.begin(),value.end(),[](unsigned char b){return b>=32&&b<127;}) ||
               (!dest.empty()&&dest!=value))values.invalid=true;
            else dest.assign(value);
        };
        if(key=="content-range")put(values.range,128);
        else if(key=="content-length"){
            auto len=number(value);
            if(!len || (values.length&&*len!=*values.length))values.invalid=true;else values.length=len;
        }else if(key=="location")put(values.location,8192);
        else if(key=="content-type")put(values.type,1024);
        else if(key=="content-encoding")put(values.encoding,64);
        else if(key=="content-disposition"){value=trim(value.substr(0,value.find(';')));put(values.disposition,64);}
        else if(key=="etag")put(values.etag,1024);
    }
};

inline ResultOf<Slice> continuation(const HttpHeaders& h,std::uint64_t size,std::uint64_t start,std::string_view etag) {
    if(start>=size)return {{},{Error::Changed}};
    if(h.status==200 && start)
        return {{},{!etag.empty()&&h.etag!=etag?Error::Changed:Error::NoRange,200}};
    auto end=size-1;
    if(h.status==206){
        // Some servers cap a range even when asked for start-. Only accept a
        // server-selected end after checking the full range and total size.
        const auto dash=h.range.find('-'), slash=h.range.find('/');
        if(dash==std::string::npos || slash==std::string::npos || dash>=slash)return {{},{Error::Changed}};
        const auto through=number(std::string_view(h.range).substr(dash+1,slash-dash-1));
        if(!through || *through<start || *through>=size)return {{},{Error::Changed}};
        end=*through;
    }
    return checkSlice(h,size,start,end,etag);
}

struct SegmentSpan {
    Slice slice;
    bool exact = true;
};

// A signed HLS part has no separate size probe in the linear path. Learn and
// pin the length and access mode from the response that actually carries it.
struct SegmentResponse {
    using Resolve = std::string (*)(std::string_view, std::string_view);
    SegmentResponse(std::uint64_t min, std::uint64_t max, std::uint64_t offset, Resolve redirect)
        : minimum(min), maximum(max), statsOffset(offset), resolve(redirect) {}

    const std::uint64_t minimum, maximum, statsOffset;
    const Resolve resolve;
    std::optional<std::uint64_t> size;
    long status = 0;

    bool ranged() const { return status == 206; }

    ResultOf<SegmentSpan> accept(const HttpHeaders& h, std::uint64_t start, std::string_view etag) {
        const auto fail = [&](Error kind) -> ResultOf<SegmentSpan> { return {{}, {kind, h.status}}; };
        if (const auto denied = httpProblem(Route::Media, h.status)) return {{}, denied};
        const auto type = trim(h.type);
        const auto startsWith = [type](std::string_view text) {
            return type.size() >= text.size() && std::equal(text.begin(), text.end(), type.begin(),
                [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? char(b + 'a' - 'A') : b); });
        };
        if (h.invalid || startsWith("text/html") || startsWith("application/json") ||
            startsWith("application/xml") || startsWith("text/xml") || startsWith("application/xhtml"))
            return fail(Error::VideoFormat);
        if (h.status == 200 && start) return fail(Error::NoRange);
        if (status && h.status != status) return fail(Error::Changed);

        std::optional<std::uint64_t> total;
        if (h.status == 206) {
            const auto slash = h.range.find('/');
            if (slash == std::string::npos) return fail(Error::Changed);
            total = number(std::string_view(h.range).substr(slash + 1));
            if (!total) return fail(Error::Changed);
        } else if (h.status == 200) {
            total = h.length ? h.length : size; // may have chunked framing and no declared length
        } else return fail(Error::Changed);

        if (total && *total > maximum) return fail(Error::PreviewLimit);
        if (total && *total < minimum) return fail(Error::VideoFormat);
        if (size && total != size) return fail(Error::Changed);
        auto verdict = continuation(h, total.value_or(maximum), start, etag);
        if (!verdict) return {{}, {verdict.error.kind, h.status}};
        size = total;
        status = h.status;
        return {{std::move(verdict.value), total.has_value()}, {}};
    }
};

// At most one libcurl delivery block may straddle an AVIO read. No read-ahead,
// media cache or disk storage. PAUSE means the same bytes will be offered again.
template<std::size_t Block> class Delivery {
    unsigned char pending_[Block]{};
    std::size_t used_=0, offset_=0, left_=0, sent_=0;
    unsigned char* out_=nullptr;
public:
    enum Result { Taken, Pause, Overflow };
    std::size_t writing() const {return sent_;}
    bool canReceive() const {return left_!=0 && used_==0;}
    void begin(unsigned char* data,std::size_t n){
        out_=data;left_=n;sent_=0;
        if(used_ && n){
            const auto copy=std::min(n,used_);
            std::memcpy(out_,pending_+offset_,copy);
            sent_=copy;left_-=copy;used_-=copy;offset_+=copy;
            if(!used_)offset_=0;
        }
    }
    void end(){out_=nullptr;left_=0;}
    void reset(){end();used_=offset_=sent_=0;}
    Result take(const unsigned char* data,std::size_t n){
        if(!n)return Taken;
        if(!canReceive())return Pause;
        const auto copy=std::min(left_,n);
        if(n-copy>Block)return Overflow;
        std::memcpy(out_+sent_,data,copy);sent_+=copy;left_-=copy;
        if(n>copy){used_=n-copy;offset_=0;std::memcpy(pending_,data+copy,used_);}
        return Taken;
    }
};
}
