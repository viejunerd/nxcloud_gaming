#include "gl_video_renderer.hpp"

#ifdef __SWITCH2__

#include <switch.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#define SDL_MAIN_HANDLED
#include <SDL2/SDL_ttf.h>

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "upscale_shaders.hpp"

namespace gnx::stream {

namespace {

struct Vertex {
    float x, y;
    float u, v;
};

constexpr Vertex kQuad[4] = {
    {-1.0f, +1.0f, 0.0f, 0.0f},
    {-1.0f, -1.0f, 0.0f, 1.0f},
    {+1.0f, +1.0f, 1.0f, 0.0f},
    {+1.0f, -1.0f, 1.0f, 1.0f},
};

constexpr Vertex kHudQuad[4] = {
    {-0.98f, +0.98f, 0.0f, 0.0f},
    {-0.98f, +0.66f, 0.0f, 1.0f},
    {-0.40f, +0.98f, 1.0f, 0.0f},
    {-0.40f, +0.66f, 1.0f, 1.0f},
};

const char* kVertexShaderSrc = R"(#version 300 es
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
out vec2 vUv;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    vUv = inUv;
}
)";

const char* kVideoFragmentSrc = R"(#version 300 es
precision highp float;
in vec2 vUv;
out vec4 outColor;

uniform sampler2D plane0;
uniform sampler2D plane1;
uniform mat3 uYuvMat;
uniform vec3 uOffset;
uniform vec4 uSharpData;

void main() {
    vec2 px = uSharpData.zw;
    vec2 lmax = vec2(1.0) - 0.5 * px;
    vec2 cmax = vec2(1.0) - px;
    vec2 luv = clamp(vUv, 0.5 * px, lmax);

    float y = texture(plane0, luv).r;
    if (uSharpData.x > 0.0) {
        float yl = texture(plane0, clamp(luv - vec2(px.x, 0.0), 0.5 * px, lmax)).r;
        float yr = texture(plane0, clamp(luv + vec2(px.x, 0.0), 0.5 * px, lmax)).r;
        float yu = texture(plane0, clamp(luv - vec2(0.0, px.y), 0.5 * px, lmax)).r;
        float yd = texture(plane0, clamp(luv + vec2(0.0, px.y), 0.5 * px, lmax)).r;
        float average = 0.25 * (yl + yr + yu + yd);
        float lo = min(y, min(min(yl, yr), min(yu, yd)));
        float hi = max(y, max(max(yl, yr), max(yu, yd)));
        y = clamp(y + (y - average) * uSharpData.x,
                  max(0.0, lo - uSharpData.y),
                  min(1.0, hi + uSharpData.y));
    }

    vec2 cuv = clamp(vUv, px, cmax);
    vec2 uv_sample = texture(plane1, cuv).rg;
    vec3 yuv = vec3(y, uv_sample.r, uv_sample.g) - uOffset;
    vec3 rgb = uYuvMat * yuv;
    outColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

const char* kHudFragmentSrc = R"(#version 300 es
precision mediump float;
in vec2 vUv;
out vec4 outColor;
uniform sampler2D hudTex;
void main() {
    outColor = texture(hudTex, vUv);
}
)";

// Column-major YUV->RGB matrices matching shaders/video_fsh.glsl / DkVideoRenderer.
const float kBt601Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f,    -0.3917f,
                            2.0172f, 1.5960f, -0.8129f, 0.0f};
const float kBt601Full[9] = {1.0f, 1.0f, 1.0f, 0.0f,     -0.3441f,
                             1.7720f, 1.4020f, -0.7141f, 0.0f};
const float kBt709Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f,    -0.2132f,
                            2.1124f, 1.7927f, -0.5329f, 0.0f};
const float kBt709Full[9] = {1.0f, 1.0f, 1.0f, 0.0f,     -0.1873f,
                             1.8556f, 1.5748f, -0.4681f, 0.0f};
const float kBt2020Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f,    -0.1874f,
                             2.1418f, 1.6781f, -0.6505f, 0.0f};
const float kBt2020Full[9] = {1.0f, 1.0f, 1.0f, 0.0f,     -0.1646f,
                              1.8814f, 1.4746f, -0.5714f, 0.0f};

const float* color_matrix(int space, bool full) {
    switch (space) {
        case 5:  // BT.470BG
        case 6:  // SMPTE 170M
            return full ? kBt601Full : kBt601Lim;
        case 1:  // BT.709
            return full ? kBt709Full : kBt709Lim;
        case 9:   // BT.2020 NCL
        case 10:  // BT.2020 CL
            return full ? kBt2020Full : kBt2020Lim;
        default:
            return full ? kBt709Full : kBt709Lim;
    }
}

GLuint compile_shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint build_program(const char* vsrc, const char* fsrc) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vsrc);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fsrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

}  // namespace

GlesVideoRenderer::~GlesVideoRenderer() { shutdown(); }

void GlesVideoRenderer::logf(const char* fmt, ...) {
    if (!log_) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log_(buf);
}

// The size of the image given to the console: 1080p, the handheld screen's own
// and the least a TV gets, or more if the video has more lines or is to be
// upscaled to more, and the TV takes it.
void GlesVideoRenderer::pick_output_size() {
    int height = 1080;
    s32 screen_w = 0, screen_h = 0;
    if (appletGetOperationMode() == AppletOperationMode_Console &&
        R_SUCCEEDED(appletGetDefaultDisplayResolution(&screen_w, &screen_h)))
        screen_height_ = screen_h;
    else
        screen_height_ = 1080;
    if (!full_hd_only_)
        height = std::clamp(
            std::min(std::max(upscale_, video_lines_), screen_height_), 1080,
            2160);
    want_height_ = static_cast<uint32_t>(height);
    want_width_ = want_height_ * 16 / 9;
}

// Follows docking, undocking and the setting. False: the surface does not have
// its new size yet, and what is drawn on it would be cut.
bool GlesVideoRenderer::update_output_size() {
    const uint32_t width = want_width_, height = want_height_;
    // Once a second besides: after docking, the TV's size takes a moment.
    const uint32_t ticks = SDL_GetTicks();
    const int mode = appletGetOperationMode();
    if (mode != sized_for_mode_ || upscale_ != sized_for_upscale_ ||
        video_lines_ != sized_for_video_ ||
        SDL_TICKS_PASSED(ticks, next_size_check_)) {
        sized_for_mode_ = mode;
        sized_for_upscale_ = upscale_;
        sized_for_video_ = video_lines_;
        next_size_check_ = ticks + 1000;
        pick_output_size();
    }
    if (width != want_width_ || height != want_height_) {
        // The driver makes the surface again when the window changes.
        nwindowSetDimensions(nwindowGetDefault(), want_width_, want_height_);
        wait_frames_ = 5;
        logf("gles: output %ux%u (screen %d lines)", want_width_, want_height_,
             screen_height_);
    }
    EGLint surface_w = 0, surface_h = 0;
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    if (eglQuerySurface(eglGetCurrentDisplay(), surface, EGL_WIDTH, &surface_w) &&
        eglQuerySurface(eglGetCurrentDisplay(), surface, EGL_HEIGHT, &surface_h) &&
        surface_w > 0 && surface_h > 0) {
        fb_width_ = surface_w;
        fb_height_ = surface_h;
    }
    if (fb_height_ == static_cast<int>(want_height_)) {
        wait_frames_ = 0;
        return true;
    }
    if (wait_frames_ > 0 && --wait_frames_ == 0)
        logf("gles: the surface stays at %dx%d", fb_width_, fb_height_);
    return wait_frames_ == 0;  // it never came: drawn to the size there is
}

// Shows what was drawn. If the console has no room for a surface this big, it
// goes back to 1080p for the rest of the session.
void GlesVideoRenderer::present() {
    const bool big = want_height_ > 1080;
    if (big) SDL_ClearError();
    SDL_GL_SwapWindow(window_);
    if (big && *SDL_GetError()) {
        logf("gles: %ux%u failed: %s", want_width_, want_height_, SDL_GetError());
        full_hd_only_ = true;
        next_size_check_ = SDL_GetTicks();
    }
}

bool GlesVideoRenderer::init(SDL_Window* window) {
    if (initialized_) return true;
    if (!window) {
        logf("gles: null SDL_Window");
        return false;
    }
    window_ = window;

    full_hd_only_ = false;
    video_lines_ = 0;
    next_size_check_ = SDL_GetTicks();
    wait_frames_ = 0;
    pick_output_size();
    // This has SDL make the window's surface again, with that size.
    SDL_SetWindowSize(window_, static_cast<int>(want_width_),
                      static_cast<int>(want_height_));
    fb_width_ = static_cast<int>(want_width_);
    fb_height_ = static_cast<int>(want_height_);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    gl_ctx_ = SDL_GL_CreateContext(window_);
    if (!gl_ctx_) {
        logf("gles: SDL_GL_CreateContext failed: %s", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window_, gl_ctx_);
    SDL_GL_SetSwapInterval(1);

    video_prog_ = build_program(kVertexShaderSrc, kVideoFragmentSrc);
    hud_prog_ = build_program(kVertexShaderSrc, kHudFragmentSrc);
    if (!video_prog_ || !hud_prog_) {
        logf("gles: shader compile/link failed");
        shutdown();
        return false;
    }

    glUseProgram(video_prog_);
    glUniform1i(glGetUniformLocation(video_prog_, "plane0"), 0);
    glUniform1i(glGetUniformLocation(video_prog_, "plane1"), 1);
    loc_yuvmat_ = glGetUniformLocation(video_prog_, "uYuvMat");
    loc_offset_ = glGetUniformLocation(video_prog_, "uOffset");
    loc_sharp_ = glGetUniformLocation(video_prog_, "uSharpData");

    glUseProgram(hud_prog_);
    glUniform1i(glGetUniformLocation(hud_prog_, "hudTex"), 0);

    // Without these two the video is only not upscaled.
    easu_prog_ = build_program(kVertexShaderSrc, kEasuFragmentSrc);
    rcas_prog_ = build_program(kVertexShaderSrc, kRcasFragmentSrc);
    if (easu_prog_ && rcas_prog_) {
        glUseProgram(easu_prog_);
        glUniform1i(glGetUniformLocation(easu_prog_, "plane0"), 0);
        glUniform1i(glGetUniformLocation(easu_prog_, "plane1"), 1);
        loc_easu_yuvmat_ = glGetUniformLocation(easu_prog_, "uYuvMat");
        loc_easu_offset_ = glGetUniformLocation(easu_prog_, "uOffset");
        loc_easu_detail_ = glGetUniformLocation(easu_prog_, "uDetail");
        glUseProgram(rcas_prog_);
        glUniform1i(glGetUniformLocation(rcas_prog_, "image"), 0);
        loc_rcas_sharp_ = glGetUniformLocation(rcas_prog_, "uSharp");
    } else {
        logf("gles: upscaling shaders failed");
        if (easu_prog_) glDeleteProgram(easu_prog_), easu_prog_ = 0;
        if (rcas_prog_) glDeleteProgram(rcas_prog_), rcas_prog_ = 0;
    }

    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);

    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);

    glGenBuffers(1, &hud_vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, hud_vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kHudQuad), kHudQuad, GL_STATIC_DRAW);

    glGenTextures(1, &y_tex_);
    glBindTexture(GL_TEXTURE_2D, y_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &uv_tex_);
    glBindTexture(GL_TEXTURE_2D, uv_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &hud_tex_);
    glBindTexture(GL_TEXTURE_2D, hud_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    hud_pixels_.assign(kHudTexW * kHudTexH, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kHudTexW, kHudTexH, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, hud_pixels_.data());

    hud_text_cache_.clear();
    hud_dirty_ = false;
    fps_tick_ = 0;
    fps_frames_ = 0;
    fps_last_frame_ = nullptr;
    net_valid_ = false;
    logged_surface_ = false;
    tex_w_ = tex_h_ = 0;

    if (!hud_font_) {
        PlFontData fd;
        if (R_SUCCEEDED(plGetSharedFontByType(&fd, PlSharedFontType_Standard))) {
            SDL_RWops* rw = SDL_RWFromConstMem(fd.address, fd.size);
            if (rw) hud_font_ = TTF_OpenFontRW(rw, 1, 28);
        }
        if (!hud_font_) logf("gles: HUD font unavailable (panel only)");
    }

    initialized_ = true;
    logf("gles: initialized (%dx%d, screen %d lines, GL %s)", fb_width_,
         fb_height_, screen_height_,
         reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    return true;
}

void GlesVideoRenderer::shutdown() {
    if (hud_font_) {
        TTF_CloseFont(hud_font_);
        hud_font_ = nullptr;
    }
    if (gl_ctx_) {
        SDL_GL_MakeCurrent(window_, gl_ctx_);
        if (y_tex_) glDeleteTextures(1, &y_tex_), y_tex_ = 0;
        if (uv_tex_) glDeleteTextures(1, &uv_tex_), uv_tex_ = 0;
        if (hud_tex_) glDeleteTextures(1, &hud_tex_), hud_tex_ = 0;
        drop_target();
        if (vbo_) glDeleteBuffers(1, &vbo_), vbo_ = 0;
        if (hud_vbo_) glDeleteBuffers(1, &hud_vbo_), hud_vbo_ = 0;
        if (vao_) glDeleteVertexArrays(1, &vao_), vao_ = 0;
        if (video_prog_) glDeleteProgram(video_prog_), video_prog_ = 0;
        if (hud_prog_) glDeleteProgram(hud_prog_), hud_prog_ = 0;
        if (easu_prog_) glDeleteProgram(easu_prog_), easu_prog_ = 0;
        if (rcas_prog_) glDeleteProgram(rcas_prog_), rcas_prog_ = 0;
        SDL_GL_MakeCurrent(window_, nullptr);
        SDL_GL_DeleteContext(gl_ctx_);
        gl_ctx_ = nullptr;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    window_ = nullptr;
    initialized_ = false;
    tex_w_ = tex_h_ = 0;
}

bool GlesVideoRenderer::ensure_textures(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width == tex_w_ && height == tex_h_) return true;
    tex_w_ = width;
    tex_h_ = height;

    glBindTexture(GL_TEXTURE_2D, y_tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED,
                 GL_UNSIGNED_BYTE, nullptr);

    glBindTexture(GL_TEXTURE_2D, uv_tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, (width + 1) / 2, (height + 1) / 2, 0,
                 GL_RG, GL_UNSIGNED_BYTE, nullptr);
    return true;
}

void GlesVideoRenderer::drop_target() {
    if (target_fbo_) glDeleteFramebuffers(1, &target_fbo_), target_fbo_ = 0;
    if (target_tex_) glDeleteTextures(1, &target_tex_), target_tex_ = 0;
    target_w_ = target_h_ = 0;
}

// Somewhere to leave the upscaled image for RCAS to read.
bool GlesVideoRenderer::ensure_target(int width, int height) {
    if (width == target_w_ && height == target_h_) return target_fbo_ != 0;
    drop_target();
    target_w_ = width;  // also if it fails, not to try on every frame
    target_h_ = height;
    glGenTextures(1, &target_tex_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, target_tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &target_fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           target_tex_, 0);
    const bool ok =
        glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        logf("gles: no room for RCAS at %dx%d", width, height);
        glDeleteFramebuffers(1, &target_fbo_), target_fbo_ = 0;
        glDeleteTextures(1, &target_tex_), target_tex_ = 0;
    }
    return ok;
}

void GlesVideoRenderer::set_colors(const Switch2Frame* frame, int yuvmat,
                                   int offset) {
    glUniformMatrix3fv(yuvmat, 1, GL_FALSE,
                       color_matrix(frame->colorspace, frame->color_full));
    glUniform3f(offset, frame->color_full ? 0.0f : (16.0f / 255.0f),
                128.0f / 255.0f, 128.0f / 255.0f);
}

void GlesVideoRenderer::draw_quad(uint32_t buffer) {
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<void*>(offsetof(Vertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                          reinterpret_cast<void*>(offsetof(Vertex, u)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// An arrow with its point where the pointer is: white with a dark edge, as
// bars, for which cleared rectangles will do.
void GlesVideoRenderer::draw_pointer() {
    if (pointer_x_ < 0 || pointer_y_ < 0 || pointer_x_ > 1 || pointer_y_ > 1)
        return;
    const int unit = std::max(1, fb_height_ / 360);
    const int x = static_cast<int>(pointer_x_ * fb_width_);
    const int y = static_cast<int>(pointer_y_ * fb_height_);
    auto bar = [&](int left, int top, int width, int height) {
        glScissor(x + left * unit, fb_height_ - y - (top + height) * unit,
                  width * unit, height * unit);
        glClear(GL_COLOR_BUFFER_BIT);
    };
    auto arrow = [&](int edge) {
        for (int row = 0; row < 16; ++row) {
            const int width = row < 12 ? row + 1 : 0;
            if (width > 0)
                bar(-edge, row - edge, width + 2 * edge, 1 + 2 * edge);
            if (row >= 10)  // its tail
                bar(4 + (row - 10) / 2 - edge, row - edge, 3 + 2 * edge,
                    1 + 2 * edge);
        }
    };
    glEnable(GL_SCISSOR_TEST);
    glClearColor(0.05f, 0.05f, 0.05f, 1.0f);
    arrow(1);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    arrow(0);
    glDisable(GL_SCISSOR_TEST);
}

void GlesVideoRenderer::blit_text(const char* s, int x, int y) {
    if (!hud_font_ || !s || !*s) return;
    SDL_Color white{255, 255, 255, 255};
    SDL_Surface* surf = TTF_RenderUTF8_Blended(hud_font_, s, white);
    if (!surf) return;
    SDL_LockSurface(surf);
    int bpp = surf->format->BytesPerPixel;
    for (int j = 0; j < surf->h; ++j) {
        int ty = y + j;
        if (ty < 0 || ty >= static_cast<int>(kHudTexH)) continue;
        auto* rowp = static_cast<uint8_t*>(surf->pixels) + j * surf->pitch;
        for (int i = 0; i < surf->w; ++i) {
            int tx = x + i;
            if (tx < 0 || tx >= static_cast<int>(kHudTexW)) continue;
            uint32_t p = 0;
            std::memcpy(&p, rowp + i * bpp, bpp < 4 ? bpp : 4);
            uint8_t r, g, b, a;
            SDL_GetRGBA(p, surf->format, &r, &g, &b, &a);
            if (a == 0) continue;
            uint32_t& dst = hud_pixels_[ty * kHudTexW + tx];
            uint8_t dr = dst & 0xFF, dg = (dst >> 8) & 0xFF,
                    db = (dst >> 16) & 0xFF, da = (dst >> 24) & 0xFF;
            float af = a / 255.0f, ia = 1.0f - af;
            uint8_t nr = static_cast<uint8_t>(r * af + dr * ia);
            uint8_t ng = static_cast<uint8_t>(g * af + dg * ia);
            uint8_t nb = static_cast<uint8_t>(b * af + db * ia);
            uint8_t na = static_cast<uint8_t>(a + da * ia);
            dst = nr | (ng << 8) | (nb << 16) | (static_cast<uint32_t>(na) << 24);
        }
    }
    SDL_UnlockSurface(surf);
    SDL_FreeSurface(surf);
}

void GlesVideoRenderer::rasterize_hud() {
    const uint32_t bg = static_cast<uint32_t>(140) << 24;
    std::fill(hud_pixels_.begin(), hud_pixels_.end(), bg);
    if (hud_font_) {
        int y = 8;
        int skip = TTF_FontLineSkip(hud_font_);
        size_t start = 0;
        while (start <= hud_text_cache_.size()) {
            size_t nl = hud_text_cache_.find('\n', start);
            std::string line = hud_text_cache_.substr(
                start, nl == std::string::npos ? std::string::npos : nl - start);
            blit_text(line.c_str(), 12, y);
            y += skip;
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
    }
    hud_dirty_ = true;
}

void GlesVideoRenderer::update_hud(const Switch2Frame* frame) {
    uint64_t now = armGetSystemTick();
    uint64_t freq = armGetSystemTickFreq();
    if (fps_tick_ == 0) fps_tick_ = now;
    if (frame != fps_last_frame_) {
        ++fps_frames_;
        fps_last_frame_ = frame;
    }
    uint64_t dt = now - fps_tick_;
    if (dt >= freq / 2) {
        fps_ = static_cast<float>(fps_frames_) * static_cast<float>(freq) /
               static_cast<float>(dt);
        fps_frames_ = 0;
        fps_tick_ = now;
    }
    char size[48];
    if (easu_prog_ && upscale_ > frame->height && fb_height_ > frame->height)
        std::snprintf(size, sizeof(size), "%dx%d > %dx%d", frame->width,
                      frame->height, fb_width_, fb_height_);
    else
        std::snprintf(size, sizeof(size), "%dx%d", frame->width, frame->height);
    char buf[160];
    if (net_valid_.load(std::memory_order_relaxed)) {
        std::snprintf(buf, sizeof(buf),
                      "%s\n%.0f fps  %.1f Mbps\nloss %.1f%%  buf %dms",
                      size, fps_,
                      net_mbps_.load(std::memory_order_relaxed),
                      net_loss_.load(std::memory_order_relaxed),
                      net_buffer_ms_.load(std::memory_order_relaxed));
    } else {
        std::snprintf(buf, sizeof(buf), "%s\n%.0f fps", size, fps_);
    }
    std::string text;
    if (notice_on_.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(notice_mutex_);
        text = notice_;
        if (hud_enabled_) text += std::string("\n") + buf;
    } else {
        text = buf;
    }
    if (hud_text_cache_ == text) return;
    hud_text_cache_ = text;
    rasterize_hud();
}

bool GlesVideoRenderer::render(const Switch2Frame* frame) {
    if (!initialized_ || !frame) return false;
    // 1088 lines are 1080 with their padding.
    video_lines_ = frame->height > 1088 ? frame->height : 0;
    const bool sized = update_output_size();
    if (!sized) {
        // Black for a frame or two, while the surface takes its new size.
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        present();
        return true;
    }
    if (!ensure_textures(frame->width, frame->height)) return false;

    if (!logged_surface_) {
        logged_surface_ = true;
        logf("gles: streaming NV12 %dx%d cs=%d full=%d", frame->width,
             frame->height, frame->colorspace, (int)frame->color_full);
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, y_tex_);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->y_pitch);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame->width, frame->height, GL_RED,
                    GL_UNSIGNED_BYTE, frame->y.data());

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, uv_tex_);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->uv_pitch / 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (frame->width + 1) / 2,
                    (frame->height + 1) / 2, GL_RG, GL_UNSIGNED_BYTE,
                    frame->uv.data());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glViewport(0, 0, fb_width_, fb_height_);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    const float y_px = 1.0f / static_cast<float>(frame->height);
    const float x_px = 1.0f / static_cast<float>(frame->width);
    if (easu_prog_ && upscale_ > frame->height && fb_height_ > frame->height) {
        // Upscaled, and sharpened after it by RCAS: each step down from High
        // halves it.
        static constexpr float kRcasSharp[4] = {0.0f, 0.25f, 0.5f, 1.0f};
        const bool sharpen =
            sharpness_ > 0 && ensure_target(fb_width_, fb_height_);
        if (sharpen) glBindFramebuffer(GL_FRAMEBUFFER, target_fbo_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, y_tex_);
        glUseProgram(easu_prog_);
        set_colors(frame, loc_easu_yuvmat_, loc_easu_offset_);
        glUniform1f(loc_easu_detail_, textures_ ? 0.3f : 0.0f);
        draw_quad(vbo_);
        if (sharpen) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glBindTexture(GL_TEXTURE_2D, target_tex_);
            glUseProgram(rcas_prog_);
            glUniform1f(loc_rcas_sharp_, kRcasSharp[sharpness_]);
            draw_quad(vbo_);
        }
    } else {
        glUseProgram(video_prog_);
        set_colors(frame, loc_yuvmat_, loc_offset_);
        static constexpr float kSharpStrength[4] = {0.0f, 0.60f, 1.20f, 2.0f};
        static constexpr float kSharpOvershoot[4] = {0.0f, 0.02f, 0.035f, 0.05f};
        glUniform4f(loc_sharp_, kSharpStrength[sharpness_],
                    kSharpOvershoot[sharpness_], x_px, y_px);
        draw_quad(vbo_);
    }

    if (hud_enabled_ || notice_on_.load(std::memory_order_relaxed)) {
        update_hud(frame);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hud_tex_);
        if (hud_dirty_) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kHudTexW, kHudTexH, GL_RGBA,
                            GL_UNSIGNED_BYTE, hud_pixels_.data());
            hud_dirty_ = false;
        }
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                            GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(hud_prog_);
        draw_quad(hud_vbo_);
        glDisable(GL_BLEND);
    }
    draw_pointer();

    present();
    return true;
}

}  // namespace gnx::stream

#endif  // __SWITCH2__
