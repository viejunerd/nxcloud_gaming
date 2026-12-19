#include "gfx.hpp"

#include "logo_png.h"

#include <SDL2/SDL_image.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <cmath>
#include <cstdio>

namespace gnx::gfx {

namespace {
constexpr int kFontPx[5] = {24, 38, 54, 100, 30};
}

bool Gfx::init() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO |
                 SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return false;
    }
    if (TTF_Init() != 0) return false;
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG | IMG_INIT_WEBP);

    // SDL_Init already brought up the video subsystem; just make the window.
    if (!create_window_renderer()) return false;

#ifdef __SWITCH__
    PlFontData shared_font;
    if (R_SUCCEEDED(plGetSharedFontByType(&shared_font,
                                          PlSharedFontType_Standard))) {
        font_data_ = shared_font.address;
        font_size_ = shared_font.size;
    }
#endif
    for (int i = 0; i < 5; ++i) fonts_[i] = open_font(kFontPx[i]);
    return fonts_[0] != nullptr;
}

TTF_Font* Gfx::open_font(int px) {
#ifdef __SWITCH__
    if (!font_data_) return nullptr;
    return TTF_OpenFontRW(
        SDL_RWFromConstMem(font_data_, static_cast<int>(font_size_)), 1, px);
#else
    return TTF_OpenFont("/System/Library/Fonts/Helvetica.ttc", px);
#endif
}

TTF_Font* Gfx::sized_font(int px, bool bold) {
    TTF_Font*& handle = sized_fonts_[px * 2 + (bold ? 1 : 0)];
    if (!handle) {
        handle = open_font(px);
        if (handle && bold) TTF_SetFontStyle(handle, TTF_STYLE_BOLD);
    }
    return handle;
}

void Gfx::shutdown() {
    drop_logo();
    for (auto& [key, cached] : text_cache_)
        SDL_DestroyTexture(cached.texture);
    text_cache_.clear();
    for (TTF_Font*& handle : fonts_)
        if (handle) TTF_CloseFont(handle), handle = nullptr;
    for (auto& [key, handle] : sized_fonts_)
        if (handle) TTF_CloseFont(handle);
    sized_fonts_.clear();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
}

bool Gfx::create_window_renderer() {
#ifdef __SWITCH2__
    Uint32 win_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;
    if (!window_) {
        window_ = SDL_CreateWindow("NXCloud Gaming", SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, kWidth, kHeight,
                                   win_flags);
    }
#else
    window_ = SDL_CreateWindow("NXCloud Gaming", SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED, kWidth, kHeight,
                               SDL_WINDOW_SHOWN);
#endif
    if (!window_) return false;
    renderer_ = SDL_CreateRenderer(
        window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) return false;
    SDL_RenderSetLogicalSize(renderer_, kWidth, kHeight);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    return true;
}

bool Gfx::resume() {
#ifdef __SWITCH2__
    // On Switch 2, SDL_Window and OunceVK's EGLDisplay stay alive across the
    // GLES video stream so GSV1/nvservices are never re-delegated (which fails
    // with 0x200f3 on a second open). Only the SDL_Renderer needs recreating,
    // and the surface under it: the video leaves the window at its own size,
    // 720p in handheld, where the menus would show as if zoomed in. EGL reads
    // that size only when it makes a surface, and this has SDL make another.
    if (window_) SDL_SetWindowSize(window_, kWidth, kHeight);
    return create_window_renderer();
#else
    // Re-init the video subsystem we fully quit in suspend() -- only that
    // releases the default nwindow so deko3d could own it, and only bringing it
    // back reconnects SDL as the window's producer.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return false;
    return create_window_renderer();
#endif
}

void Gfx::suspend() {
    drop_logo();
    for (auto& [key, cached] : text_cache_)
        SDL_DestroyTexture(cached.texture);
    text_cache_.clear();
    if (renderer_) SDL_DestroyRenderer(renderer_), renderer_ = nullptr;
#ifndef __SWITCH2__
    if (window_) SDL_DestroyWindow(window_), window_ = nullptr;
    // Destroying the window is not enough: SDL's mesa/EGL backend keeps the
    // default nwindow bound until the whole video subsystem is torn down. Fully
    // quit it so deko3d can become the window's buffer producer. SDL_Init took
    // one ref at startup, so this single Quit actually shuts the subsystem down.
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
#endif
}

TTF_Font* Gfx::font(FontSize size) {
    return fonts_[static_cast<int>(size)];
}

void Gfx::begin_frame() {
    SDL_SetRenderDrawColor(renderer_, kBg.r, kBg.g, kBg.b, 255);
    SDL_RenderClear(renderer_);
}

void Gfx::end_frame() {
    SDL_RenderPresent(renderer_);
    trim_text_cache();
}

void Gfx::fill(const SDL_Rect& rect, Color color) {
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    SDL_RenderFillRect(renderer_, &rect);
}

void Gfx::frame(const SDL_Rect& rect, Color color, int thickness) {
    SDL_SetRenderDrawColor(renderer_, color.r, color.g, color.b, color.a);
    for (int i = 0; i < thickness; ++i) {
        SDL_Rect outline = {rect.x - i, rect.y - i, rect.w + 2 * i,
                            rect.h + 2 * i};
        SDL_RenderDrawRect(renderer_, &outline);
    }
}

SDL_Texture* Gfx::render_text(const std::string& utf8, FontSize size,
                              Color color, int* width, int* height) {
    std::string key = std::to_string(static_cast<int>(size)) + "|" +
                      std::to_string(color.r) + "," +
                      std::to_string(color.g) + "," +
                      std::to_string(color.b) + "|" + utf8;
    auto found = text_cache_.find(key);
    if (found != text_cache_.end()) {
        found->second.last_used = SDL_GetTicks();
        *width = found->second.width;
        *height = found->second.height;
        return found->second.texture;
    }

    SDL_Color sdl_color = {color.r, color.g, color.b, color.a};
    SDL_Surface* surface =
        TTF_RenderUTF8_Blended(font(size), utf8.c_str(), sdl_color);
    if (!surface) return nullptr;
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, surface);
    *width = surface->w;
    *height = surface->h;
    SDL_FreeSurface(surface);
    if (texture)
        text_cache_[key] = {texture, *width, *height, SDL_GetTicks()};
    return texture;
}

SDL_Texture* Gfx::sized_text(const std::string& utf8, int px, bool bold,
                             int* width, int* height, int* ascent) {
    TTF_Font* handle = sized_font(px, bold);
    if (!handle || utf8.empty()) return nullptr;
    *ascent = TTF_FontAscent(handle);
    std::string key = (bold ? "B" : "P") + std::to_string(px) + "|" + utf8;
    auto found = text_cache_.find(key);
    if (found == text_cache_.end()) {
        SDL_Surface* surface = TTF_RenderUTF8_Blended(handle, utf8.c_str(),
                                                      {255, 255, 255, 255});
        if (!surface) return nullptr;
        SDL_Texture* texture =
            SDL_CreateTextureFromSurface(renderer_, surface);
        CachedText cached = {texture, surface->w, surface->h, 0};
        SDL_FreeSurface(surface);
        if (!texture) return nullptr;
        found = text_cache_.emplace(std::move(key), cached).first;
    }
    found->second.last_used = SDL_GetTicks();
    *width = found->second.width;
    *height = found->second.height;
    return found->second.texture;
}

int Gfx::sized_text_width(const std::string& utf8, int px, bool bold) {
    TTF_Font* handle = sized_font(px, bold);
    int width = 0;
    if (handle) TTF_SizeUTF8(handle, utf8.c_str(), &width, nullptr);
    return width;
}

int Gfx::text(const std::string& utf8, int x, int y, FontSize size,
              Color color) {
    if (utf8.empty()) return 0;
    int width = 0, height = 0;
    SDL_Texture* texture = render_text(utf8, size, color, &width, &height);
    if (!texture) return 0;
    SDL_Rect destination = {x, y, width, height};
    SDL_RenderCopy(renderer_, texture, nullptr, &destination);
    return width;
}

int Gfx::text_centered(const std::string& utf8, int cx, int y, FontSize size,
                       Color color) {
    return text(utf8, cx - text_width(utf8, size) / 2, y, size, color);
}

int Gfx::text_width(const std::string& utf8, FontSize size) {
    int width = 0, height = 0;
    TTF_SizeUTF8(font(size), utf8.c_str(), &width, &height);
    return width;
}

SDL_Texture* Gfx::texture_from_memory(const void* data, size_t size) {
    SDL_RWops* rw = SDL_RWFromConstMem(data, size);
    SDL_Surface* surface = IMG_Load_RW(rw, 1);
    if (!surface) return nullptr;
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, surface);
    SDL_FreeSurface(surface);
    return texture;
}

void Gfx::draw_texture(SDL_Texture* texture, const SDL_Rect& destination) {
    SDL_RenderCopy(renderer_, texture, nullptr, &destination);
}

void Gfx::logo(const SDL_Rect& rect, Uint8 alpha) {
    if (!logo_) logo_ = texture_from_memory(kLogoPng, sizeof(kLogoPng));
    if (!logo_) return;
    SDL_SetTextureAlphaMod(logo_, alpha);
    draw_texture(logo_, rect);
}

void Gfx::logo_small(const SDL_Rect& rect) {
    if (!logo_small_)
        logo_small_ = texture_from_memory(kLogoSmallPng, sizeof(kLogoSmallPng));
    if (!logo_small_) return;
    draw_texture(logo_small_, rect);
}

void Gfx::drop_logo() {
    for (SDL_Texture** texture : {&logo_, &logo_small_})
        if (*texture) SDL_DestroyTexture(*texture), *texture = nullptr;
}

void Gfx::spinner(int cx, int y, Uint32 ticks) {
    // 3 pulsing 14x14 squares, 30px apart (redesign card 1c).
    for (int i = 0; i < 3; ++i) {
        float phase = std::sin((ticks / 200.0f) - i * 0.9f);
        Uint8 alpha = static_cast<Uint8>(64 + 191 * (phase > 0 ? phase : 0));
        SDL_Rect dot = {cx - 37 + i * 30, y, 14, 14};
        fill(dot, {kText.r, kText.g, kText.b, alpha});
    }
}

void Gfx::trim_text_cache() {
    if (text_cache_.size() < 512) return;
    Uint32 now = SDL_GetTicks();
    for (auto it = text_cache_.begin(); it != text_cache_.end();) {
        if (now - it->second.last_used > 5000) {
            SDL_DestroyTexture(it->second.texture);
            it = text_cache_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace gnx::gfx
