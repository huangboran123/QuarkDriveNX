#pragma once
#include <array>
#include <cstdint>

#if defined(QDNX_GL_PRESENT) && !defined(QDNX_SYNC_LAB)
// Production builds compile the measured B scheduling path, but not the
// capture ledger, private VO probes, HID interface, or automatic seeks.
extern "C" std::int64_t mp_time_us();
namespace qdnx::syncbench {
using I64=std::int64_t;
constexpr bool fixed(){return true;}
inline I64 now(){return mp_time_us();}
inline void rendered(I64,I64,I64,I64){}
inline void reported(I64,I64){}
inline void swapped(I64,I64){}
inline void detach(){}
void afterDisplaySwap();
}
#else
namespace qdnx::syncbench {
using I64=std::int64_t;
using Report=std::array<std::uint8_t,64>;
constexpr double Preroll=75., First=80., Last=120.;
constexpr int Capacity=1536; // 40 s at 25 fps; reject, never truncate silently.
enum Phase : unsigned { Idle, Before, After, Complete, Aborted };
enum Stop : unsigned { None, UserBack, PlayerClosed, PlayerError, ReachedEof, SeekRefused };
Phase phase();
bool fixed();                              // normal use defaults to the fix
bool finished();                           // exact end detected by VO queue
bool drained();                            // last measured frame had time to be swapped
void begin(Phase); void finish(bool ok,Stop why=None);
void detach();                             // cancel an unfinished run only
I64 now();                                 // same epoch as MPV_RENDER_PARAM_NEXT_FRAME_INFO
void rendered(I64 target,I64 callback,I64 begin,I64 end);
void reported(I64 target,I64 time);
void swapped(I64 target,I64 time);
void afterDisplaySwap();                   // UI thread; GLFW has actually returned
Report feature(unsigned id);               // read-only HID: 2/3 summaries, 4/5 rows
}
#endif
