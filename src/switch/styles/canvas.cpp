// SPDX-License-Identifier: GPL-2.0-or-later

// ui_views.h's drawing, on the SDL renderer. Shapes are triangles with a soft edge of their own (the renderer has no
// antialiasing), gathered and sent when the picture they use changes.

#include <SDL2/SDL_image.h>
#include <dirent.h>
#include <sys/stat.h>

#include <array>
#include <unordered_map>

#include "../gfx.hpp"
#include "font_pixel.h"
#include "images.h"
#include "library.h"
#include "ui_views.h"

namespace SwitchFrontend::Ui {

namespace {

constexpr float kScale = 1.5f;      // (the panel's pixels to the screen's)
constexpr float kPx = 1.0f / kScale; // (a pixel of the screen, in the panel's)
constexpr float kPi = 3.14159265f;

gnx::gfx::Gfx* g_gfx = nullptr;
SDL_Renderer* g_renderer = nullptr;

// ---- what is waiting to be drawn
std::vector<SDL_Vertex> g_batch;
SDL_Texture* g_batch_texture = nullptr;

void Flush() {
    if (!g_batch.empty() && g_renderer) {
        SDL_RenderGeometry(g_renderer, g_batch_texture, g_batch.data(), static_cast<int>(g_batch.size()), nullptr, 0);
    }
    g_batch.clear();
}

void Use(SDL_Texture* texture) {
    if (texture != g_batch_texture || g_batch.size() > 12000) {
        Flush();
        g_batch_texture = texture;
    }
}

SDL_Color Sdl(u32 c) {
    return {static_cast<Uint8>(c), static_cast<Uint8>(c >> 8), static_cast<Uint8>(c >> 16), static_cast<Uint8>(c >> 24)};
}

void Put(float x, float y, u32 color, float u = 0.0f, float v = 0.0f) {
    g_batch.push_back({{x * kScale, y * kScale}, Sdl(color), {u, v}});
}

/// How many straight pieces a quarter of a circle needs to look round: none strays from it by a fifth of a pixel.
int ArcPieces(float r) {
    const float px = std::max(1.0f, r * kScale);
    return std::clamp(static_cast<int>(std::ceil(kPi / 4 / std::acos(1.0f - 0.2f / px))), 2, 16);
}

u32 Clear(u32 color) {
    return color & 0x00FFFFFFu;
}

// ---- textures of the pictures that have pixels of their own
struct Kept {
    SDL_Texture* texture{};
    unsigned used{};
};
std::unordered_map<u64, Kept> g_textures;
u64 g_next_id = 1;
unsigned g_frame = 0;

// (a picture in big pixels: drawn small into a texture of its own; by the texture's serial, or the picture's id)
std::unordered_map<std::string, Kept> g_pixelated;

// ---- text in the pixel font, a texture pixel a dot
std::unordered_map<std::string, Kept> g_dots;

void Forget(std::unordered_map<std::string, Kept>& kept, unsigned age) {
    for (auto it = kept.begin(); it != kept.end();) {
        if (g_frame - it->second.used > age) {
            SDL_DestroyTexture(it->second.texture);
            it = kept.erase(it);
        } else {
            ++it;
        }
    }
}

// ---- glass: the screen as drawn so far, and two small pictures its blur goes between
constexpr int kSmallW = 240, kSmallH = 135;
SDL_Texture* g_scene = nullptr;
SDL_Texture* g_half = nullptr;
std::array<SDL_Texture*, 2> g_small{};
bool g_glass_fails = false; // (no such textures here: panes are then tinted only)
SDL_Texture* g_outer = nullptr; // (where the stage goes: null for the screen, or a picture of it)
bool g_staged = false;      // (drawing into g_scene)
bool g_blurred = false;     // (this frame's blur made)

SDL_Texture* Target(int w, int h) {
    SDL_Texture* t = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (t) {
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    }
    return t;
}

void BlurScene(float blur) {
    Flush();
    SDL_SetRenderTarget(g_renderer, g_half);
    SDL_RenderCopy(g_renderer, g_scene, nullptr, nullptr);
    SDL_SetRenderTarget(g_renderer, g_small[0]);
    SDL_RenderCopy(g_renderer, g_half, nullptr, nullptr);
    // (each pass: the mean of four copies a little apart, farther each time)
    const int passes = std::clamp(static_cast<int>(std::lround(blur / 7.0f)), 1, 6);
    int from = 0;
    for (int pass = 0; pass < passes; ++pass) {
        SDL_Texture *src = g_small[from], *dst = g_small[1 - from];
        SDL_SetRenderTarget(g_renderer, dst);
        const float d = 0.5f + pass * 0.5f;
        static constexpr float kAt[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int k = 0; k < 4; ++k) {
            SDL_SetTextureBlendMode(src, k == 0 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
            SDL_SetTextureAlphaMod(src, static_cast<Uint8>(255 / (k + 1)));
            const SDL_FRect to = {kAt[k][0] * d, kAt[k][1] * d, static_cast<float>(kSmallW), static_cast<float>(kSmallH)};
            SDL_RenderCopyF(g_renderer, src, nullptr, &to);
        }
        SDL_SetTextureAlphaMod(src, 255);
        SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
        from = 1 - from;
    }
    if (from != 0) {
        std::swap(g_small[0], g_small[1]);
    }
    SDL_SetTextureBlendMode(g_small[0], SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(g_renderer, g_scene);
    g_blurred = true;
}

// ---- shapes

/// A rounded rectangle in rows, so that its colour can change down it; `at` gives a height's colour. With `screen` each corner
/// shows the part of that picture (the whole screen's) it is over.
template <typename At>
void RoundRect(float x, float y, float w, float h, float r, SDL_Texture* screen, std::initializer_list<float> breaks, const At& at) {
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    r = std::clamp(r, 0.0f, std::min(w, h) / 2);
    struct Row {
        float y, inset;
        bool edge; // (a soft row past the top or the bottom: see-through)
    };
    static thread_local std::vector<Row> rows;
    rows.clear();
    const int arc = r < 0.5f ? 0 : ArcPieces(r);
    const float soft = arc ? kPx / 2 : 0.0f; // (a plain rectangle keeps its exact edges)
    for (int k = 0; k <= arc; ++k) {
        const float a = arc ? k * kPi / 2 / arc : 0.0f;
        rows.push_back({y + r * (1 - std::cos(a)) + (k == 0 ? soft : 0.0f), r * (1 - std::sin(a)), false});
    }
    for (const float b : breaks) {
        if (b > y + r && b < y + h - r) {
            rows.push_back({b, 0.0f, false});
        }
    }
    for (int k = arc; k >= 0; --k) {
        const float a = arc ? k * kPi / 2 / arc : 0.0f;
        rows.push_back({y + h - r * (1 - std::cos(a)) - (k == 0 ? soft : 0.0f), r * (1 - std::sin(a)), false});
    }
    if (arc) {
        rows.insert(rows.begin(), {y - soft, r, true});
        rows.push_back({y + h + soft, r, true});
    }
    Use(screen);
    for (std::size_t k = 0; k + 1 < rows.size(); ++k) {
        const Row &a = rows[k], &b = rows[k + 1];
        if (b.y <= a.y) {
            continue;
        }
        const u32 ca = a.edge ? Clear(at(a.y)) : at(a.y), cb = b.edge ? Clear(at(b.y)) : at(b.y);
        const auto put = [&](float px, float py, u32 color) { Put(px, py, color, px / kPanelW, py / kPanelH); };
        const auto quad = [&](float ax0, float ax1, float bx0, float bx1, u32 a0, u32 a1, u32 b0, u32 b1) {
            put(ax0, a.y, a0), put(ax1, a.y, a1), put(bx1, b.y, b1);
            put(ax0, a.y, a0), put(bx1, b.y, b1), put(bx0, b.y, b0);
        };
        const float al = x + a.inset + soft, ar = x + w - a.inset - soft, bl = x + b.inset + soft, br = x + w - b.inset - soft;
        quad(al, ar, bl, br, ca, ca, cb, cb);
        if (arc) {
            quad(al - 2 * soft, al, bl - 2 * soft, bl, Clear(ca), ca, Clear(cb), cb);
            quad(ar, ar + 2 * soft, br, br + 2 * soft, ca, Clear(ca), cb, Clear(cb));
        }
    }
}

/// The outline of a rounded rectangle, `width` inwards.
template <typename At>
void RoundOutline(float x, float y, float w, float h, float r, float width, const At& at) {
    r = std::clamp(r, 0.0f, std::min(w, h) / 2);
    const int arc = ArcPieces(r);
    static thread_local std::vector<std::array<float, 4>> ring; // (a place on the edge, and the way out of it)
    ring.clear();
    const float cxs[4] = {x + w - r, x + r, x + r, x + w - r}, cys[4] = {y + r, y + r, y + h - r, y + h - r};
    for (int corner = 0; corner < 4; ++corner) {
        for (int k = 0; k <= arc; ++k) {
            const float a = (corner + static_cast<float>(k) / arc) * kPi / 2;
            const float ox = std::cos(a), oy = -std::sin(a);
            ring.push_back({cxs[corner] + r * ox, cys[corner] + r * oy, ox, oy});
        }
    }
    Use(nullptr);
    for (std::size_t k = 0; k < ring.size(); ++k) {
        const auto &a = ring[k], &b = ring[(k + 1) % ring.size()];
        const u32 ca = at(a[1]), cb = at(b[1]);
        const float steps[4] = {kPx / 2, -kPx / 2, -width + kPx / 2, -width - kPx / 2};
        for (int s = 0; s < 3; ++s) {
            const float p = steps[s], q = steps[s + 1];
            const u32 a0 = s == 0 ? Clear(ca) : ca, a1 = s == 2 ? Clear(ca) : ca, b0 = s == 0 ? Clear(cb) : cb, b1 = s == 2 ? Clear(cb) : cb;
            Put(a[0] + a[2] * p, a[1] + a[3] * p, a0), Put(b[0] + b[2] * p, b[1] + b[3] * p, b0), Put(b[0] + b[2] * q, b[1] + b[3] * q, b1);
            Put(a[0] + a[2] * p, a[1] + a[3] * p, a0), Put(b[0] + b[2] * q, b[1] + b[3] * q, b1), Put(a[0] + a[2] * q, a[1] + a[3] * q, a1);
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------- the stage

void BeginStage(gnx::gfx::Gfx& gfx, bool glass) {
    g_gfx = &gfx;
    g_renderer = gfx.renderer();
    ++g_frame;
    g_staged = g_blurred = false;
    g_outer = SDL_GetRenderTarget(g_renderer);
    SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND); // (plain triangles take the renderer's)
    if (g_frame % 300 == 0) {
        for (auto it = g_textures.begin(); it != g_textures.end();) {
            if (g_frame - it->second.used > 600) {
                SDL_DestroyTexture(it->second.texture);
                it = g_textures.erase(it);
            } else {
                ++it;
            }
        }
        Forget(g_pixelated, 600);
        Forget(g_dots, 600);
    }
    if (!glass || g_glass_fails) {
        return;
    }
    if (!g_scene) {
        g_scene = Target(gnx::gfx::kWidth, gnx::gfx::kHeight);
        g_half = Target(kSmallW * 3, kSmallH * 3);
        g_small = {Target(kSmallW, kSmallH), Target(kSmallW, kSmallH)};
        g_glass_fails = !g_scene || !g_half || !g_small[0] || !g_small[1];
    }
    if (g_glass_fails || SDL_SetRenderTarget(g_renderer, g_scene) != 0) {
        g_glass_fails = true;
        SDL_SetRenderTarget(g_renderer, g_outer);
        return;
    }
    g_staged = true;
    SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
    SDL_RenderClear(g_renderer);
}

void EndStage() {
    Flush();
    g_batch_texture = nullptr;
    if (g_staged) {
        SDL_SetRenderTarget(g_renderer, g_outer);
        SDL_RenderCopy(g_renderer, g_scene, nullptr, nullptr);
        g_staged = false;
    }
}

void DropStageTextures() {
    g_batch.clear();
    g_batch_texture = nullptr;
    for (auto& [id, kept] : g_textures) {
        SDL_DestroyTexture(kept.texture);
    }
    g_textures.clear();
    for (auto* kept : {&g_pixelated, &g_dots}) {
        for (auto& [key, one] : *kept) {
            SDL_DestroyTexture(one.texture);
        }
        kept->clear();
    }
    for (SDL_Texture** t : {&g_scene, &g_half, &g_small[0], &g_small[1]}) {
        if (*t) {
            SDL_DestroyTexture(*t);
        }
        *t = nullptr;
    }
    g_glass_fails = false;
}

SDL_Texture* TextureOf(const Image& img, bool may_pixelate) {
    if (img.Empty() || !g_renderer) {
        return nullptr;
    }
    SDL_Texture* texture = img.texture;
    if (!texture) {
        if (img.gpu_id == 0) {
            img.gpu_id = g_next_id++;
        }
        Kept& kept = g_textures[img.gpu_id];
        if (!kept.texture) {
            kept.texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, img.w, img.h);
            if (kept.texture) {
                SDL_UpdateTexture(kept.texture, nullptr, img.px.data(), img.w * 4);
                SDL_SetTextureBlendMode(kept.texture, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(kept.texture, SDL_ScaleModeLinear);
            }
        }
        kept.used = g_frame;
        texture = kept.texture;
    }
    if (!may_pixelate || g_pixelate <= 1 || !texture) {
        return texture;
    }
    // (its squares as large as the style asks on a picture 256 across, whatever this one's size)
    const std::string key = (img.texture ? "t" + std::to_string(img.serial) : "i" + std::to_string(img.gpu_id)) + "/" + std::to_string(g_pixelate);
    Kept& kept = g_pixelated[key];
    if (!kept.texture) {
        const int w = std::max(8, 256 / g_pixelate), h = std::max(8, w * img.h / img.w);
        // (halved until it is small enough: one step would take one texel in many)
        Flush();
        SDL_Texture* was = SDL_GetRenderTarget(g_renderer);
        SDL_Texture *from = texture, *made = nullptr;
        int tw = img.w, th = img.h;
        do {
            tw = std::max(w, tw / 2), th = std::max(h, th / 2);
            SDL_Texture* next = Target(tw, th);
            if (!next || SDL_SetRenderTarget(g_renderer, next) != 0) {
                break;
            }
            SDL_RenderCopy(g_renderer, from, nullptr, nullptr);
            if (made) {
                SDL_DestroyTexture(made);
            }
            from = made = next;
        } while (tw > w || th > h);
        SDL_SetRenderTarget(g_renderer, was);
        if (!made) {
            g_pixelated.erase(key);
            return texture;
        }
        SDL_SetTextureScaleMode(made, SDL_ScaleModeNearest);
        SDL_SetTextureBlendMode(made, SDL_BLENDMODE_BLEND);
        kept.texture = made;
    }
    kept.used = g_frame;
    return kept.texture;
}

void Emit(SDL_Texture* texture, const std::vector<Corner>& triangles) {
    Use(texture);
    for (const Corner& c : triangles) {
        Put(c.x, c.y, c.color, c.u, c.v);
    }
}

// ---------------------------------------------------------------------------------------------- the engine's sink

GpuSink* GpuFor(const Canvas&) {
    static GpuSink sink;
    return &sink;
}

void GpuSink::Picture(const Image& img, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, float alpha) {
    SDL_Texture* texture = TextureOf(img);
    if (!texture || u1 <= u0 || v1 <= v0) {
        return;
    }
    const u32 color = MakeColor(255, 255, 255, static_cast<u8>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
    Use(texture);
    // (repeated past its edges, a copy at a time)
    const float sx = (x1 - x0) / (u1 - u0), sy = (y1 - y0) / (v1 - v0);
    for (float v = std::floor(v0 + 0.0001f); v < v1 - 0.0001f; v += 1.0f) {
        for (float u = std::floor(u0 + 0.0001f); u < u1 - 0.0001f; u += 1.0f) {
            const float a0 = std::max(u, u0), a1 = std::min(u + 1, u1), b0 = std::max(v, v0), b1 = std::min(v + 1, v1);
            const float px0 = x0 + (a0 - u0) * sx, px1 = x0 + (a1 - u0) * sx, py0 = y0 + (b0 - v0) * sy, py1 = y0 + (b1 - v0) * sy;
            Put(px0, py0, color, a0 - u, b0 - v), Put(px1, py0, color, a1 - u, b0 - v), Put(px1, py1, color, a1 - u, b1 - v);
            Put(px0, py0, color, a0 - u, b0 - v), Put(px1, py1, color, a1 - u, b1 - v), Put(px0, py1, color, a0 - u, b1 - v);
        }
    }
}

void GpuSink::Triangles(const float* xy, const u32* colors, int count) {
    Use(nullptr);
    for (int k = 0; k < count - count % 3; ++k) {
        Put(xy[2 * k], xy[2 * k + 1], colors[k]);
    }
}

// ---------------------------------------------------------------------------------------------- shapes

void Canvas::FillRect(int x, int y, int w, int h, u32 color) {
    FillGradientV(*this, x, y, w, h, color, color);
}

void Canvas::FillRoundRect(int x, int y, int w, int h, int r, u32 color) {
    FillRoundRectShaded(*this, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h),
                        static_cast<float>(r), color, color);
}

void FillGradientV(Canvas& c, int x, int y, int w, int h, u32 top, u32 bottom) {
    if (w <= 0 || h <= 0) {
        return;
    }
    const float x0 = static_cast<float>(x), y0 = static_cast<float>(y), x1 = x0 + w, y1 = y0 + h;
    const float xy[12] = {x0, y0, x1, y0, x1, y1, x0, y0, x1, y1, x0, y1};
    const u32 colors[6] = {top, top, bottom, top, bottom, bottom};
    GpuFor(c)->Triangles(xy, colors, 6);
}

void FillRoundRectShaded(Canvas&, float x, float y, float w, float h, float r, u32 top, u32 bottom) {
    RoundRect(x, y, w, h, r, nullptr, {}, [&](float py) { return top == bottom ? top : MixColor(top, bottom, (py - y) / h); });
}

void FillDisc(Canvas&, float cx, float cy, float r, u32 color, float r_inner) {
    if (r <= 0.0f) {
        return;
    }
    const int sides = 4 * ArcPieces(r);
    const float out = r + kPx / 2, in = std::max(0.0f, r - kPx / 2);
    const bool ring = r_inner > 0.0f;
    const float hole_out = r_inner + kPx / 2, hole_in = std::max(0.0f, r_inner - kPx / 2);
    Use(nullptr);
    for (int k = 0; k < sides; ++k) {
        const float a0 = 2 * kPi * k / sides, a1 = 2 * kPi * (k + 1) / sides;
        const float x0 = std::cos(a0), y0 = std::sin(a0), x1 = std::cos(a1), y1 = std::sin(a1);
        const auto band = [&](float from, float to, u32 c_from, u32 c_to) {
            Put(cx + x0 * from, cy + y0 * from, c_from), Put(cx + x0 * to, cy + y0 * to, c_to), Put(cx + x1 * to, cy + y1 * to, c_to);
            Put(cx + x0 * from, cy + y0 * from, c_from), Put(cx + x1 * to, cy + y1 * to, c_to), Put(cx + x1 * from, cy + y1 * from, c_from);
        };
        if (ring) {
            band(hole_in, hole_out, Clear(color), color);
            band(hole_out, std::max(hole_out, in), color, color);
        } else {
            Put(cx, cy, color), Put(cx + x0 * in, cy + y0 * in, color), Put(cx + x1 * in, cy + y1 * in, color);
        }
        band(in, out, color, Clear(color));
    }
}

void StrokeLine(Canvas&, float ax, float ay, float bx, float by, float width, u32 color) {
    const float half = width / 2, angle = std::atan2(by - ay, bx - ax);
    const int cap = std::max(3, 2 * ArcPieces(half));
    static thread_local std::vector<std::array<float, 4>> ring;
    ring.clear();
    for (int end = 0; end < 2; ++end) {
        const float ex = end ? ax : bx, ey = end ? ay : by, from = angle + (end ? kPi / 2 : -kPi / 2);
        for (int k = 0; k <= cap; ++k) {
            const float a = from + kPi * k / cap;
            ring.push_back({ex, ey, std::cos(a), std::sin(a)});
        }
    }
    const float mx = (ax + bx) / 2, my = (ay + by) / 2, in = std::max(0.0f, half - kPx / 2), out = half + kPx / 2;
    Use(nullptr);
    for (std::size_t k = 0; k < ring.size(); ++k) {
        const auto &a = ring[k], &b = ring[(k + 1) % ring.size()];
        const float ix0 = a[0] + a[2] * in, iy0 = a[1] + a[3] * in, ix1 = b[0] + b[2] * in, iy1 = b[1] + b[3] * in;
        const float ox0 = a[0] + a[2] * out, oy0 = a[1] + a[3] * out, ox1 = b[0] + b[2] * out, oy1 = b[1] + b[3] * out;
        Put(mx, my, color), Put(ix0, iy0, color), Put(ix1, iy1, color);
        Put(ix0, iy0, color), Put(ox0, oy0, Clear(color)), Put(ox1, oy1, Clear(color));
        Put(ix0, iy0, color), Put(ox1, oy1, Clear(color)), Put(ix1, iy1, color);
    }
}

void FillGlass(Canvas& c, float x, float y, float w, float h, float r, u32 top, u32 bottom, const GlassLook& look) {
    if (w < 1.0f || h < 1.0f) {
        return;
    }
    r = std::clamp(r, 0.0f, std::min(w, h) / 2);
    if (g_staged && !g_blurred) {
        BlurScene(look.blur);
    }
    if (g_staged) {
        RoundRect(x, y, w, h, r, g_small[0], {}, [](float) { return 0xFFFFFFFFu; });
    }
    FillRoundRectShaded(c, x, y, w, h, r, top, bottom);
    const float lit = h / 2.2f; // (a light from its top, gone before its middle)
    if (look.shine > 0.0f) {
        const float most = std::clamp(look.shine, 0.0f, 1.0f) * 0.18f * 255.0f;
        RoundRect(x, y, w, h, r, nullptr, {y + lit},
                  [&](float py) { return MakeColor(255, 255, 255, static_cast<u8>(most * std::clamp(1.0f - (py - y) / lit, 0.0f, 1.0f))); });
    }
    if (look.edge_width > 0.0f && (look.edge >> 24) != 0) {
        const float ea = static_cast<float>(look.edge >> 24);
        RoundOutline(x, y, w, h, r, look.edge_width, [&](float py) {
            return WithAlpha(look.edge, static_cast<u8>(ea * (1.0f - 0.55f * std::clamp((py - y) / h, 0.0f, 1.0f))));
        });
    }
}

// ---------------------------------------------------------------------------------------------- text

namespace {

int Px(int size) {
    return std::max(6, static_cast<int>(std::lround(size * kScale)));
}

/// How wide a dot of the pixel font is, for text of this size.
int DotsScale(int size) {
    return std::max(1, (size + 4) / 9);
}

/// The text as the pixel font has it: Latin letters without their accents, the rest a box (trademark signs, nothing).
std::string Dotted(std::string_view text) {
    static constexpr const char* kLatin = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"; // (U+00C0 to U+00FF)
    std::string out;
    for (std::size_t k = 0; k < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[k]);
        const int n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        u32 cp = c < 0x80 ? c : c & (0xFF >> (n + 1));
        for (int j = 1; j < n && k + j < text.size(); ++j) {
            cp = (cp << 6) | (static_cast<unsigned char>(text[k + j]) & 0x3F);
        }
        k += static_cast<std::size_t>(n);
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp >= 0xC0 && cp <= 0xFF) {
            out += kLatin[cp - 0xC0];
        } else if (cp == 0x2018 || cp == 0x2019) {
            out += '\'';
        } else if (cp == 0x201C || cp == 0x201D) {
            out += '"';
        } else if (cp == 0x2013 || cp == 0x2014 || cp == 0xB7) {
            out += '-';
        } else if (cp == 0x2026) {
            out += "...";
        } else if (cp != 0xAE && cp != 0x2122 && cp != 0xA9) {
            out += '\x7F';
        }
    }
    return out;
}

const Kept* Dots(const std::string& text) {
    Kept& kept = g_dots[text];
    if (!kept.texture) {
        const int w = static_cast<int>(text.size()) * (PixelFont::kFontW + 1), h = PixelFont::kFontH;
        std::vector<u32> px(static_cast<std::size_t>(w) * h, 0x00FFFFFFu);
        for (std::size_t k = 0; k < text.size(); ++k) {
            const int at = text[k] >= 32 && text[k] < 127 ? text[k] - 32 : PixelFont::kFontCount - 1;
            for (int row = 0; row < h; ++row) {
                for (int col = 0; col < PixelFont::kFontW; ++col) {
                    if (PixelFont::kFontRows[at][row] & (0x10 >> col)) {
                        px[static_cast<std::size_t>(row) * w + k * (PixelFont::kFontW + 1) + col] = 0xFFFFFFFFu;
                    }
                }
            }
        }
        kept.texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (kept.texture) {
            SDL_UpdateTexture(kept.texture, nullptr, px.data(), w * 4);
            SDL_SetTextureBlendMode(kept.texture, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(kept.texture, SDL_ScaleModeNearest);
        }
    }
    kept.used = g_frame;
    return &kept;
}

void PutPicture(SDL_Texture* texture, float x, float y, float w, float h, u32 color) {
    Use(texture);
    Put(x, y, color, 0, 0), Put(x + w, y, color, 1, 0), Put(x + w, y + h, color, 1, 1);
    Put(x, y, color, 0, 0), Put(x + w, y + h, color, 1, 1), Put(x, y + h, color, 0, 1);
}

} // namespace

int Font::Measure(std::string_view text, int size) {
    if (text.empty() || !g_gfx) {
        return 0;
    }
    if (pixel > 0) {
        return static_cast<int>(Dotted(text).size()) * (PixelFont::kFontW + 1) * DotsScale(size);
    }
    return static_cast<int>(std::ceil(g_gfx->sized_text_width(std::string{text}, Px(size), bold) / kScale));
}

int Font::Draw(Canvas&, int x, int baseline, std::string_view text, int size, u32 color) {
    if (text.empty() || !g_gfx || (color >> 24) == 0) {
        return 0;
    }
    const std::string said{text};
    SDL_Texture* texture = nullptr;
    float w = 0, h = 0, top = 0;
    if (pixel > 0) {
        const std::string dotted = Dotted(text);
        if (dotted.empty()) {
            return 0;
        }
        const float dot = static_cast<float>(DotsScale(size));
        texture = Dots(dotted)->texture;
        w = dotted.size() * (PixelFont::kFontW + 1) * dot, h = PixelFont::kFontH * dot, top = baseline - 7 * dot;
    } else {
        int tw = 0, th = 0, ascent = 0;
        texture = g_gfx->sized_text(said, Px(size), bold, &tw, &th, &ascent);
        // (on whole pixels of the screen, to stay sharp)
        w = tw / kScale, h = th / kScale, top = (std::round(baseline * kScale) - ascent) / kScale;
    }
    if (!texture) {
        return 0;
    }
    const float left = std::round(x * kScale) / kScale;
    if (shadow != 0) {
        const float d = size >= 22 ? 2.0f : 1.0f * kScale * kPx;
        PutPicture(texture, left + d, top + d, w, h, WithAlpha(shadow, static_cast<u8>((shadow >> 24) * (color >> 24) / 255)));
    }
    PutPicture(texture, left, top, w, h, color);
    return static_cast<int>(std::ceil(w));
}

std::string Font::Truncate(std::string_view text, int size, int maxw) {
    if (Measure(text, size) <= maxw) {
        return std::string{text};
    }
    // (the longest start that fits with the dots after it, never ending inside a character)
    std::vector<std::size_t> ends;
    for (std::size_t k = 1; k < text.size(); ++k) {
        if ((static_cast<unsigned char>(text[k]) & 0xC0) != 0x80) {
            ends.push_back(k);
        }
    }
    std::size_t lo = 0, hi = ends.size();
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (Measure(std::string{text.substr(0, ends[mid])} + "…", size) <= maxw) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    std::string out{text.substr(0, lo ? ends[lo - 1] : 0)};
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out + "…";
}

} // namespace SwitchFrontend::Ui

// ---------------------------------------------------------------------------------------------- pictures and folders

namespace Images {

using SwitchFrontend::Ui::Image;
using SwitchFrontend::Ui::u32;

namespace {

bool FromSurface(SDL_Surface* loaded, Image& out, int max_side) {
    if (!loaded) {
        return false;
    }
    SDL_Surface* surface = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
    if (surface && max_side > 0 && std::max(surface->w, surface->h) > max_side) {
        const float k = static_cast<float>(max_side) / std::max(surface->w, surface->h);
        SDL_Surface* small = SDL_CreateRGBSurfaceWithFormat(0, std::max(1, static_cast<int>(surface->w * k)),
                                                            std::max(1, static_cast<int>(surface->h * k)), 32, SDL_PIXELFORMAT_ABGR8888);
        if (small) {
            SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
            SDL_SoftStretchLinear(surface, nullptr, small, nullptr);
        }
        SDL_FreeSurface(surface);
        surface = small;
    }
    if (!surface) {
        return false;
    }
    out.w = surface->w, out.h = surface->h;
    out.gpu_id = 0;
    out.px.resize(static_cast<std::size_t>(out.w) * out.h);
    for (int y = 0; y < out.h; ++y) {
        std::memcpy(out.px.data() + static_cast<std::size_t>(y) * out.w, static_cast<const char*>(surface->pixels) + y * surface->pitch,
                    static_cast<std::size_t>(out.w) * 4);
    }
    SDL_FreeSurface(surface);
    return true;
}

} // namespace

bool LoadPicture(const std::string& path, Image& out, int max_side) {
    SDL_Surface* loaded = IMG_Load(path.c_str());
    const bool ok = FromSurface(loaded, out, max_side);
    SDL_FreeSurface(loaded);
    return ok;
}

bool LoadAnimation(const std::string& path, std::vector<Image>& frames, std::vector<int>& delays_ms, int max_side) {
#if SDL_IMAGE_VERSION_ATLEAST(2, 6, 0)
    IMG_Animation* animation = IMG_LoadAnimation(path.c_str());
    if (!animation) {
        return false;
    }
    for (int k = 0; k < animation->count && k < 240; ++k) {
        Image img;
        if (FromSurface(animation->frames[k], img, max_side)) {
            frames.push_back(std::move(img));
            delays_ms.push_back(std::max(20, animation->delays[k]));
        }
    }
    IMG_FreeAnimation(animation);
    return !frames.empty();
#else // (the console's SDL_image is older: the animation's first frame)
    Image img;
    if (!LoadPicture(path, img, max_side)) {
        return false;
    }
    frames.push_back(std::move(img));
    delays_ms.push_back(1000);
    return true;
#endif
}

} // namespace Images

namespace Flow {

namespace {
std::string g_home = ".";
}

void SetCardHome(std::string folder) {
    g_home = std::move(folder);
}

std::string OnCard(const std::string& card_path) {
    static const std::string kOwn = "/nx2-flow";
    if (card_path.compare(0, kOwn.size(), kOwn) == 0 && (card_path.size() == kOwn.size() || card_path[kOwn.size()] == '/')) {
        return g_home + card_path.substr(kOwn.size());
    }
#ifdef __SWITCH__
    return "sdmc:" + card_path;
#else
    return card_path;
#endif
}

bool Exists(const std::string& card_path) {
    struct stat st{};
    return stat(OnCard(card_path).c_str(), &st) == 0;
}

bool IsFolder(const std::string& card_path) {
    struct stat st{};
    return stat(OnCard(card_path).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void MakeFolders(const std::string& card_path) {
    for (std::size_t at = card_path.find('/', 1); ; at = card_path.find('/', at + 1)) {
        mkdir(OnCard(card_path.substr(0, at)).c_str(), 0755);
        if (at == std::string::npos) {
            return;
        }
    }
}

std::vector<std::string> ListFolders(const std::string& card_path, std::vector<std::string>* files) {
    std::vector<std::string> folders;
    if (DIR* dir = opendir(OnCard(card_path).c_str())) {
        while (const dirent* entry = readdir(dir)) {
            const std::string name = entry->d_name;
            if (name.empty() || name[0] == '.') {
                continue;
            }
            if (IsFolder(card_path + "/" + name)) {
                folders.push_back(name);
            } else if (files) {
                files->push_back(name);
            }
        }
        closedir(dir);
    }
    return folders;
}

} // namespace Flow
