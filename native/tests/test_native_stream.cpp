// Exercise the shipping pull loop with a deterministic libcurl substitute.
// The tests never open a socket, log into an account, or use a media URL.
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "qdnx_hls_stream.hpp"
#include <cassert>
#include <cstdarg>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {
constexpr int Total=1301;
using Callback=std::size_t(*)(char*,std::size_t,std::size_t,void*);
enum Scenario {
    Healthy, Sequential200, Capped, Disconnect, WrongTotal, Redirect, BadRedirect,
    Chunked200, ChunkedDisconnect, Truncated, WrongStart, BadTs, TooLarge, BadMime, Forbidden,
    ChangedAfterCap, ChunkedTooShort, ChunkedTooLarge
};
Scenario scenario=Healthy;
bool tsBody=false, mp4Body=false;
struct Request { int offset; std::string host; bool cookie; };
std::vector<Request> requests;
struct Easy {
    Callback header=nullptr,write=nullptr;
    void *hd=nullptr,*wd=nullptr;
    bool cookie=false,reported=false,parked=false,done=false,changed=false;
    int offset=0,pos=0,end=0;
    std::string host,range;
    CURLcode error=CURLE_OK;
};
struct Multi { Easy* easy=nullptr; CURLMsg msg{}; };
Easy* e(CURL* p){return reinterpret_cast<Easy*>(p);}
Multi* m(CURLM* p){return reinterpret_cast<Multi*>(p);}
void send(Easy& a,std::string data){assert(a.header(data.data(),1,data.size(),a.hd)==data.size());}
unsigned char payload(int offset){
    constexpr unsigned char fragment[]={
        0,0,0,16,'s','t','y','p','m','s','d','h',0,0,0,0,
        0,0,0,16,'m','o','o','f',0,0,0,8,'t','r','a','f',
        0,0,(Total-32)>>8,(Total-32)&255,'m','d','a','t'
    };
    if(mp4Body && offset<static_cast<int>(sizeof fragment))return fragment[offset];
    if(tsBody && offset<static_cast<int>(qdnx::HlsProbeBytes) && offset%188==0 &&
       (scenario!=BadTs || offset!=188))return 0x47;
    return static_cast<unsigned char>(offset%251);
}
bool chunked(){
    return scenario==Chunked200 || scenario==ChunkedDisconnect ||
        scenario==ChunkedTooShort || scenario==ChunkedTooLarge;
}
void push(Easy& a){
    if(a.parked || a.done)return;
    if(!a.reported){
        a.reported=true;
        if((scenario==Redirect || scenario==BadRedirect) && requests.size()==1){
            send(a,"HTTP/1.1 302 Found\r\n");
            send(a,scenario==Redirect?"Location: https://media.uc.cn/fake\r\n":"Location: http://example.invalid/fake\r\n");
            send(a,"\r\n");a.done=true;return;
        }
        if(scenario==Forbidden){
            send(a,"HTTP/1.1 403 Forbidden\r\n");
            send(a,"Content-Type: text/html\r\n");
        }else if(scenario==Sequential200 || chunked() || scenario==TooLarge || scenario==BadMime){
            send(a,"HTTP/1.1 200 OK\r\n");
            send(a,scenario==BadMime?"Content-Type: Text/HTML; charset=utf-8\r\n":"Content-Type: video/mp2t\r\n");
        }else{
            send(a,"HTTP/1.1 206 Partial Content\r\n");
            const auto start=a.offset+(scenario==WrongStart);
            const auto total=Total+(scenario==WrongTotal || (scenario==ChangedAfterCap && a.offset>0));
            send(a,"Content-Range: bytes "+std::to_string(start)+"-"+std::to_string(a.end-1)+"/"+
                      std::to_string(total)+"\r\n");
        }
        if(!chunked()) {
            const auto length=scenario==TooLarge?qdnx::HlsSegmentLimit+1:static_cast<std::size_t>(a.end-a.offset);
            send(a,"Content-Length: "+std::to_string(length)+"\r\n");
        }
        send(a,"ETag: \"unit\"\r\n");
        send(a,"\r\n");
    }
    if(scenario==Disconnect && requests.size()==1 && a.pos>=291){a.done=true;a.error=CURLE_RECV_ERROR;return;}
    if(scenario==ChunkedDisconnect && a.pos>=679){a.done=true;a.error=CURLE_RECV_ERROR;return;}
    if(scenario==Truncated && a.pos>=970){a.done=true;return;}
    if(a.pos==a.end){a.done=true;return;}
    auto n=std::min(a.end-a.pos,97);
    char body[97];
    for(int i=0;i<n;++i)body[i]=static_cast<char>(payload(a.pos+i));
    const auto accepted=a.write(body,1,n,a.wd);
    if(accepted==CURL_WRITEFUNC_PAUSE){a.parked=true;return;}
    if(accepted!=static_cast<std::size_t>(n)){a.done=true;a.error=CURLE_WRITE_ERROR;return;}
    a.pos+=n;
}
struct Account {};
struct File {
    std::string url="https://first.quark.cn/fake",tag;
    std::uint64_t size()const{return tsBody||mp4Body?0:Total;}
};
struct Access {
    using Account=::Account;using File=::File;
    static std::string& address(File& f){return f.url;}
    static std::string& etag(File& f){return f.tag;}
    static bool allows(const File&,std::string_view u){return qdnx::routeAllows(qdnx::Route::Media,u);}
    static CURLSH* cookieJar(Account& a){return reinterpret_cast<CURLSH*>(&a);}
    static bool renew(Account&,File&,const std::atomic_bool&){return false;}
};
using Reader=qdnx::detail::LinearHttp<Access>;
void consume(Reader& r,int pos,int end){
    while(pos<end){
        unsigned char data[11]{};
        const auto z=r.read(pos,data,std::min(end-pos,11));
        assert(z && z.value>0 && z.value<=std::min(end-pos,11));
        for(int i=0;i<z.value;++i)assert(data[i]==(pos+i)%251);
        pos+=z.value;
    }
}

using Stream=qdnx::detail::HlsStream<Access>;
void consumeHls(Stream& s,int pos,int end){
    while(pos<end){
        unsigned char data[113]{};
        const auto z=s.read(data,std::min(end-pos,113));
        assert(z && z.value>0 && z.value<=std::min(end-pos,113));
        for(int i=0;i<z.value;++i)assert(data[i]==payload(pos+i));
        pos+=z.value;
    }
}

void testSingleGet(){
    using namespace qdnx;
    Account account;
    std::atomic_bool cancel{false};
    tsBody=true;
    for(const auto trial:{Healthy,Sequential200,Chunked200,Capped,Disconnect,Redirect}){
        scenario=trial;requests.clear();
        PlaybackIo stats;
        Stream s(account,File{},&stats,cancel,{},7,nullptr);
        assert(!s.prime());
        assert(s.position()==0);
        assert(s.seekable()==(trial!=Sequential200 && trial!=Chunked200));
        if(trial==Chunked200)assert(!s.size());
        else assert(s.size()==Total);
        if(!s.seekable())assert(!s.reposition(32));
        consumeHls(s,0,Total);
        unsigned char b[32]{};
        const auto eof=s.read(b,sizeof b);
        assert(eof && eof.value==0);
        assert(s.read(b,sizeof b).value==0);
        assert(stats.snapshot().requests==requests.size() && stats.snapshot().verifiedBytes<=Total);
        if(trial==Capped){
            assert(requests.size()==4);
            for(int i=0;i<4;++i)assert(requests[i].offset==370*i);
        }else if(trial==Disconnect)assert(requests.size()==2 && requests[1].offset==291);
        else if(trial==Redirect)assert(requests.size()==2 && requests[0].cookie && !requests[1].cookie &&
                                       requests[1].host=="media.uc.cn");
        else assert(requests.size()==1 && requests[0].offset==0);
        if(trial==Healthy){
            assert(s.reposition(640));
            consumeHls(s,640,Total);
            assert(s.read(b,sizeof b).value==0);
            assert(s.reposition(Total) && s.read(b,sizeof b).value==0);
            assert(requests.size()==2 && requests[1].offset==640);
        }
    }

    for(const auto trial:{WrongStart,BadTs,TooLarge,BadMime,Forbidden,BadRedirect,ChangedAfterCap,ChunkedTooShort}){
        scenario=trial;requests.clear();
        Stream s(account,File{},nullptr,cancel,{},0,nullptr);
        const auto error=s.prime();
        assert(error && s.position()==0 && !s.seekable());
        const auto expected=trial==TooLarge?Error::PreviewLimit:trial==Forbidden?Error::Restricted:
            trial==BadRedirect?Error::Link:(trial==WrongStart || trial==ChangedAfterCap)?Error::Changed:Error::VideoFormat;
        assert(error.kind==expected);
        assert(requests.size()==(trial==ChangedAfterCap?2u:1u));
    }
    for(const auto trial:{Truncated,ChunkedDisconnect}){
        scenario=trial;requests.clear();
        Stream s(account,File{},nullptr,cancel,{},0,nullptr);
        assert(!s.prime());
        unsigned char b[211]{};
        while(s.position()<Total){
            const auto z=s.read(b,sizeof b);
            if(!z){
                assert(z.error.kind==(trial==Truncated?Error::Changed:Error::Network));
                break;
            }
            assert(z.value>0);
        }
        assert(s.position()<Total && requests.size()==1);
        assert(!s.read(b,sizeof b)); // do not silently start a fresh request after the failure
    }
    scenario=ChunkedTooLarge;requests.clear();
    Stream oversized(account,File{},nullptr,cancel,{},0,nullptr);
    assert(!oversized.prime());
    unsigned char b[211]{};
    for(;;){
        const auto z=oversized.read(b,sizeof b);
        if(!z){assert(z.error.kind==Error::PreviewLimit);break;}
        assert(z.value>0 && oversized.position()<=HlsSegmentLimit);
    }
    assert(requests.size()==1);

    scenario=Healthy;requests.clear();
    Stream canceled(account,File{},nullptr,cancel,{},0,nullptr);
    assert(!canceled.prime());
    cancel=true;
    assert(canceled.read(b,sizeof b).error.kind==Error::Cancelled);
    assert(canceled.position()==0 && requests.size()==1);
}

void testSingleGetFmp4(){
    using namespace qdnx;
    Account account;
    std::atomic_bool cancel{false};
    tsBody=false;mp4Body=true;
    for(const auto trial:{Healthy,Sequential200,Chunked200}){
        scenario=trial;requests.clear();
        Stream part(account,File{},nullptr,cancel,{},0,nullptr,HlsPartFormat::FragmentedMp4);
        assert(!part.prime() && part.position()==0);
        assert(part.seekable()==(trial==Healthy));
        consumeHls(part,0,Total);
        unsigned char out[5]{};
        const auto eof=part.read(out,sizeof out);
        assert(eof && eof.value==0 && requests.size()==1 && requests[0].offset==0);
    }
    scenario=Healthy;requests.clear();tsBody=true;mp4Body=false;
    Stream invalid(account,File{},nullptr,cancel,{},0,nullptr,HlsPartFormat::FragmentedMp4);
    assert(invalid.prime().kind==Error::VideoFormat && requests.size()==1);
}
}

extern "C" {
CURL* curl_easy_init(){return reinterpret_cast<CURL*>(new Easy);}
void curl_easy_cleanup(CURL* p){delete e(p);}
CURLcode curl_easy_setopt(CURL* p,CURLoption option,...){
    auto& a=*e(p);
    va_list args;va_start(args,option);
    switch(option){
    case CURLOPT_URL:a.host=qdnx::hostOf(va_arg(args,const char*));break;
    case CURLOPT_RANGE:a.range=va_arg(args,const char*);break;
    case CURLOPT_HEADERFUNCTION:a.header=va_arg(args,Callback);break;
    case CURLOPT_WRITEFUNCTION:a.write=va_arg(args,Callback);break;
    case CURLOPT_HEADERDATA:a.hd=va_arg(args,void*);break;
    case CURLOPT_WRITEDATA:a.wd=va_arg(args,void*);break;
    case CURLOPT_SHARE:a.cookie=va_arg(args,CURLSH*)!=nullptr;break;
    case CURLOPT_FOLLOWLOCATION:assert(va_arg(args,long)==0);break;
    case CURLOPT_SSL_VERIFYPEER:assert(va_arg(args,long)==1);break;
    case CURLOPT_SSL_VERIFYHOST:assert(va_arg(args,long)==2);break;
    default:break;
    }
    va_end(args);
    return CURLE_OK;
}
CURLcode curl_easy_getinfo(CURL*,CURLINFO option,...){
    va_list args;va_start(args,option);*va_arg(args,long*)=1;va_end(args);return CURLE_OK;
}
CURLM* curl_multi_init(){return reinterpret_cast<CURLM*>(new Multi);}
CURLMcode curl_multi_cleanup(CURLM* p){delete m(p);return CURLM_OK;}
CURLMcode curl_multi_add_handle(CURLM* p,CURL* h) {
    auto& a=*e(h);
    assert(!a.range.empty()&&a.range.back()=='-');
    a.pos=a.offset=std::stoi(a.range);
    a.end=(scenario==Capped || scenario==ChangedAfterCap)?std::min(Total,a.offset+370):
        scenario==ChunkedTooShort?400:scenario==ChunkedTooLarge?static_cast<int>(qdnx::HlsSegmentLimit)+135:Total;
    requests.push_back({a.offset,a.host,a.cookie});m(p)->easy=&a;return CURLM_OK;
}
CURLMcode curl_multi_remove_handle(CURLM* p,CURL*){m(p)->easy=nullptr;return CURLM_OK;}
CURLMcode curl_multi_perform(CURLM* p,int* count) {
    auto& a=*m(p)->easy;
    // Like libcurl, call write again in one drive, even if the first
    // delivery filled the output; the next chunk must be explicitly paused.
    push(a);push(a);*count=a.done?0:1;return CURLM_OK;
}
CURLMsg* curl_multi_info_read(CURLM* p,int* count) {
    *count=0;auto& a=*m(p)->easy;
    if(!a.done || a.changed)return nullptr;
    a.changed=true;
    auto& msg=m(p)->msg;msg.msg=CURLMSG_DONE;msg.easy_handle=reinterpret_cast<CURL*>(&a);msg.data.result=a.error;return &msg;
}
CURLMcode curl_multi_poll(CURLM*,struct curl_waitfd[],unsigned int,int,int*){return CURLM_OK;}
CURLcode curl_easy_pause(CURL* h,int how){assert(how==CURLPAUSE_CONT);e(h)->parked=false;push(*e(h));return CURLE_OK;}
curl_slist* curl_slist_append(curl_slist* head,const char*){return head?head:new curl_slist{};}
void curl_slist_free_all(curl_slist* p){delete p;}
}

int main(int argc,char** argv){
    if(argc==2 && std::string_view(argv[1])=="--hls"){testSingleGet();testSingleGetFmp4();return 0;}
    using namespace qdnx;
    using namespace qdnx::nativehttp;
    assert(socketFor("tls://CDN.uc.cn:443","cdn.uc.cn","tls://"));
    assert(!socketFor("tcp://cdn.uc.cn:443","cdn.uc.cn","tls://"));
    assert(!socketFor("tls://cdn.uc.cn:80","cdn.uc.cn","tls://"));
    assert(!socketFor("tls://cdn.uc.cn.evil.invalid:443","cdn.uc.cn","tls://"));
    assert(!socketFor("tls://cdn.uc.cn:443?listen=1","cdn.uc.cn","tls://"));
    Headers h;h.line("HTTP/1.1 206 Partial Content");h.line("Content-Range: bytes 11-30/77");
    h.line("Content-Length: 20");h.line("ETag: \"abcd\"");h.line("");
    assert(continuation(h.values,77,11,"\"abcd\"").value.length==20);
    assert(!continuation(h.values,78,11,"\"abcd\"") && !continuation(h.values,77,12,"\"abcd\""));
    h.line("ETag: trailing metadata ignored");assert(continuation(h.values,77,11,"\"abcd\""));
    h.reset();h.line("HTTP/1.1 200 OK");h.line("Content-Type: text/html");h.line("Content-Length: 77");
    assert(!continuation(h.values,77,0,{}) && !continuation(h.values,77,2,{}));
    h.line("Content-Length: 78");assert(h.values.invalid);
    Account account;
    std::atomic_bool cancel{false};
    for(const auto trial : {Healthy,Sequential200,Capped,Disconnect,WrongTotal,Redirect,BadRedirect}){
        scenario=trial;requests.clear();File file;
        Reader reader(account,file,nullptr,cancel,{});
        if(trial==WrongTotal || trial==BadRedirect){
            unsigned char b[4]{};
            auto result=reader.read(0,b,4);
            assert(!result && requests.size()==1 && b[0]==0);
        } else {
            consume(reader,0,Total);
            assert(file.tag=="\"unit\"");
            if(trial==Sequential200)assert(requests.size()==1 && requests[0].offset==0);
            if(trial==Healthy){
                assert(requests.size()==1 && requests[0].cookie);
                reader.seek();consume(reader,999,Total);
                assert(requests.size()==2 && requests[1].offset==999);
                cancel=true;unsigned char b[4]{};
                assert(reader.read(Total,b,4).error.kind==Error::Cancelled);cancel=false;
            }
            if(trial==Capped){
                assert(requests.size()==4);
                for(int i=0;i<4;++i)assert(requests[i].offset==370*i);
            }
            if(trial==Disconnect)assert(requests.size()==2 && requests[1].offset==291);
            if(trial==Redirect)assert(requests.size()==2 && requests[0].cookie && !requests[1].cookie &&
                                     requests[1].host=="media.uc.cn");
        }
    }
}
