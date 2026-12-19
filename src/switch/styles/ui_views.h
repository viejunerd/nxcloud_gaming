// SPDX-License-Identifier: GPL-2.0-or-later

// What the styles draw with. The declarations are nx2-flow's (menu/source/ui_canvas.h and ui_views.h,
// https://github.com/Olmectron/nx2-flow), so that its style engine (style.cpp) builds here as it is; what is behind them is
// green-nx's own: nx2-flow draws in software or with its own GLES shaders, here everything goes through the SDL renderer the
// rest of the app uses (canvas.cpp, cases.cpp).
//
// Everything is placed on nx2-flow's 1280x720 panel, the size its styles are written for, and drawn at 1920x1080.
#pragma once

#include <SDL2/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace gnx::gfx {
class Gfx;
}

namespace SwitchFrontend::Ui {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr int kPanelW = 1280;
constexpr int kPanelH = 720;

constexpr u32 MakeColor(u8 r, u8 g, u8 b, u8 a = 0xFF) {
    return (u32{a} << 24) | (u32{b} << 16) | (u32{g} << 8) | u32{r};
}

// The palette. Variables, not constants: there is a dark and a light theme (ApplyTheme), in
// the manner of a console's own settings screens - flat surfaces, one cool accent, and a
// bright ring round whatever has the focus.
inline u32 kColBg = 0;        // Page background.
inline u32 kColRail = 0;      // The drawer.
inline u32 kColSurface = 0;   // Cards and rows.
inline u32 kColSurfaceHi = 0; // The same, raised or focused.
inline u32 kColBadge = 0;     // Chips and other small fills.
inline u32 kColAccent = 0;
inline u32 kColAccentDim = 0;
inline u32 kColText = 0;
inline u32 kColTextDim = 0;
inline u32 kColOnAccent = 0;  // Text on an accent fill.
inline u32 kColError = 0;
inline u32 kColHintBar = 0;
inline u32 kColLine = 0;      // Hairlines between rows and sections.
inline u32 kColFocus = 0;     // The focus ring.
inline u32 kColWarnBg = 0;
inline u32 kColWarnText = 0;
inline u32 kColInfoBg = 0;    // A notice that only tells something: blue, not a warning.
inline u32 kColInfoText = 0;
inline u32 kColShelfTop = 0;  // Backdrop of the library, top to horizon...
inline u32 kColShelfHorizon = 0;
inline u32 kColFloorNear = 0; // ...and its floor, horizon to the bottom edge.
inline u32 kColFloorFar = 0;
inline bool g_theme_light = false;

inline void ApplyTheme(bool light) {
    g_theme_light = light;
    if (light) {
        kColBg = MakeColor(0xEB, 0xEB, 0xEB);
        kColRail = MakeColor(0xF4, 0xF4, 0xF4);
        kColSurface = MakeColor(0xFB, 0xFB, 0xFB);
        kColSurfaceHi = MakeColor(0xFF, 0xFF, 0xFF);
        kColBadge = MakeColor(0xD6, 0xD6, 0xD6);
        kColAccent = MakeColor(0x2F, 0x4F, 0xEE);
        kColAccentDim = MakeColor(0xC3, 0xCC, 0xF8);
        kColText = MakeColor(0x2D, 0x2D, 0x2D);
        kColTextDim = MakeColor(0x6C, 0x6C, 0x6C);
        kColOnAccent = MakeColor(0xFF, 0xFF, 0xFF);
        kColError = MakeColor(0xD6, 0x30, 0x30);
        kColHintBar = MakeColor(0xEB, 0xEB, 0xEB);
        kColLine = MakeColor(0xCD, 0xCD, 0xCD);
        kColFocus = MakeColor(0x00, 0xBE, 0xDC);
        kColWarnBg = MakeColor(0xFF, 0xEE, 0xC2);
        kColWarnText = MakeColor(0x7A, 0x52, 0x00);
        kColInfoBg = MakeColor(0xD6, 0xE9, 0xFC);
        kColInfoText = MakeColor(0x0B, 0x48, 0x82);
        kColShelfTop = MakeColor(0xFC, 0xFC, 0xFC);
        kColShelfHorizon = MakeColor(0xDE, 0xDE, 0xDE);
        kColFloorNear = MakeColor(0xCF, 0xCF, 0xCF);
        kColFloorFar = MakeColor(0xF2, 0xF2, 0xF2);
    } else {
        kColBg = MakeColor(0x2D, 0x2D, 0x2D);
        kColRail = MakeColor(0x32, 0x32, 0x32);
        kColSurface = MakeColor(0x39, 0x39, 0x39);
        kColSurfaceHi = MakeColor(0x46, 0x46, 0x46);
        kColBadge = MakeColor(0x58, 0x58, 0x58);
        kColAccent = MakeColor(0x00, 0xE0, 0xC0);
        kColAccentDim = MakeColor(0x0C, 0x5E, 0x54);
        kColText = MakeColor(0xFF, 0xFF, 0xFF);
        kColTextDim = MakeColor(0xA8, 0xA8, 0xA8);
        kColOnAccent = MakeColor(0x1A, 0x1A, 0x1A);
        kColError = MakeColor(0xFF, 0x5C, 0x5C);
        kColHintBar = MakeColor(0x2D, 0x2D, 0x2D);
        kColLine = MakeColor(0x4E, 0x4E, 0x4E);
        kColFocus = MakeColor(0x5C, 0xE6, 0xFF);
        kColWarnBg = MakeColor(0x4A, 0x3C, 0x14);
        kColWarnText = MakeColor(0xFF, 0xD7, 0x6E);
        kColInfoBg = MakeColor(0x16, 0x38, 0x56);
        kColInfoText = MakeColor(0xA6, 0xDA, 0xFF);
        kColShelfTop = MakeColor(0x16, 0x16, 0x16);
        kColShelfHorizon = MakeColor(0x3C, 0x3C, 0x3C);
        kColFloorNear = MakeColor(0x30, 0x30, 0x30);
        kColFloorFar = MakeColor(0x0E, 0x0E, 0x0E);
    }
}

// The dark theme until something says otherwise.
inline const bool g_theme_initialised = (ApplyTheme(false), true);

/// A picture: pixels of its own (MakeColor's layout; a style's files), or a texture someone else owns (a game's art).
struct Image {
    int w{};
    int h{};
    std::vector<u32> px;
    mutable u64 gpu_id{};  // (the texture made of px, 0 none yet)
    SDL_Texture* texture{}; // (not owned)
    u64 serial{};           // (of that texture: never used twice, whatever address it has)
    u32 average{};          // (its colour on the whole, for the sides of its case; 0 not known)

    bool Empty() const {
        return w <= 0 || h <= 0 || (px.empty() && texture == nullptr);
    }
};

/// The screen. Drawing is in the order of the calls, whatever they draw.
class Canvas {
public:
    int Width() const { return kPanelW; }
    int Height() const { return kPanelH; }
    void Blend(int, int, u32, u8) {} // (only the engine's software paths use it, never taken here)
    void FillRect(int x, int y, int w, int h, u32 color);
    void FillRoundRect(int x, int y, int w, int h, int r, u32 color);
};

/// What the style engine draws its backgrounds with.
struct GpuSink {
    /// A picture's part (u, v; past 0..1 it repeats) into a rectangle of the screen, at `alpha`.
    void Picture(const Image& img, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, float alpha);
    /// Triangles of plain colour: `count` corners (x, y each), three a triangle, a colour each (alpha kept).
    void Triangles(const float* xy, const u32* colors, int count);
};
GpuSink* GpuFor(const Canvas&);

/// Between these two, what is drawn goes to the screen; with `glass`, through a picture of it that panes of glass can blur.
void BeginStage(gnx::gfx::Gfx& gfx, bool glass);
void EndStage();
/// Every texture let go: the renderer is about to be destroyed (they are made again when next drawn).
void DropStageTextures();

// The pieces canvas.cpp gives cases.cpp.
struct Corner {
    float x{}, y{};
    u32 color{};
    float u{}, v{};
};
/// Triangles of a picture (its colour multiplied by each corner's), or of plain colour without one.
void Emit(SDL_Texture* texture, const std::vector<Corner>& triangles);
/// The texture of a picture, in big pixels when the style asks (g_pixelate).
SDL_Texture* TextureOf(const Image& img, bool may_pixelate = false);

inline u32 MixColor(u32 a, u32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const auto ch = [&](int shift) {
        const float x = static_cast<float>((a >> shift) & 0xFF);
        const float y = static_cast<float>((b >> shift) & 0xFF);
        return static_cast<u32>(x + (y - x) * t + 0.5f) & 0xFF;
    };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0); // (see-through colours mix their alpha too)
}

inline u32 WithAlpha(u32 color, u8 alpha) {
    return (color & 0x00FFFFFFu) | (static_cast<u32>(alpha) << 24);
}

void FillGradientV(Canvas& c, int x, int y, int w, int h, u32 top, u32 bottom);
/// A disc with a soft edge. `r_inner` > 0 makes it a ring.
void FillDisc(Canvas& c, float cx, float cy, float r, u32 color, float r_inner = 0.0f);
/// A straight stroke with round ends.
void StrokeLine(Canvas& c, float ax, float ay, float bx, float by, float width, u32 color);
/// A rounded rectangle, its colour going from `top` to `bottom`, see-through colours kept.
void FillRoundRectShaded(Canvas& c, float x, float y, float w, float h, float r, u32 top, u32 bottom);

/// Text at any size, through the app's own font; or in the pixel font, as a style may ask.
class Font {
public:
    int pixel = 0;     // (0: the font as it is)
    bool bold = false;
    u32 shadow = 0;    // (a shadow under the text, of this colour; 0 none)

    /// Both give the width.
    int Draw(Canvas& c, int x, int baseline, std::string_view text, int size, u32 color);
    int Measure(std::string_view text, int size);
    std::string Truncate(std::string_view text, int size, int maxw);
};

enum class Icon { Gear, Power, Search, Flip, Shelf, Info, Refresh, Back, Warning, Check, Link, Left, Right, Mail, Play, User, More, Star };

inline void DrawIcon(Canvas& c, Icon icon, float cx, float cy, float size, u32 color) {
    const float r = size / 2;
    const float w = std::max(2.0f, size / 9);
    switch (icon) {
    case Icon::Gear:
        for (int i = 0; i < 8; ++i) {
            const float a = i * 0.7853982f;
            StrokeLine(c, cx + std::cos(a) * r * 0.62f, cy + std::sin(a) * r * 0.62f,
                       cx + std::cos(a) * r * 0.98f, cy + std::sin(a) * r * 0.98f, w * 1.5f, color);
        }
        FillDisc(c, cx, cy, r * 0.72f, color, r * 0.30f);
        break;
    case Icon::Power:
        for (int i = 0; i <= 26; ++i) {
            const float a = -1.5707963f + 0.75f + i * (6.2831853f - 1.5f) / 26;
            FillDisc(c, cx + std::cos(a) * r * 0.78f, cy + std::sin(a) * r * 0.78f + r * 0.08f,
                     w / 2, color);
        }
        StrokeLine(c, cx, cy - r * 0.95f, cx, cy - r * 0.05f, w, color);
        break;
    case Icon::Search:
        FillDisc(c, cx - r * 0.18f, cy - r * 0.18f, r * 0.62f, color, r * 0.62f - w);
        StrokeLine(c, cx + r * 0.30f, cy + r * 0.30f, cx + r * 0.88f, cy + r * 0.88f, w * 1.2f,
                   color);
        break;
    case Icon::Flip:
        StrokeLine(c, cx - r * 0.75f, cy - r * 0.25f, cx + r * 0.55f, cy - r * 0.25f, w, color);
        StrokeLine(c, cx + r * 0.55f, cy - r * 0.25f, cx + r * 0.20f, cy - r * 0.62f, w, color);
        StrokeLine(c, cx + r * 0.75f, cy + r * 0.25f, cx - r * 0.55f, cy + r * 0.25f, w, color);
        StrokeLine(c, cx - r * 0.55f, cy + r * 0.25f, cx - r * 0.20f, cy + r * 0.62f, w, color);
        break;
    case Icon::Shelf:
        for (int i = -1; i <= 1; ++i) {
            const float h = i == 0 ? r * 1.5f : r * 1.05f;
            const float bw = i == 0 ? r * 0.62f : r * 0.40f;
            c.FillRoundRect(static_cast<int>(cx + i * r * 0.64f - bw / 2),
                            static_cast<int>(cy - h / 2), static_cast<int>(bw),
                            static_cast<int>(h), 2, color);
        }
        break;
    case Icon::Info:
        FillDisc(c, cx, cy, r * 0.95f, color, r * 0.95f - w);
        FillDisc(c, cx, cy - r * 0.42f, w * 0.75f, color);
        StrokeLine(c, cx, cy - r * 0.10f, cx, cy + r * 0.48f, w, color);
        break;
    case Icon::Refresh:
        for (int i = 0; i < 24; ++i) {
            const float a = -0.6f + i * 4.9f / 24, b = a + 4.9f / 24;
            StrokeLine(c, cx + std::cos(a) * r * 0.75f, cy + std::sin(a) * r * 0.75f, cx + std::cos(b) * r * 0.75f,
                       cy + std::sin(b) * r * 0.75f, w, color);
        }
        StrokeLine(c, cx + r * 0.62f, cy - r * 0.42f, cx + r * 0.57f, cy + r * 0.10f, w, color);
        StrokeLine(c, cx + r * 0.62f, cy - r * 0.42f, cx + r * 1.12f, cy - r * 0.28f, w, color);
        break;
    case Icon::Back:
        StrokeLine(c, cx + r * 0.75f, cy, cx - r * 0.70f, cy, w, color);
        StrokeLine(c, cx - r * 0.70f, cy, cx - r * 0.15f, cy - r * 0.55f, w, color);
        StrokeLine(c, cx - r * 0.70f, cy, cx - r * 0.15f, cy + r * 0.55f, w, color);
        break;
    case Icon::Warning:
        StrokeLine(c, cx, cy - r * 0.85f, cx - r * 0.92f, cy + r * 0.72f, w, color);
        StrokeLine(c, cx, cy - r * 0.85f, cx + r * 0.92f, cy + r * 0.72f, w, color);
        StrokeLine(c, cx - r * 0.92f, cy + r * 0.72f, cx + r * 0.92f, cy + r * 0.72f, w, color);
        StrokeLine(c, cx, cy - r * 0.30f, cx, cy + r * 0.22f, w, color);
        FillDisc(c, cx, cy + r * 0.48f, w * 0.7f, color);
        break;
    case Icon::Left:
    case Icon::Right: {
        const float s = icon == Icon::Left ? -1.0f : 1.0f;
        StrokeLine(c, cx - s * r * 0.30f, cy - r * 0.70f, cx + s * r * 0.40f, cy, w * 1.4f, color);
        StrokeLine(c, cx + s * r * 0.40f, cy, cx - s * r * 0.30f, cy + r * 0.70f, w * 1.4f, color);
        break;
    }
    case Icon::More:
        for (int i = -1; i <= 1; ++i) {
            FillDisc(c, cx + i * r * 0.62f, cy, w * 1.15f, color);
        }
        break;
    case Icon::Mail:
        StrokeLine(c, cx - r * 0.85f, cy - r * 0.55f, cx + r * 0.85f, cy - r * 0.55f, w, color);
        StrokeLine(c, cx + r * 0.85f, cy - r * 0.55f, cx + r * 0.85f, cy + r * 0.55f, w, color);
        StrokeLine(c, cx + r * 0.85f, cy + r * 0.55f, cx - r * 0.85f, cy + r * 0.55f, w, color);
        StrokeLine(c, cx - r * 0.85f, cy + r * 0.55f, cx - r * 0.85f, cy - r * 0.55f, w, color);
        StrokeLine(c, cx - r * 0.85f, cy - r * 0.55f, cx, cy + r * 0.10f, w, color);
        StrokeLine(c, cx, cy + r * 0.10f, cx + r * 0.85f, cy - r * 0.55f, w, color);
        break;
    case Icon::Play:
        for (int i = 0; i <= 8; ++i) {
            const float t = i / 8.0f;
            StrokeLine(c, cx - r * 0.45f, cy - r * 0.70f * (1.0f - t), cx - r * 0.45f + r * 1.15f * (1.0f - t), cy, w, color);
            StrokeLine(c, cx - r * 0.45f, cy + r * 0.70f * (1.0f - t), cx - r * 0.45f + r * 1.15f * (1.0f - t), cy, w, color);
        }
        break;
    case Icon::User:
        FillDisc(c, cx, cy - r * 0.35f, r * 0.36f, color);
        for (int i = 0; i <= 12; ++i) {
            const float a = 3.14159265f + i * 3.14159265f / 12;
            FillDisc(c, cx + std::cos(a) * r * 0.62f, cy + r * 0.75f + std::sin(a) * r * 0.55f, w * 0.9f, color);
        }
        StrokeLine(c, cx - r * 0.62f, cy + r * 0.75f, cx + r * 0.62f, cy + r * 0.75f, w, color);
        break;
    case Icon::Star:
        for (int i = 0; i < 10; ++i) {
            const auto corner = [&](int k, float& x, float& y) {
                const float a = -1.5707963f + k * 0.6283185f, at = k % 2 ? r * 0.40f : r * 0.92f;
                x = cx + std::cos(a) * at, y = cy + std::sin(a) * at;
            };
            float x0, y0, x1, y1;
            corner(i, x0, y0), corner(i + 1, x1, y1);
            StrokeLine(c, x0, y0, x1, y1, w, color);
        }
        break;
    case Icon::Check:
        StrokeLine(c, cx - r * 0.70f, cy + r * 0.05f, cx - r * 0.18f, cy + r * 0.55f, w * 1.2f,
                   color);
        StrokeLine(c, cx - r * 0.18f, cy + r * 0.55f, cx + r * 0.78f, cy - r * 0.50f, w * 1.2f,
                   color);
        break;
    case Icon::Link: {
        // A signal: a dot and two arcs fanning up from it.
        const float by = cy + r * 0.62f;
        FillDisc(c, cx, by, w * 1.1f, color);
        for (const float radius : {r * 0.62f, r * 1.12f}) {
            float px = 0.0f, py = 0.0f;
            for (int i = 0; i <= 10; ++i) {
                const float a = -2.36f + i * 0.157f; // 45 degrees either side of straight up
                const float x = cx + std::cos(a) * radius, y = by + std::sin(a) * radius;
                if (i > 0) {
                    StrokeLine(c, px, py, x, y, w * 1.1f, color);
                }
                px = x;
                py = y;
            }
        }
        break;
    }
    }
}

/// Word-wraps `text` to `max_w` pixels.
inline std::vector<std::string> WrapLines(Font& font, std::string_view text, int size, int max_w) {
    std::vector<std::string> lines;
    std::string line;
    std::size_t i = 0;
    while (i <= text.size()) {
        const std::size_t end = std::min(text.find(' ', i), text.size());
        const std::string word{text.substr(i, end - i)};
        const std::string candidate = line.empty() ? word : line + ' ' + word;
        if (!line.empty() && font.Measure(candidate, size) > max_w) {
            lines.push_back(line);
            line = word;
        } else {
            line = candidate;
        }
        i = end + 1;
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

/// Library options: the reflections in the floor, and the hovering of the games.
inline bool g_shelf_reflections = true;
inline bool g_shelf_floating = true;
/// Covers stand as cases, with a side to them.
inline bool g_shelf_cases = true;
/// The games' pictures in big square pixels, as a style may ask (0: smooth): a picture's pixels taken this many at once.
inline int g_pixelate = 0;

/// A game case of this console is taller than wide: 104 mm by 169.
constexpr float kCaseAspect = 0.615f;

/// How thick a case is, as a share of its height.
constexpr float kCaseDepth = 0.105f;

struct BoxPose {
    float cx{}, cy{};             // Where the middle of the case is on screen.
    float h{};                    // Its height on screen when it faces the eye.
    float yaw{}, roll{}, pitch{}; // Radians, applied in this order.
    float shade{};
    // (a style's own shape: its width and thickness as shares of its height, and whether it is a plain card with no case's
    // rim, hinge or seams)
    float aspect{kCaseAspect};
    float depth{kCaseDepth};
    bool plain{};
    float radius{0.024f}; // (its corners' roundness, as a share of its height)
    bool crop{};          // (its front's picture keeps its shape, its middle filling the face, its edges cut off)
};

struct ShelfView {
    int x{}, y{}, w{}, h{}; // Area the shelf may use.
    float position{}; // Eased index of the selected game.
    int count{};
    float flip{}; // 0 = front, 1 = back, in between while turning.
    float time{}; // Seconds; drives the gentle bobbing of the games that are not selected.
    float zoom{};       // 0..1: the selected case brought forward, before it is started.
    float spin_yaw{};   // The selected case turned by hand (the right stick), radians.
    float spin_pitch{};
    float look_scale{1.0f};     // Forward: nearer or farther (ZL / ZR).
    float look_x{}, look_y{};   // Forward: the view moved sideways and up or down, pixels.
    bool loop{}; // Endless: past the last game the first comes again (position then runs on past count, either way).
    int chosen{-0x7fffffff}; // The selected game's place, when known: the one ringed and turned over, whatever position is
};

/// The game a place on an endless shelf shows (a place's index runs on past either end).
inline int ShelfIndex(const ShelfView& v, int place) {
    return v.loop && v.count > 0 ? ((place % v.count) + v.count) % v.count : place;
}

inline float ShelfCaseHeight(const ShelfView& v) {
    return std::min(v.h * 0.58f, v.w * 0.40f / kCaseAspect * 1.6f);
}

/// Y of the floor the games stand on (and are reflected in).
inline float ShelfFloorY(const ShelfView& v) {
    return v.y + v.h * 0.47f + ShelfCaseHeight(v) / 2;
}

/// A number between -1 and 1 that is always the same for the same game: the small
/// irregularities of things stacked by hand.
inline float ShelfJitter(int index, int salt) {
    u32 h = static_cast<u32>(index) * 2654435761u + static_cast<u32>(salt) * 40503u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return static_cast<float>(h & 0xFFFF) / 32767.5f - 1.0f;
}

/// Where the selected case goes when it is brought forward (`zoom` 0..1) and turned by hand.
inline BoxPose ForwardPose(const ShelfView& v, BoxPose pose) {
    if (v.zoom > 0.0f) {
        const float t = v.zoom * v.zoom * (3.0f - 2.0f * v.zoom);
        const float big = std::min(v.h * 0.74f, pose.h * 1.34f);
        pose.cx += (v.x + v.w / 2.0f - pose.cx) * t;
        pose.cy += (v.y + v.h * 0.47f - pose.cy) * t;
        pose.h += (big - pose.h) * t;
        pose.shade *= 1.0f - t;
        pose.roll *= 1.0f - t;
        // Square on once it is forward, whatever the shelf had it doing.
        pose.yaw *= 1.0f - t;
        pose.pitch *= 1.0f - t;
        // Looked at from nearer or farther, and from a little to one side.
        pose.h *= 1.0f + (v.look_scale - 1.0f) * t;
        pose.cx += v.look_x * t;
        pose.cy += v.look_y * t;
    }
    pose.yaw += -3.14159265f * v.flip + v.spin_yaw;
    pose.pitch += v.spin_pitch;
    return pose;
}

struct GlassLook {
    float blur{18.0f};       // (pixels, 0..64)
    u32 top{MakeColor(0xFF, 0xFF, 0xFF, 0x40)}, bottom{MakeColor(0xFF, 0xFF, 0xFF, 0x24)};
    u32 edge{MakeColor(0xFF, 0xFF, 0xFF, 0xA0)};
    float edge_width{1.5f};
    float shine{0.35f};      // (0..1)
    float saturation{1.25f}; // (1: as they are)
};
inline GlassLook g_glass;     // (the style's, while it is drawn)

/// A pane of glass: what is under it blurred, seen through a tint from `top` to `bottom` (their alpha: how much of it), its
/// edge lit and a light from its top.
void FillGlass(Canvas& c, float x, float y, float w, float h, float r, u32 top, u32 bottom, const GlassLook& look = g_glass);

/// A style's own 3D model of a game (style.json's "models": parts made of boxes, or an OBJ file): triangles in its own
/// units (1 tall, its middle at 0; x right, y down, z away from the eye), each of a colour or showing the game's picture.
struct ModelTri {
    float p[3][3];
    float uv[3][2]; // (where on the game's picture, for a label's triangles)
    u32 color{};
    bool label{};   // it shows the game's picture (its cover, or its icon)
    int part{-1};   // the box it belongs to: a box is drawn whole, farthest box first (-1: sorted by itself, an OBJ's)
};
struct Model {
    std::vector<ModelTri> tris;
    u32 label_color{0xFFE0E0E0u}; // (a label with no picture to show)
};

/// One game where a style's layout put it.
struct ShelfPlaced {
    int place{};
    BoxPose pose;
    bool reflect{true};
    float z{};
    bool icon{};      // its face the game's icon
    float gloss{};    // a glassy shine over its face
    bool outline{};
    u32 outline_color{};
    // (a plate behind it, round its edges: glass, a frame. pad: how far it reaches out; 0: none)
    float plate_pad{}, plate_pad_y{}, plate_radius{};
    u32 plate_top{}, plate_bottom{};
    bool plate_glass{}; // (its plate a pane of glass: FillGlass, its colours the tint)
    bool empty{};     // an empty place (a slot with no game): only its plate is drawn
    bool letter{};    // (set here: a square face whose game has no icon, drawn with the first letter of its name)
    const Model* model{}; // a style's own model of it, in place of a case
};

/// What the shelf shows of a game.
struct ShelfItem {
    const Image* cover{}; // Its poster, null while it isn't there.
    const Image* icon{};  // Its square picture.
    std::string title;
    std::string publisher;
    std::vector<std::string> back_text; // What its back says.
    u32 color{};          // Its case's face while it has no picture.
    bool dimmed{};        // This account can't play it.
    bool star{};          // A favourite.
};

/// One game as a case: front, back, spine and the plain sides, whichever face the eye. With `mirror_floor` at or above zero
/// the case is drawn as its own reflection in a floor at that height.
void DrawCase3D(Canvas& c, Font& font, const ShelfItem& item, const BoxPose& pose, u32 shade_to, float mirror_floor = -1.0f);
/// The games where a style's layout put them: their reflections first, then the games, each from the lowest z to the highest.
void DrawShelfPlaced(Canvas& c, Font& font, const ShelfView& v, std::vector<ShelfPlaced> items,
                     const std::function<ShelfItem(int)>& get);

} // namespace SwitchFrontend::Ui
