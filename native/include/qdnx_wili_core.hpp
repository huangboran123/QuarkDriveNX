#pragma once

#include <cstdint>
#include <functional>
#include <memory>

struct mpv_handle;

namespace qdnx {
namespace upstream { class MPVCore; }

class WiliCore {
public:
    struct Picture {
        int result, width, height;
        unsigned texture;
        bool visible, fresh;
        std::uint64_t renderUs, wakeUs;
    };
    WiliCore() = default;
    ~WiliCore();
    WiliCore(const WiliCore&) = delete;
    WiliCore& operator=(const WiliCore&) = delete;
    static int configureVideo(mpv_handle*, bool hardware, bool lowQuality);
    int attach(mpv_handle*, bool video, std::function<void()> events,
               std::function<void(const Picture&)> picture);
    int loadAuthorized(const char* uri);
    bool draw(int x, int y, int w, int h, float scale);
#if defined(QDNX_WINDOW_SWAP)
    void windowSwapped(); // Only after the real window swap for a composed video layer.
#endif
    void detach();
private:
    std::shared_ptr<upstream::MPVCore> core_;
};

#if defined(QDNX_HEADLESS_GL)
// Test equivalent of Borealis performSyncTasks, AFTER the window swap.
void wiliTestEndFrame();
#endif
}
