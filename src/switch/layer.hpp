// What the app draws over a game: the menu, the wheel, the widgets, the panel.
// SDL has no screen then, so it is painted here, by the CPU and on a thread of
// its own, only where something changed; the video renderers put the result on
// top of the video as one picture.
#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "gfx.hpp"

namespace gnx::layer {

constexpr int kWidth = 1920, kHeight = 1080;

// RGBA with the colour already multiplied by its alpha.
struct Picture {
    int w = 0, h = 0;
    std::vector<std::uint32_t> pixels;
};
using PicturePtr = std::shared_ptr<const Picture>;

// From the bytes of a JPEG, PNG or WebP, made smaller if it has more than
// `most` pixels on a side; null if it is none of those.
PicturePtr decode_picture(const void* data, std::size_t size, int most);
// `picture` cut and scaled to fill w x h.
PicturePtr scaled(const Picture& picture, int w, int h);
// Small and very soft, to go behind things.
PicturePtr blurred(const Picture& picture);

enum class Icon : char {
    None = 0, Clock, Battery, Charging, Timer, Signal, Gamepad, Picture, Camera,
    Film, Trophy, Volume, Panel, Sliders, Guide, Exit, Pin, Bolt, Gallery, Menu,
    Wheel, Back, Person, Widgets, Louder, Quieter, Mouse, Data
};

struct Item {
    enum Kind : char {
        Box,    // filled, from `color` to `color2` downwards
        Frame,  // its edge only, `extra` wide
        Text,   // `lines` at the most, cut with ... when it does not fit `w`
        Chip,   // text in a box as wide as it needs; `align` says from where
        Image,  // `picture` filling it
        Arc,    // a piece of ring: x, y its centre, w and h its two radii,
                // between the angles a0 and a1 (degrees, 0 up, clockwise)
        Sign,   // an icon
        Hole    // nothing: what is below is seen
    } kind = Box;
    float x = 0, y = 0, w = 0, h = 0;
    float radius = 0, extra = 0, a0 = 0, a1 = 360;
    gfx::Color color{255, 255, 255, 255}, color2{0, 0, 0, 0};
    std::string text;  // an icon may go inside: see icon_text()
    int px = 30, lines = 1;
    bool bold = false;
    char align = 'l';  // l, c, r: within `w`, or for a chip from x
    Icon icon = Icon::None;
    PicturePtr picture;
    bool operator==(const Item& o) const;
};

// An icon to be put in a text.
std::string icon_text(Icon icon);

// What is to be seen, from the bottom up.
struct Scene {
    std::vector<Item> items;

    Item& box(float x, float y, float w, float h, gfx::Color color,
              float radius = 0);
    Item& frame(float x, float y, float w, float h, gfx::Color color,
                float radius, float width);
    Item& text(const std::string& text, float x, float y, float w, int px,
               gfx::Color color, char align = 'l', bool bold = false);
    Item& chip(const std::string& text, float x, float y, float h, int px,
               gfx::Color color, gfx::Color back, char align = 'l');
    Item& image(PicturePtr picture, float x, float y, float w, float h,
                float radius = 0);
    Item& arc(float cx, float cy, float inner, float outer, float a0, float a1,
              gfx::Color color);
    Item& sign(Icon icon, float x, float y, float size, gfx::Color color,
               float width = 2);
    Item& hole(float x, float y, float w, float h, float radius = 0);
};

// Sizes that a text can have; any other goes to the nearest.
constexpr int kSizes[] = {20, 24, 28, 32, 38, 48, 64, 92};

// Paints scenes. Not for two threads at once.
class Painter {
public:
    using OpenFont = std::function<TTF_Font*(int px)>;
    explicit Painter(const OpenFont& open);  // opens all it will need
    ~Painter();
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;

    // Where an item is, with what it may spill.
    SDL_Rect bounds(const Item& item);
    // All of the scene that is in `area`, over nothing.
    void paint(const Scene& scene, const SDL_Rect& area,
               std::vector<std::uint32_t>& out);

private:
    struct Line {
        int w = 0, h = 0, ascent = 0;
        std::vector<std::uint8_t> cover;  // how much of each pixel is text
    };
    TTF_Font* font(int px, bool bold) const;
    const Line& line(const std::string& text, int px, bool bold);
    int width(const std::string& text, int px, bool bold);
    std::vector<std::string> split(const Item& item);
    void draw_text(const std::string& text, int px, bool bold, float x, float y,
                   gfx::Color color, const SDL_Rect& area,
                   std::vector<std::uint32_t>& out);
    void draw_sign(Icon icon, float x, float y, float size, float width,
                   gfx::Color color, const SDL_Rect& area,
                   std::vector<std::uint32_t>& out);

    TTF_Font* fonts_[std::size(kSizes)][2] = {};
    std::map<std::string, Line> lines_;
    struct Fitted {
        PicturePtr from, to;
        int w, h;
    };
    std::vector<Fitted> fitted_;
};

// A painter on its thread, and what it has ready for whoever has the screen.
class Layer {
public:
    explicit Layer(const Painter::OpenFont& open);
    ~Layer();
    Layer(const Layer&) = delete;
    Layer& operator=(const Layer&) = delete;

    // What is to be seen from now on. Cheap when it is the same.
    void show(Scene scene);

    // ---- for the renderer, on its own thread ----
    bool visible() const { return visible_; }
    // Gives `upload` the pixels of the whole layer and the part of them that
    // changed, if any did. It does not wait: what is not ready comes later.
    void fetch(const std::function<void(const std::uint32_t* pixels,
                                        const SDL_Rect& changed)>& upload);
    // The renderer is a new one: it has nothing.
    void forget();

    // Nothing left to paint (tests).
    void settle();

private:
    void work();

    Painter painter_;
    std::mutex mutex_;  // of what is below
    std::condition_variable wake_, idle_;
    Scene asked_;
    bool fresh_ = false, busy_ = false, quit_ = false;
    std::vector<std::uint32_t> ready_;
    SDL_Rect changed_{0, 0, 0, 0};
    std::atomic<bool> visible_{false};
    std::thread thread_;
};

}  // namespace gnx::layer
