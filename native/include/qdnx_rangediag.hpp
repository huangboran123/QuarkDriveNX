#pragma once

#include <array>

#include "qdnx_netdiag.hpp"

namespace qdnx::rangediag {

inline constexpr std::uint64_t Window = 8u * 1024u * 1024u;
inline constexpr std::uint64_t PayloadBudget = 4 * Window + 1;
inline constexpr Tick BudgetUs = 60'000'000, StageUs = 16'000'000, MinSingleDataUs = 250'000;

enum class Verdict { None, TooSmall, Unclear, NoGain, Gain };

struct Pair {
    Tick singleData = 0, dualData = 0, singleWall = 0, dualWall = 0;
    bool overlap = false;
};

struct Report {
    long probeStatus = 0;
    bool rangeVerified = false;
    Verdict verdict = Verdict::None;
    unsigned pairs = 0;
    std::array<Pair,2> samples{};

    std::optional<double> singleMBps() const {
        return pairs == samples.size() ? netdiag::Sample{2 * Window, samples[0].singleData + samples[1].singleData}.megabytesPerSecond()
                                       : std::nullopt;
    }
    std::optional<double> dualMBps() const {
        return pairs == samples.size() ? netdiag::Sample{2 * Window, samples[0].dualData + samples[1].dualData}.megabytesPerSecond()
                                       : std::nullopt;
    }
};

} // namespace qdnx::rangediag
