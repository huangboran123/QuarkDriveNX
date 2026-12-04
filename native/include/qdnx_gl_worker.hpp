#pragma once

#include <cstdint>
#include <memory>

struct mpv_handle;

namespace qdnx {

// One producer context owns libmpv and its FBOs. The window samples only a
// completed texture. No decoded pixels cross through the application or SD.
class GlMovieWorker {
public:
    struct Frame {
        unsigned texture = 0;
        int width = 0, height = 0;
        std::uint64_t picture = 0, renderUs = 0, wakeUs = 0;
    };
    GlMovieWorker();
    ~GlMovieWorker();
    bool start(mpv_handle*, int width, int height);
    bool active() const { return !!impl_; }
    void resize(int width, int height);
    // Window thread: -1 = failure, 0 = keep showing last picture, 1 = new texture.
    int poll(Frame&);
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
