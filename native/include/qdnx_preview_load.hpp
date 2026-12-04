#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>

#include "util.hpp"

namespace qdnx {

enum class PreviewPhase { Idle, Authorize, Parse, Render };

struct PreviewLoadView {
    PreviewPhase phase = PreviewPhase::Idle;
    std::uint64_t bytes = 0, planned = 0;
    bool reading = false;
    bool operator==(const PreviewLoadView& o) const {
        return phase == o.phase && bytes == o.bytes && planned == o.planned && reading == o.reading;
    }
    int percent() const { return planned ? static_cast<int>(100 * std::min(bytes, planned) / planned) : -1; }
};

// Single writer (preview worker/HTTP body sink), UI copies only these numeric fields.
class PreviewLoad {
public:
    void reset() { std::lock_guard<std::mutex> lock(mutex_); state_ = {}; state_.phase = PreviewPhase::Authorize; }
    void stage(PreviewPhase phase) { std::lock_guard<std::mutex> lock(mutex_); state_.phase = phase; }
    void plan(std::uint64_t count) { std::lock_guard<std::mutex> lock(mutex_); state_.planned = count; }
    void read(bool active) { std::lock_guard<std::mutex> lock(mutex_); state_.reading = active; }
    void receive(std::size_t bytes) { std::lock_guard<std::mutex> lock(mutex_); state_.bytes += bytes; }
    PreviewLoadView snapshot() const { std::lock_guard<std::mutex> lock(mutex_); return state_; }
private:
    mutable std::mutex mutex_;
    PreviewLoadView state_;
};

inline std::string previewLoadLabel(const PreviewLoadView& state) {
    const auto* stage = state.reading ? "正在读取" : state.phase == PreviewPhase::Render ? "正在生成预览" :
                        state.phase == PreviewPhase::Parse ? "正在解析文档" : "正在准备预览";
    std::string result(stage);
    if (state.bytes || state.planned) {
        result += " · 已读取 " + cloud::humanSize(state.bytes);
        if (state.planned) result += " / " + cloud::humanSize(state.planned) + "（" + std::to_string(state.percent()) + "%）";
    }
    return result;
}

}
