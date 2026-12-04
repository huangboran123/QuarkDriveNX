// OpenGL FBO/quad route based on wiliwili MPVCore (v1.6.0, GPL-3.0).
// See borealis/WILIWILI-REFERENCE.md. No deko3d, video readback or CPU upload.
#include "qdnx_wili_gl.hpp"
#if defined(QDNX_HEADLESS_GL)
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#else
#include <glad/glad.h>
#endif
#include <mpv/client.h>
#include <mpv/render_gl.h>

namespace qdnx {
namespace {
GLuint shader(GLenum type, const char* source) {
    const GLuint name = glCreateShader(type);
    if (!name) return 0;
    glShaderSource(name, 1, &source, nullptr);
    glCompileShader(name);
    GLint ok = 0;
    glGetShaderiv(name, GL_COMPILE_STATUS, &ok);
    if (ok) return name;
    glDeleteShader(name);
    return 0;
}
}

bool WiliGlSurface::createQuad() {
    constexpr const char* vert =
        "#version 150 core\n"
        "in vec2 corner; uniform vec4 rect; out vec2 uv;"
        "void main(){ uv=corner; gl_Position=vec4(mix(rect.xy,rect.zw,corner),0.0,1.0); }";
    constexpr const char* frag =
        "#version 150 core\n"
        "uniform sampler2D movie; in vec2 uv; out vec4 color;"
        "void main(){ color=vec4(texture(movie,uv).rgb,1.0); }";
    const GLuint vs = shader(GL_VERTEX_SHADER, vert), fs = shader(GL_FRAGMENT_SHADER, frag);
    if (vs && fs) {
        program_ = glCreateProgram();
        if (program_) {
            glAttachShader(program_, vs); glAttachShader(program_, fs);
            glBindAttribLocation(program_, 0, "corner");
            glLinkProgram(program_);
        }
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    GLint linked = 0;
    if (program_) glGetProgramiv(program_, GL_LINK_STATUS, &linked);
    if (!linked || (rect_ = glGetUniformLocation(program_, "rect")) < 0) return false;
    // A GLSL sampler initially points at texture unit 0.
    GLint oldVao = 0, oldBuffer = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oldVao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &oldBuffer);
    glGenVertexArrays(1, &vao_); glGenBuffers(1, &vbo_);
    if (!vao_ || !vbo_) return false;
    constexpr GLfloat quad[]{0,0, 1,0, 0,1, 1,1};
    glBindVertexArray(vao_); glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindVertexArray(oldVao); glBindBuffer(GL_ARRAY_BUFFER, oldBuffer);
    return true;
}

bool WiliGlSurface::prepareQuad() {
    if (program_) return true;
    if (createQuad()) return true;
    reset(); return false;
}

bool WiliGlSurface::prepare(int w, int h, bool needQuad) {
    if (w <= 0 || h <= 0 || w > 1920 || h > 1080) return false;
    if (needQuad && !prepareQuad()) { reset(); return false; }
    if (fbo_ && width_ == w && height_ == h) return true;
    GLint tex = 0, draw = 0, read = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    if (!tex_) glGenTextures(1, &tex_);
    if (!fbo_) glGenFramebuffers(1, &fbo_);
    if (!fbo_ || !tex_) return false;
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
    GLint tw = 0, th = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &tw);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
    const bool ok = tw == w && th == h && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw); glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
    glBindTexture(GL_TEXTURE_2D, tex);
    width_ = ok ? w : 0; height_ = ok ? h : 0; valid_ = false;
    return ok;
}

int WiliGlSurface::render(mpv_render_context* context, int blockForTarget, bool reportSwap) {
    if (!context || !width_) return MPV_ERROR_VO_INIT_FAILED;
    GLint draw = 0, read = 0, viewport[4]{};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_VIEWPORT, viewport);
    mpv_opengl_fbo target{static_cast<int>(fbo_), width_, height_, GL_RGBA8};
    int flip = 1;
    mpv_render_param args[]{{MPV_RENDER_PARAM_OPENGL_FBO, &target}, {MPV_RENDER_PARAM_FLIP_Y, &flip},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &blockForTarget}, {}};
    const int rc = mpv_render_context_render(context, args);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw); glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    valid_ = rc >= 0;
    if (valid_ && reportSwap) mpv_render_context_report_swap(context);
    return rc;
}

bool WiliGlSurface::draw(float left, float bottom, float right, float top) const {
    return valid_ && drawTexture(tex_, left, bottom, right, top);
}

bool WiliGlSurface::drawTexture(unsigned texture, float left, float bottom, float right, float top) const {
    if (!program_ || !texture || left >= right || bottom >= top) return false;
    GLint oldProgram = 0, oldVao = 0, unit = 0, tex = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &oldProgram); glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oldVao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit); glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    // The opaque movie is drawn before NanoVG's controls. Don't inherit a
    // stale 2D clip/blend or leave a changed state for the following UI draw.
    constexpr GLenum caps[]{GL_BLEND, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_SCISSOR_TEST, GL_CULL_FACE};
    GLboolean enabled[5]{};
    for (unsigned i = 0; i < 5; ++i) { enabled[i] = glIsEnabled(caps[i]); if (enabled[i]) glDisable(caps[i]); }
    glUseProgram(program_); glBindVertexArray(vao_); glBindTexture(GL_TEXTURE_2D, texture);
    glUniform4f(rect_, left, bottom, right, top);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D, tex); glActiveTexture(unit);
    glBindVertexArray(oldVao); glUseProgram(oldProgram);
    for (unsigned i = 0; i < 5; ++i) if (enabled[i]) glEnable(caps[i]);
    return true;
}

void WiliGlSurface::reset() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (program_) glDeleteProgram(program_);
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (tex_) glDeleteTextures(1, &tex_);
    fbo_ = tex_ = program_ = vao_ = vbo_ = 0;
    width_ = height_ = 0; valid_ = false;
}
}
