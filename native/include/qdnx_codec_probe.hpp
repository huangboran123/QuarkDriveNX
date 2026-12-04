#pragma once
#include "qdnx_pipeline.hpp"
namespace qdnx {
// One player at a time. Start before loadfile; stop after libmpv's worker threads join.
void beginCodecProbe();
void endCodecProbe();
CodecCounts readCodecProbe();
}
