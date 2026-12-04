// Private 720p A/B experiment. The wrappers forward every call unchanged.
// mpv v0.36.0 player/video.c supplies update_subtitles(next_frames[0]->pts),
// playing_audio_pts() and vo_queue_frame() on the same player-core thread.
// No decoded pixels, subtitle text, URLs or metadata are read or stored.
#include "qdnx_sync_lab.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

struct vo; struct vo_frame; struct MPContext;
extern "C" std::int64_t mp_time_us();
extern "C" std::int64_t vo_get_drop_count(vo*);
extern "C" void __real_vo_queue_frame(vo*,vo_frame*);
extern "C" void __real_vo_increment_drop_count(vo*,std::int64_t);
extern "C" bool __real_update_subtitles(MPContext*,double);
extern "C" double __real_playing_audio_pts(MPContext*);

namespace qdnx::syncbench {
namespace {
constexpr I64 NA=std::numeric_limits<I64>::min();
constexpr int Missing=std::numeric_limits<std::int32_t>::min();
struct Frame {
    I64 plan=NA, video=NA, audio=NA, audioAt=NA, queue=NA, callback=NA, render=NA, done=NA, swap=NA, report=NA;
    int duration=-1, drops=-1;
};
struct Run {
    std::array<Frame,Capacity> rows;
    int n=0,cursor=0,overflow=0,timeout0=0,timeout1=0,drop0=-1,drop1=-1;
    bool primed=false,ended=false,invalid=false;
    I64 firstAt=NA,endAt=NA;
    void reset(){n=cursor=overflow=0;timeout0=timeout1=0;drop0=drop1=-1;
                 primed=ended=invalid=false;firstAt=endAt=NA;}
};
std::array<Run,2> runs;
std::mutex mutex;
std::atomic<Phase> mode{Idle};
Stop stopped=None;
std::atomic<int> timeouts{0};
struct Source {std::thread::id thread{}; MPContext* ctx=nullptr; I64 video=NA,audio=NA,audioAt=NA;};
std::array<Source,8> sources{};
bool active(Phase p){return p==Before || p==After;}
Run& run(Phase p){return runs[p==Before?0:1];}
Source* slot(MPContext* ctx=nullptr){
    auto id=std::this_thread::get_id();
    for(auto& s:sources)if(s.thread==id){
        if(ctx && s.ctx!=ctx)s={id,ctx,NA,NA,NA};
        return &s;
    }
    if(ctx)for(auto& s:sources)if(s.thread==std::thread::id{}){s={id,ctx,NA,NA,NA};return &s;}
    return nullptr;
}
I64 pts(double t) {return std::isfinite(t)&&t>=0&&t<2147.?std::llround(t*1000000):NA;}
int number(I64 t){return t==NA || t<=Missing || t>INT32_MAX ? Missing : static_cast<int>(t);}
int diff(I64 a,I64 b){return a==NA||b==NA?Missing:number(a-b);}
void w16(Report& r,int o,unsigned n){r[o]=n;r[o+1]=n>>8;}
void w32(Report& r,int o,I64 n){auto u=static_cast<std::uint32_t>(n);for(int i=0;i<4;++i)r[o+i]=u>>(8*i);}
void w64(Report& r,int o,I64 n){auto u=static_cast<std::uint64_t>(n);for(int i=0;i<8;++i)r[o+i]=u>>(8*i);}
Frame* match(Run& r,I64 target){
    if(target<=0)return nullptr;
    for(int i=r.n-1;i>=0 && i>=r.n-12;--i)if(r.rows[i].plan==target)return &r.rows[i];
    if(r.n>12 && target>=r.rows[0].plan && target<=r.rows[r.n-1].plan)
        for(int i=r.n-13;i>=0;--i)if(r.rows[i].plan==target)return &r.rows[i];
    return nullptr;
}
}
I64 now(){return mp_time_us();}
Phase phase(){return mode.load(std::memory_order_acquire);}
bool fixed(){return phase()!=Before;}
bool finished(){std::lock_guard<std::mutex> l(mutex);auto p=phase();return active(p)&&run(p).ended;}
bool drained(){std::lock_guard<std::mutex> l(mutex);auto p=phase();return active(p)&&run(p).ended&&now()-run(p).endAt>=700000;}
void begin(Phase p){
    std::lock_guard<std::mutex> l(mutex);
    if(p==Before){runs[0].reset();runs[1].reset();} else if(p==After)runs[1].reset();else return;
    sources={};stopped=None;mode.store(p,std::memory_order_release);
}
void finish(bool ok,Stop why){std::lock_guard<std::mutex> l(mutex);stopped=why;mode.store(ok?Complete:Aborted,std::memory_order_release);}
void detach(){if(active(phase()))finish(false,PlayerClosed);}
void video(MPContext* ctx,double t){if(!active(phase()))return;std::lock_guard<std::mutex> l(mutex);if(auto s=slot(ctx))s->video=pts(t);}
void audio(MPContext* ctx,double t){if(!active(phase()))return;auto at=now();std::lock_guard<std::mutex> l(mutex);if(auto s=slot(ctx)){s->audio=pts(t);s->audioAt=at;}}
void queue(I64 plan,int duration,int drops,I64 at){
    std::lock_guard<std::mutex> l(mutex);auto p=phase();if(!active(p))return;
    auto& r=run(p);auto s=slot();if(!s || s->video==NA || r.ended)return;
    if(s->video>=70000000 && s->video<80000000)r.primed=true;
    if(!r.primed || s->video<80000000)return;
    if(s->video>=120000000){
        if(r.n){r.ended=true;r.endAt=at;r.drop1=drops;r.timeout1=timeouts.load();}
        return;
    }
    if(!r.n){r.firstAt=at;r.drop0=drops;r.timeout0=timeouts.load();if(s->video>80100000)r.invalid=true;}
    if(r.n==Capacity){++r.overflow;return;}
    if(r.n && s->video<=r.rows[r.n-1].video)r.invalid=true;
    Frame& f=r.rows[r.n++];f={};f.plan=plan>0?plan:NA;f.duration=duration;f.drops=drops;f.queue=at;f.video=s->video;
    if(s->audioAt!=NA && at>=s->audioAt && at-s->audioAt<200000){f.audio=s->audio;f.audioAt=s->audioAt;}
}
void timeout(int n){timeouts.fetch_add(n,std::memory_order_relaxed);}
void rendered(I64 target,I64 cb,I64 at,I64 end){
    if(!active(phase()))return;
    std::lock_guard<std::mutex> l(mutex);auto p=phase();if(active(p))if(auto f=match(run(p),target)){
        f->callback=cb>0?cb:NA;f->render=at;f->done=end;
    }
}
void reported(I64 t,I64 at){if(!active(phase()))return;std::lock_guard<std::mutex> l(mutex);auto p=phase();if(active(p))if(auto f=match(run(p),t))if(f->report==NA)f->report=at;}
void swapped(I64 t,I64 at){if(!active(phase()))return;std::lock_guard<std::mutex> l(mutex);auto p=phase();if(active(p))if(auto f=match(run(p),t))if(f->swap==NA)f->swap=at;}
Report feature(unsigned id){
    Report b{};b[0]=id;
    std::lock_guard<std::mutex> l(mutex);auto p=phase();b[5]=p;
    auto& r=runs[id==2||id==4?0:1];
    if(id==2 || id==3){
        std::memcpy(b.data()+1,"QDS1",4);b[6]=r.ended;b[7]=r.invalid||r.overflow;
        w32(b,8,r.n);w32(b,12,r.drop0);w32(b,16,r.drop1);w32(b,20,r.timeout1-r.timeout0);
        w32(b,24,diff(r.endAt,r.firstAt));w32(b,28,r.overflow);
        b[32]=stopped;b[33]=r.primed;
        return b;
    }
    std::memcpy(b.data()+1,"QDF1",4);w16(b,8,r.n);
    if(!r.n){w16(b,6,0xffff);return b;} // partial rows are recoverable; never treated as a complete run
    int i=r.cursor++%r.n;auto& f=r.rows[i];w16(b,6,i);w64(b,12,f.plan);
    w32(b,20,number(f.video));w32(b,24,number(f.audio));w32(b,28,diff(f.audioAt,f.plan));
    w32(b,32,diff(f.queue,f.plan));w32(b,36,diff(f.callback,f.plan));w32(b,40,diff(f.render,f.plan));
    w32(b,44,diff(f.done,f.plan));w32(b,48,diff(f.swap,f.plan));w32(b,52,diff(f.report,f.plan));
    w32(b,56,f.duration);w32(b,60,f.drops);return b;
}
}

extern "C" bool __wrap_update_subtitles(MPContext* ctx,double t){
    auto ok=__real_update_subtitles(ctx,t);if(ok)qdnx::syncbench::video(ctx,t);return ok;
}
extern "C" double __wrap_playing_audio_pts(MPContext* ctx){
    auto value=__real_playing_audio_pts(ctx);qdnx::syncbench::audio(ctx,value);return value;
}
extern "C" void __wrap_vo_queue_frame(vo* v,vo_frame* f){
    auto p=qdnx::syncbench::phase();if(f && (p==qdnx::syncbench::Before || p==qdnx::syncbench::After)){
        // Pinned v0.36.0 vo.h: first fields int64_t pts; int duration. Use
        // memcpy, not a type-punning cast; never read any pixel/plane pointer.
        std::int64_t plan=0;int duration=-1;std::memcpy(&plan,f,8);
        std::memcpy(&duration,reinterpret_cast<const unsigned char*>(f)+8,4);
        auto at=qdnx::syncbench::now();auto drops=vo_get_drop_count(v);
        qdnx::syncbench::queue(plan,duration,static_cast<int>(drops),at);
    }
    __real_vo_queue_frame(v,f);
}
extern "C" void __wrap_vo_increment_drop_count(vo* v,std::int64_t n){
    // In the pinned OpenGL link ONLY vo_libmpv.c imports this symbol (verified with nm).
    // Its cleanup path runs after next_frame was not consumed within flip_page's timeout.
    __real_vo_increment_drop_count(v,n);qdnx::syncbench::timeout(static_cast<int>(n));
}
