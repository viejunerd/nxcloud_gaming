#pragma once

// OpenGL ES 3.0 video renderer for Switch 2 (OunceVK via SDL2 GL context).
// Uploads pitch-linear NV12 frames from libounce's hardware VideoDecoder into
// R8/RG8 textures and performs YUV->RGB conversion + upscaling (FSR 1) or luma
// unsharp-masking on the GPU, with the app's own layer over it.

#include <SDL2/SDL.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "../../core/picture_look.hpp"
#include "../layer.hpp"
#include "../play_overlay.hpp"
#include "decoded_frame.hpp"

namespace gnx::stream {

class GlesVideoRenderer {
public:
    using LogFn = std::function<void(const char*)>;

    GlesVideoRenderer() = default;
    ~GlesVideoRenderer();

    GlesVideoRenderer(const GlesVideoRenderer&) = delete;
    GlesVideoRenderer& operator=(const GlesVideoRenderer&) = delete;

    void set_logger(LogFn fn) { log_ = std::move(fn); }

    void set_sharpness(int level) {
        sharpness_ = level < 0 ? 0 : (level > 3 ? 3 : level);
    }

    // Lines to upscale the video to (1080, 1440, 2160; 0 = no upscaling), as
    // far as the screen goes. It can change while streaming. Render thread.
    // `textures`: with the fine detail that upscaling evens out given back.
    void set_upscale(int lines, bool textures) {
        upscale_ = lines;
        textures_ = textures;
    }

    // See Engine::set_pointer.
    void set_pointer(float x, float y) { pointer_x_ = x, pointer_y_ = y; }

    // What goes over the video; null for nothing. It has to outlive this.
    void set_layer(layer::Layer* layer) { layer_ = layer; }
    // Where the video goes; black around it.
    void set_place(const VideoPlace& place) { place_ = place; }
    void set_look(const PictureLook& look) { look_ = look; }

    // The figures for the debug HUD, in a few lines. Render thread.
    std::string stats_text() const;
    float fps() const { return fps_; }

    void set_net_stats(float mbps, float loss_pct, int buffer_ms) {
        net_mbps_.store(mbps, std::memory_order_relaxed);
        net_loss_.store(loss_pct, std::memory_order_relaxed);
        net_buffer_ms_.store(buffer_ms, std::memory_order_relaxed);
        net_valid_.store(true, std::memory_order_relaxed);
    }

    bool init(SDL_Window* window);
    void shutdown();

    bool render(const Switch2Frame* frame);
    bool initialized() const { return initialized_; }

private:
    void logf(const char* fmt, ...);
    void pick_output_size();
    bool update_output_size();
    void present();
    bool ensure_textures(int width, int height);
    bool ensure_target(int width, int height);
    void drop_target();
    void set_colors(const Switch2Frame* frame, int yuvmat, int offset);
    void draw_quad(uint32_t buffer);
    void draw_pointer();
    void count_frame(const Switch2Frame* frame);
    void draw_layer();

    LogFn log_;
    bool initialized_ = false;
    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ctx_ = nullptr;

    // The size asked for the window, and the one its surface has: it takes a
    // frame or two to follow.
    uint32_t want_width_ = 1920;
    uint32_t want_height_ = 1080;
    int fb_width_ = 1920;
    int fb_height_ = 1080;
    int wait_frames_ = 0;
    int screen_height_ = 0;
    uint32_t next_size_check_ = 0;
    bool full_hd_only_ = false;  // a bigger surface could not be had
    int upscale_ = 0;
    bool textures_ = false;
    float pointer_x_ = -1, pointer_y_ = -1;
    int video_lines_ = 0;
    int sized_for_video_ = 0;
    int sized_for_mode_ = -1;
    int sized_for_upscale_ = -1;

    uint32_t video_prog_ = 0;
    uint32_t hud_prog_ = 0;
    uint32_t easu_prog_ = 0;
    uint32_t rcas_prog_ = 0;
    uint32_t vao_ = 0;
    uint32_t vbo_ = 0;
    uint32_t y_tex_ = 0;
    uint32_t uv_tex_ = 0;
    uint32_t hud_tex_ = 0;
    uint32_t target_tex_ = 0;  // the upscaled image, on its way to RCAS
    uint32_t target_fbo_ = 0;
    int target_w_ = 0;
    int target_h_ = 0;

    int loc_yuvmat_ = -1;
    int loc_offset_ = -1;
    int loc_sharp_ = -1;
    int loc_easu_yuvmat_ = -1;
    int loc_easu_offset_ = -1;
    int loc_easu_detail_ = -1;
    int loc_rcas_sharp_ = -1;
    int loc_rcas_origin_ = -1;
    int loc_rcas_size_ = -1;

    int tex_w_ = 0;
    int tex_h_ = 0;
    int sharpness_ = 0;
    bool logged_surface_ = false;

    layer::Layer* layer_ = nullptr;
    VideoPlace place_;
    PictureLook look_;
    int video_w_ = 0, video_h_ = 0;  // as decoded, and as shown
    int shown_w_ = 0, shown_h_ = 0;

    uint64_t fps_tick_ = 0;
    int fps_frames_ = 0;
    const Switch2Frame* fps_last_frame_ = nullptr;
    float fps_ = 0.0f;
    std::atomic<float> net_mbps_{0.0f};
    std::atomic<float> net_loss_{0.0f};
    std::atomic<int> net_buffer_ms_{0};
    std::atomic<bool> net_valid_{false};
};

}  // namespace gnx::stream
