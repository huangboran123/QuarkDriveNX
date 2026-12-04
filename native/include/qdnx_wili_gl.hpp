#pragma once

struct mpv_render_context;

namespace qdnx {

// wiliwili Switch/OpenGL (MPV_USE_FB): mpv updates one GPU texture; the
// window redraws that texture independently of the movie's frame rate.
// All methods run on the thread owning the current OpenGL context.
class WiliGlSurface {
public:
    WiliGlSurface() = default;
    WiliGlSurface(const WiliGlSurface&) = delete;
    WiliGlSurface& operator=(const WiliGlSurface&) = delete;
    bool prepare(int width, int height, bool needQuad = true);
    bool prepareQuad();
    int render(mpv_render_context* context, int blockForTarget = 1, bool reportSwap = true);
    bool draw(float left, float bottom, float right, float top) const;
    bool drawTexture(unsigned texture, float left, float bottom, float right, float top) const;
    void reset();
    unsigned texture() const { return tex_; }
private:
    bool createQuad();
    unsigned fbo_ = 0, tex_ = 0, program_ = 0, vao_ = 0, vbo_ = 0;
    int rect_ = -1, width_ = 0, height_ = 0;
    bool valid_ = false;
};

}
