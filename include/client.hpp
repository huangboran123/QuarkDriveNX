#pragma once

#include "util.hpp"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace cloud {

struct Entry {
    std::string fid;
    std::string name;
    bool folder = false;
    bool playable = false;
    bool sized = false;
    std::uint64_t size = 0;
};

struct Page {
    std::vector<Entry> rows;
    int page = 0;
    int total = 0;
    bool more = false;
    bool playback = false;
};

enum class WorkPhase : unsigned { Loading, Preparing, Copying, Finalizing };

struct Progress {
    std::atomic<WorkPhase> phase{WorkPhase::Loading};
    std::atomic<std::uint64_t> received{0};
    std::atomic<std::uint64_t> total{0};
    std::atomic<bool> cancel{false};
};

struct Answer {
    bool ok = false;
    std::string message;
    Page page;
    std::string url;
    std::string job;
    std::string saved;
    int expires = 0;
};

bool loadConfig(Config& config);
Answer readPage(const Config& config, const std::string& parent, int page, bool refresh, Progress& progress);
Answer transfer(const Config& config, const std::string& parent, const Entry& entry, bool play, Progress& progress);
Answer getQr(const Config& config, Progress& progress);
void forgetJob(const Config& config, const std::string& job);
bool playerInstalled();

}
