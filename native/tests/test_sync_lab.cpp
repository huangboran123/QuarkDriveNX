#ifdef NDEBUG
#undef NDEBUG
#endif
#include "qdnx_sync_lab.hpp"
#include <cassert>
#include <cstring>
struct vo{};struct vo_frame{std::int64_t pts;int duration;};struct MPContext{};
using namespace qdnx::syncbench;
static I64 t=3000000,dc=0;static int forwarded=0;
extern "C" I64 mp_time_us(){return t;}
extern "C" I64 vo_get_drop_count(vo*){return dc;}
extern "C" bool __real_update_subtitles(MPContext*,double){return true;}
extern "C" double __real_playing_audio_pts(MPContext*){return 79.99;}
extern "C" void __real_vo_queue_frame(vo*,vo_frame*){++forwarded;}
extern "C" void __real_vo_increment_drop_count(vo*,I64 n){dc+=n;}
extern "C" bool __wrap_update_subtitles(MPContext*,double);
extern "C" double __wrap_playing_audio_pts(MPContext*);
extern "C" void __wrap_vo_queue_frame(vo*,vo_frame*);
extern "C" void __wrap_vo_increment_drop_count(vo*,I64);
int get32(const Report& r,int i){int v;std::memcpy(&v,r.data()+i,4);return v;}
int main(){
    vo v;MPContext c;vo_frame f{t,40000};
    auto emit=[&](double pts){__wrap_update_subtitles(&c,pts);__wrap_playing_audio_pts(&c);
                             f.pts=t+1000;__wrap_vo_queue_frame(&v,&f);};
    begin(Before);emit(102);assert(get32(feature(2),8)==0); // old position before seek
    emit(75);emit(80);auto plan=f.pts;
    assert(feature(2)[33] && get32(feature(4),20)==80000000); // readable before completion
    rendered(plan,t+1010,t+1100,t+2010);reported(plan,t+2300);
    swapped(plan,t+18000);swapped(plan,t+35000); // same texture, not a second frame
    t+=40000;emit(80.04);__wrap_vo_increment_drop_count(&v,1);
    t+=39960000;emit(120);assert(finished() && !drained());t+=700000;assert(drained());
    auto h=feature(2);assert(h[6] && !h[7] && get32(h,8)==2 && get32(h,16)==1 && get32(h,20)==1);
    auto b=feature(4),a=feature(4);assert(get32(a,20)==80000000 && get32(a,40)==100 && get32(a,48)==17000);
    assert(get32(a,52)==1300 && get32(b,48)==INT32_MIN);
    begin(After);assert(fixed());emit(75);emit(80);t+=40000000;emit(120);
    finish(true);assert(feature(2)[5]==Complete && get32(feature(3),8)==1);
    begin(Before);assert(!fixed());detach();assert(fixed() && phase()==Aborted && feature(2)[32]==PlayerClosed && forwarded==8);
}
