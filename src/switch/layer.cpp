#include "layer.hpp"

#include <SDL2/SDL_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace gnx::layer {

namespace {

constexpr float kPi = 3.14159265f;
constexpr char kIconMark = 1;  // in a text, before an icon's number

using Pixels = std::vector<std::uint32_t>;

std::uint32_t packed(gfx::Color c, float much = 1) {
    const unsigned a = static_cast<unsigned>(c.a * much + 0.5f);
    auto by = [a](unsigned v) { return (v * a + 127) / 255; };
    return by(c.r) | by(c.g) << 8 | by(c.b) << 16 | a << 24;
}

// `over` on `under`, both multiplied by their alpha.
inline std::uint32_t blend(std::uint32_t under, std::uint32_t over) {
    const std::uint32_t left = 255 - (over >> 24);
    if (left == 0) return over;
    if (left == 255 || under == 0) return under == 0 ? over : under + over;
    std::uint32_t rb = (under & 0xff00ff) * left + 0x800080;
    std::uint32_t ga = (under >> 8 & 0xff00ff) * left + 0x800080;
    rb = (rb + (rb >> 8 & 0xff00ff)) >> 8 & 0xff00ff;
    ga = (ga + (ga >> 8 & 0xff00ff)) & 0xff00ff00;
    return over + (rb | ga);
}

// A colour with `much` (0 to 255) of it.
inline std::uint32_t part(std::uint32_t c, unsigned much) {
    if (much >= 255) return c;
    const std::uint32_t rb = ((c & 0xff00ff) * much + 0x800080) >> 8 & 0xff00ff;
    const std::uint32_t ga = ((c >> 8 & 0xff00ff) * much + 0x800080) & 0xff00ff00;
    return rb | ga;
}

unsigned cover_of(float inside) {  // pixels into the shape, from its edge
    return static_cast<unsigned>(std::clamp(inside + 0.5f, 0.0f, 1.0f) * 255);
}

// How far into a box with round corners a point is; less than 0, out of it.
float into_box(float px, float py, float x, float y, float w, float h,
               float r) {
    const float dx = std::fabs(px - x - w / 2) - (w / 2 - r);
    const float dy = std::fabs(py - y - h / 2) - (h / 2 - r);
    const float out = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
    return r - out - std::min(std::max(dx, dy), 0.0f);
}

struct Span {
    int x0, y0, x1, y1;
    bool empty() const { return x0 >= x1 || y0 >= y1; }
};

Span within(float x, float y, float w, float h, const SDL_Rect& area) {
    return {std::max(area.x, static_cast<int>(std::floor(x))),
            std::max(area.y, static_cast<int>(std::floor(y))),
            std::min(area.x + area.w, static_cast<int>(std::ceil(x + w))),
            std::min(area.y + area.h, static_cast<int>(std::ceil(y + h)))};
}

// Calls put(pixel, x, y, cover) for what a round box covers. The middle of it,
// which is nearly all, needs no sums.
template <class Put>
void each_in_box(float x, float y, float w, float h, float r,
                 const SDL_Rect& area, Pixels& out, Put put) {
    r = std::clamp(r, 0.0f, std::min(w, h) / 2);
    const Span s = within(x, y, w, h, area);
    for (int py = s.y0; py < s.y1; ++py) {
        std::uint32_t* row =
            out.data() + static_cast<std::size_t>(py) * kWidth;
        const bool corner = py < y + r + 1 || py + 1 > y + h - r - 1;
        const int from = static_cast<int>(std::ceil(x + (corner ? r : 1) + 1));
        const int to = static_cast<int>(x + w - (corner ? r : 1) - 1);
        const bool edge = py < y || py + 1 > y + h;
        for (int px = s.x0; px < s.x1; ++px) {
            if (!edge && px >= from && px < to) {
                // Between the corners only the top and the bottom can be cut.
                const int end = std::min(to, s.x1);
                for (; px < end; ++px) put(row[px], px, py, 255u);
                --px;
                continue;
            }
            const unsigned cover = cover_of(
                into_box(px + 0.5f, py + 0.5f, x, y, w, h, r));
            if (cover) put(row[px], px, py, cover);
        }
    }
}

// Each icon in a square of 24: M and L as in SVG, O a circle (x y r), o one
// that is filled.
const char* path_of(Icon icon) {
    switch (icon) {
        case Icon::None: return "";
        case Icon::Clock: return "O12 12 9M12 7L12 12L15.5 14";
        case Icon::Battery:
            return "M3 8L19 8L19 16L3 16L3 8M21.5 10.5L21.5 13.5M6 11L6 13"
                   "M9 11L9 13M12 11L12 13";
        case Icon::Charging:
            return "M3 8L19 8L19 16L3 16L3 8M21.5 10.5L21.5 13.5"
                   "M12 9.5L9.5 12.3L12.5 12.3L10 14.8";
        case Icon::Timer: return "O12 13.5 7.5M12 13.5L12 9.5M9.5 3L14.5 3M12 3L12 6";
        case Icon::Signal:
            return "M4 18L4 16M9.3 18L9.3 13M14.6 18L14.6 9.5M20 18L20 6";
        case Icon::Gamepad:
            return "M7 7L17 7L19.5 9L21.5 15.5L20.5 18L18.5 18L15.5 14.5"
                   "L8.5 14.5L5.5 18L3.5 18L2.5 15.5L4.5 9L7 7M8.5 9.2L8.5 12.2"
                   "M7 10.7L10 10.7o15.2 9.8 1o17 11.6 1";
        case Icon::Picture:
            return "M3 5L21 5L21 19L3 19L3 5M3 16L8.5 10.5L13 15L16 12L21 16.5"
                   "o15.8 8.8 1.3";
        case Icon::Camera:
            return "M3 7.5L7.5 7.5L9.2 5L14.8 5L16.5 7.5L21 7.5L21 19L3 19L3 7.5"
                   "O12 13 3.6";
        case Icon::Film:
            return "M3 7L15 7L15 17L3 17L3 7M15 11L21 7.5L21 16.5L15 13";
        case Icon::Trophy:
            return "M7 4L17 4L17 10L15.5 13L12 14.5L8.5 13L7 10L7 4"
                   "M7 6L3.5 6L4.5 9.5L7.3 10.5M17 6L20.5 6L19.5 9.5L16.7 10.5"
                   "M12 14.5L12 19M8 20L16 20";
        case Icon::Volume:
            return "M3.5 9.5L7 9.5L11.5 5.5L11.5 18.5L7 14.5L3.5 14.5L3.5 9.5"
                   "M15 9.5L16.2 12L15 14.5M18 7L20.2 12L18 17";
        case Icon::Panel:
            return "M3 5L21 5L21 19L3 19L3 5M15.5 5L15.5 19M3 15.5L15.5 15.5";
        case Icon::Sliders:
            return "M4 7L20 7M4 12L20 12M4 17L20 17o9 7 2.4o15.5 12 2.4o7.5 17 2.4";
        case Icon::Guide:
            return "O12 12 9M7.5 6.5L12 10.5L16.5 6.5M7 17L12 10.5L17 17";
        case Icon::Exit:
            return "M13 4L4.5 4L4.5 20L13 20M10 12L20.5 12M16.5 8L20.5 12L16.5 16";
        case Icon::Pin:
            return "M9 3.5L15 3.5L14.5 9.5L17.5 13L6.5 13L9.5 9.5L9 3.5M12 13L12 20.5";
        case Icon::Bolt: return "M13.5 3L5.5 13.5L11.5 13.5L10.5 21L18.5 10.5L12.5 10.5L13.5 3";
        case Icon::Gallery:
            return "M6 7.5L21 7.5L21 19L6 19L6 7.5M3 16L3 4.5L18 4.5"
                   "M6 16.5L11 12L14.5 15.5L17 13.5L21 17";
        case Icon::Louder:
            return "M3 9.5L6.5 9.5L11 5.5L11 18.5L6.5 14.5L3 14.5L3 9.5"
                   "M14.5 12L21.5 12M18 8.5L18 15.5";
        case Icon::Quieter:
            return "M3 9.5L6.5 9.5L11 5.5L11 18.5L6.5 14.5L3 14.5L3 9.5"
                   "M14.5 12L21.5 12";
        case Icon::Menu: return "M4 7L20 7M4 12L20 12M4 17L20 17";
        case Icon::Wheel:
            return "O12 12 9O12 12 3M12 3L12 9M12 15L12 21M3 12L9 12M15 12L21 12";
        case Icon::Mouse:
            return "M12 3L15.5 4.4L17 8L17 16L15.5 19.6L12 21L8.5 19.6L7 16L7 8"
                   "L8.5 4.4L12 3M12 6.5L12 10.5";
        case Icon::Data:
            return "M12 3.5L12 15M7.5 10.5L12 15L16.5 10.5M4.5 20L19.5 20";
        case Icon::Back: return "M10 6L4 12L10 18M4 12L20 12";
        case Icon::Person: return "O12 8 4M4.5 20.5L6 16L9 14.2L15 14.2L18 16L19.5 20.5";
        case Icon::Widgets:
            return "M4 4L10.5 4L10.5 10.5L4 10.5L4 4M13.5 4L20 4L20 10.5L13.5 10.5"
                   "L13.5 4M4 13.5L10.5 13.5L10.5 20L4 20L4 13.5M13.5 13.5L20 13.5"
                   "L20 20L13.5 20L13.5 13.5";
    }
    return "";
}

// The text in pieces: each one is words, or one icon.
struct Run {
    std::string words;
    Icon icon = Icon::None;
};

std::vector<Run> runs_of(const std::string& text) {
    std::vector<Run> runs;
    for (std::size_t at = 0; at < text.size();) {
        if (text[at] == kIconMark && at + 1 < text.size()) {
            runs.push_back({"", static_cast<Icon>(text[at + 1])});
            at += 2;
            continue;
        }
        const std::size_t end = std::min(text.find(kIconMark, at), text.size());
        runs.push_back({text.substr(at, end - at), Icon::None});
        at = end;
    }
    return runs;
}

float icon_advance(int px) { return px * 1.45f; }

SDL_Rect joined(const SDL_Rect& a, const SDL_Rect& b) {
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    const int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return {x, y, std::max(a.x + a.w, b.x + b.w) - x,
            std::max(a.y + a.h, b.y + b.h) - y};
}

float chip_padding(const Item& item) {
    return item.extra > 0 ? item.extra : item.h * 0.45f;
}

PicturePtr from_surface(SDL_Surface* loaded, int most) {
    if (!loaded) return nullptr;
    SDL_Surface* rgba =
        SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(loaded);
    if (!rgba) return nullptr;
    auto picture = std::make_shared<Picture>();
    picture->w = rgba->w;
    picture->h = rgba->h;
    picture->pixels.resize(static_cast<std::size_t>(rgba->w) * rgba->h);
    for (int y = 0; y < rgba->h; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(rgba->pixels) + y * rgba->pitch);
        for (int x = 0; x < rgba->w; ++x) {
            const std::uint32_t c = row[x];
            picture->pixels[static_cast<std::size_t>(y) * rgba->w + x] =
                part(c | 0xff000000u, c >> 24);
        }
    }
    SDL_FreeSurface(rgba);
    const int big = std::max(picture->w, picture->h);
    if (big <= most || big == 0) return picture;
    return scaled(*picture, std::max(1, picture->w * most / big),
                  std::max(1, picture->h * most / big));
}

}  // namespace

PicturePtr decode_picture(const void* data, std::size_t size, int most) {
    if (!data || size == 0) return nullptr;
    return from_surface(
        IMG_Load_RW(SDL_RWFromConstMem(data, static_cast<int>(size)), 1), most);
}

PicturePtr scaled(const Picture& picture, int w, int h) {
    auto out = std::make_shared<Picture>();
    out->w = std::max(1, w);
    out->h = std::max(1, h);
    out->pixels.resize(static_cast<std::size_t>(out->w) * out->h);
    if (picture.w <= 0 || picture.h <= 0) return out;
    // What of it is seen, in its own pixels.
    const float step = std::min(static_cast<float>(picture.w) / out->w,
                                static_cast<float>(picture.h) / out->h);
    const float left = (picture.w - out->w * step) / 2;
    const float top = (picture.h - out->h * step) / 2;
    // As many samples as pixels go into one, between its neighbours.
    const int many = std::clamp(static_cast<int>(std::ceil(step)), 1, 8);
    auto at = [&picture](int x, int y) {
        x = std::clamp(x, 0, picture.w - 1);
        y = std::clamp(y, 0, picture.h - 1);
        return picture.pixels[static_cast<std::size_t>(y) * picture.w + x];
    };
    for (int y = 0; y < out->h; ++y)
        for (int x = 0; x < out->w; ++x) {
            float sum[4] = {};
            for (int j = 0; j < many; ++j)
                for (int i = 0; i < many; ++i) {
                    const float sx =
                        left + (x + (i + 0.5f) / many) * step - 0.5f;
                    const float sy =
                        top + (y + (j + 0.5f) / many) * step - 0.5f;
                    const int ix = static_cast<int>(std::floor(sx));
                    const int iy = static_cast<int>(std::floor(sy));
                    const float fx = sx - ix, fy = sy - iy;
                    const std::uint32_t c[4] = {at(ix, iy), at(ix + 1, iy),
                                                at(ix, iy + 1),
                                                at(ix + 1, iy + 1)};
                    const float k[4] = {(1 - fx) * (1 - fy), fx * (1 - fy),
                                        (1 - fx) * fy, fx * fy};
                    for (int n = 0; n < 4; ++n)
                        for (int channel = 0; channel < 4; ++channel)
                            sum[channel] +=
                                k[n] * (c[n] >> (8 * channel) & 255);
                }
            std::uint32_t c = 0;
            for (int channel = 0; channel < 4; ++channel)
                c |= static_cast<std::uint32_t>(
                         sum[channel] / (many * many) + 0.5f)
                     << (8 * channel);
            out->pixels[static_cast<std::size_t>(y) * out->w + x] = c;
        }
    return out;
}

PicturePtr blurred(const Picture& picture) {
    // Made tiny, softened, and big again when it is drawn.
    PicturePtr tiny = scaled(picture, 48, 27);
    auto out = std::make_shared<Picture>(*tiny);
    for (int pass = 0; pass < 3; ++pass) {
        const Picture from = *out;
        for (int y = 0; y < from.h; ++y)
            for (int x = 0; x < from.w; ++x) {
                unsigned sum[4] = {};
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i) {
                        const std::uint32_t c =
                            from.pixels[std::clamp(y + j, 0, from.h - 1) *
                                            from.w +
                                        std::clamp(x + i, 0, from.w - 1)];
                        for (int n = 0; n < 4; ++n) sum[n] += c >> (8 * n) & 255;
                    }
                out->pixels[y * from.w + x] = sum[0] / 25 | sum[1] / 25 << 8 |
                                              sum[2] / 25 << 16 |
                                              sum[3] / 25 << 24;
            }
    }
    return out;
}

std::string icon_text(Icon icon) {
    return std::string{kIconMark, static_cast<char>(icon)};
}

// ---- scenes --------------------------------------------------------------------

bool Item::operator==(const Item& o) const {
    auto same = [](gfx::Color a, gfx::Color b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    return kind == o.kind && x == o.x && y == o.y && w == o.w && h == o.h &&
           radius == o.radius && extra == o.extra && a0 == o.a0 && a1 == o.a1 &&
           same(color, o.color) && same(color2, o.color2) && text == o.text &&
           px == o.px && lines == o.lines && bold == o.bold &&
           align == o.align && icon == o.icon && picture == o.picture;
}

Item& Scene::box(float x, float y, float w, float h, gfx::Color color,
                 float radius) {
    Item item;
    item.kind = Item::Box;
    item.x = x, item.y = y, item.w = w, item.h = h;
    item.color = item.color2 = color;
    item.radius = radius;
    items.push_back(std::move(item));
    return items.back();
}

Item& Scene::frame(float x, float y, float w, float h, gfx::Color color,
                   float radius, float width) {
    Item& item = box(x, y, w, h, color, radius);
    item.kind = Item::Frame;
    item.extra = width;
    return item;
}

Item& Scene::text(const std::string& text, float x, float y, float w, int px,
                  gfx::Color color, char align, bool bold) {
    Item item;
    item.kind = Item::Text;
    item.text = text;
    item.x = x, item.y = y, item.w = w;
    item.px = px;
    item.color = color;
    item.align = align;
    item.bold = bold;
    items.push_back(std::move(item));
    return items.back();
}

Item& Scene::chip(const std::string& text, float x, float y, float h, int px,
                  gfx::Color color, gfx::Color back, char align) {
    Item& item = this->text(text, x, y, 0, px, color, align);
    item.kind = Item::Chip;
    item.h = h;
    item.radius = h / 2;
    item.color2 = back;
    return item;
}

Item& Scene::image(PicturePtr picture, float x, float y, float w, float h,
                   float radius) {
    Item& item = box(x, y, w, h, {255, 255, 255, 255}, radius);
    item.kind = Item::Image;
    item.picture = std::move(picture);
    return item;
}

Item& Scene::arc(float cx, float cy, float inner, float outer, float a0,
                 float a1, gfx::Color color) {
    Item& item = box(cx, cy, inner, outer, color);
    item.kind = Item::Arc;
    item.a0 = a0, item.a1 = a1;
    return item;
}

Item& Scene::sign(Icon icon, float x, float y, float size, gfx::Color color,
                  float width) {
    Item& item = box(x, y, size, size, color);
    item.kind = Item::Sign;
    item.icon = icon;
    item.extra = width;
    return item;
}

Item& Scene::hole(float x, float y, float w, float h, float radius) {
    Item& item = box(x, y, w, h, {0, 0, 0, 255}, radius);
    item.kind = Item::Hole;
    return item;
}

// ---- painting ------------------------------------------------------------------

Painter::Painter(const OpenFont& open) {
    for (std::size_t i = 0; i < std::size(kSizes); ++i)
        for (int bold = 0; bold < 2; ++bold) {
            fonts_[i][bold] = open(kSizes[i]);
            if (fonts_[i][bold] && bold)
                TTF_SetFontStyle(fonts_[i][bold], TTF_STYLE_BOLD);
        }
}

Painter::~Painter() {
    for (auto& size : fonts_)
        for (TTF_Font* one : size)
            if (one) TTF_CloseFont(one);
}

TTF_Font* Painter::font(int px, bool bold) const {
    std::size_t best = 0;
    for (std::size_t i = 1; i < std::size(kSizes); ++i)
        if (std::abs(kSizes[i] - px) < std::abs(kSizes[best] - px)) best = i;
    return fonts_[best][bold];
}

const Painter::Line& Painter::line(const std::string& text, int px, bool bold) {
    const std::string key =
        std::to_string(px) + (bold ? "b" : "n") + text;
    auto found = lines_.find(key);
    if (found != lines_.end()) return found->second;
    if (lines_.size() > 400) lines_.clear();
    Line& line = lines_[key];
    TTF_Font* face = font(px, bold);
    if (!face || text.empty()) return line;
    line.ascent = TTF_FontAscent(face);
    SDL_Surface* drawn =
        TTF_RenderUTF8_Blended(face, text.c_str(), {255, 255, 255, 255});
    if (!drawn) return line;
    SDL_Surface* rgba =
        SDL_ConvertSurfaceFormat(drawn, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(drawn);
    if (!rgba) return line;
    line.w = rgba->w;
    line.h = rgba->h;
    line.cover.resize(static_cast<std::size_t>(line.w) * line.h);
    for (int y = 0; y < line.h; ++y) {
        const auto* row = static_cast<const std::uint8_t*>(rgba->pixels) +
                          y * rgba->pitch;
        for (int x = 0; x < line.w; ++x)
            line.cover[static_cast<std::size_t>(y) * line.w + x] =
                row[x * 4 + 3];
    }
    SDL_FreeSurface(rgba);
    return line;
}

int Painter::width(const std::string& text, int px, bool bold) {
    float sum = 0;
    for (const Run& run : runs_of(text)) {
        if (run.icon != Icon::None) {
            sum += icon_advance(px);
            continue;
        }
        int w = 0;
        if (TTF_Font* face = font(px, bold))
            TTF_SizeUTF8(face, run.words.c_str(), &w, nullptr);
        sum += w;
    }
    return static_cast<int>(std::ceil(sum));
}

// The lines a text takes, the last one cut if there is more.
std::vector<std::string> Painter::split(const Item& item) {
    const int room = static_cast<int>(item.w);
    auto fits = [&](const std::string& text) {
        return room <= 0 || width(text, item.px, item.bold) <= room;
    };
    auto cut = [&](std::string text) {
        if (fits(text)) return text;
        // As many letters as fit, found by halves.
        std::vector<std::size_t> ends;
        for (std::size_t i = 1; i < text.size(); ++i)
            if ((text[i] & 0xC0) != 0x80) ends.push_back(i);
        std::size_t low = 0, high = ends.size();
        while (low < high) {
            const std::size_t middle = (low + high + 1) / 2;
            if (fits(text.substr(0, ends[middle - 1]) + "…")) low = middle;
            else high = middle - 1;
        }
        text = low ? text.substr(0, ends[low - 1]) : std::string();
        while (!text.empty() && text.back() == ' ') text.pop_back();
        return text + "…";
    };
    std::vector<std::string> lines;
    std::string left = item.text;
    while (!left.empty() && static_cast<int>(lines.size()) < item.lines) {
        const std::size_t newline = left.find('\n');
        std::string one = left.substr(0, newline);
        std::string more =
            newline == std::string::npos ? "" : left.substr(newline + 1);
        if (static_cast<int>(lines.size()) + 1 == item.lines) {
            lines.push_back(cut(one + (more.empty() ? "" : " …")));
            break;
        }
        if (!fits(one)) {
            std::size_t good = std::string::npos;
            for (std::size_t at = one.find(' '); at != std::string::npos;
                 at = one.find(' ', at + 1)) {
                if (!fits(one.substr(0, at))) break;
                good = at;
            }
            if (good != std::string::npos && good > 0) {
                more = one.substr(good + 1) + (more.empty() ? "" : "\n" + more);
                one.resize(good);
            } else {
                one = cut(one);
            }
        }
        lines.push_back(one);
        left = more;
    }
    return lines;
}

SDL_Rect Painter::bounds(const Item& item) {
    float x = item.x, y = item.y, w = item.w, h = item.h;
    switch (item.kind) {
        case Item::Arc:
            x -= item.h, y -= item.h;
            w = h = 2 * item.h;
            break;
        case Item::Chip: {
            w = width(item.text, item.px, item.bold) + 2 * chip_padding(item);
            if (item.align == 'r') x -= w;
            if (item.align == 'c') x -= w / 2;
            break;
        }
        case Item::Text: {
            TTF_Font* face = font(item.px, item.bold);
            h = static_cast<float>(
                item.lines * (face ? TTF_FontLineSkip(face) : item.px) +
                item.px / 2);
            if (w <= 0) {
                w = static_cast<float>(width(item.text, item.px, item.bold));
                if (item.align == 'r') x -= w;
                if (item.align == 'c') x -= w / 2;
            }
            // A letter may lean out of its place.
            x -= 4, w += 8, y -= 4, h += 8;
            break;
        }
        default: break;
    }
    const int x0 = std::clamp(static_cast<int>(std::floor(x)) - 1, 0, kWidth);
    const int y0 = std::clamp(static_cast<int>(std::floor(y)) - 1, 0, kHeight);
    const int x1 =
        std::clamp(static_cast<int>(std::ceil(x + w)) + 1, 0, kWidth);
    const int y1 =
        std::clamp(static_cast<int>(std::ceil(y + h)) + 1, 0, kHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

void Painter::draw_sign(Icon icon, float x, float y, float size, float width,
                        gfx::Color color, const SDL_Rect& area, Pixels& out) {
    const Span s = within(x - 1, y - 1, size + 2, size + 2, area);
    if (s.empty()) return;
    const int w = s.x1 - s.x0, h = s.y1 - s.y0;
    std::vector<std::uint8_t> cover(static_cast<std::size_t>(w) * h);
    const float unit = size / 24;
    const float half = std::max(0.6f, width * unit / 2);
    auto stamp = [&](float x0, float y0, float x1, float y1, auto into) {
        const Span box = within(x0, y0, x1 - x0, y1 - y0,
                                {s.x0, s.y0, w, h});
        for (int py = box.y0; py < box.y1; ++py)
            for (int px = box.x0; px < box.x1; ++px) {
                std::uint8_t& at =
                    cover[static_cast<std::size_t>(py - s.y0) * w + px - s.x0];
                at = std::max<std::uint8_t>(
                    at, static_cast<std::uint8_t>(
                            cover_of(into(px + 0.5f, py + 0.5f))));
            }
    };
    const char* p = path_of(icon);
    float last_x = 0, last_y = 0;
    while (*p) {
        const char what = *p++;
        float v[3] = {};
        const int count = what == 'O' || what == 'o' ? 3 : 2;
        for (int i = 0; i < count; ++i) {
            char* end = nullptr;
            v[i] = std::strtof(p, &end);
            if (end == p) return;
            p = end;
        }
        const float ax = x + v[0] * unit, ay = y + v[1] * unit;
        if (count == 3) {
            const float r = v[2] * unit;
            stamp(ax - r - half - 1, ay - r - half - 1, ax + r + half + 1,
                  ay + r + half + 1, [&](float px, float py) {
                      const float far = std::hypot(px - ax, py - ay);
                      return what == 'o' ? r - far
                                         : half - std::fabs(far - r);
                  });
        } else {
            if (what == 'L') {
                const float bx = last_x, by = last_y;
                const float dx = ax - bx, dy = ay - by;
                const float long2 = std::max(1e-6f, dx * dx + dy * dy);
                stamp(std::min(ax, bx) - half - 1, std::min(ay, by) - half - 1,
                      std::max(ax, bx) + half + 1, std::max(ay, by) + half + 1,
                      [&](float px, float py) {
                          const float t = std::clamp(
                              ((px - bx) * dx + (py - by) * dy) / long2, 0.0f,
                              1.0f);
                          return half - std::hypot(px - bx - t * dx,
                                                   py - by - t * dy);
                      });
            }
            last_x = ax, last_y = ay;
        }
    }
    const std::uint32_t c = packed(color);
    for (int py = s.y0; py < s.y1; ++py) {
        std::uint32_t* row = out.data() + static_cast<std::size_t>(py) * kWidth;
        for (int px = s.x0; px < s.x1; ++px)
            if (const unsigned much =
                    cover[static_cast<std::size_t>(py - s.y0) * w + px - s.x0])
                row[px] = blend(row[px], part(c, much));
    }
}

void Painter::draw_text(const std::string& text, int px, bool bold, float x,
                        float y, gfx::Color color, const SDL_Rect& area,
                        Pixels& out) {
    const std::uint32_t c = packed(color);
    for (const Run& run : runs_of(text)) {
        TTF_Font* face = font(px, bold);
        if (run.icon != Icon::None) {
            const float tall = face ? static_cast<float>(TTF_FontHeight(face))
                                    : static_cast<float>(px);
            const float size = px * 1.12f;
            draw_sign(run.icon, x, y + (tall - size) / 2, size, 2, color, area,
                      out);
            x += icon_advance(px);
            continue;
        }
        const Line& one = line(run.words, px, bold);
        const int left = static_cast<int>(std::lround(x));
        const int top = static_cast<int>(std::lround(y));
        const Span s = within(static_cast<float>(left), static_cast<float>(top),
                              static_cast<float>(one.w),
                              static_cast<float>(one.h), area);
        for (int py = s.y0; py < s.y1; ++py) {
            std::uint32_t* row =
                out.data() + static_cast<std::size_t>(py) * kWidth;
            const std::uint8_t* cover =
                one.cover.data() + static_cast<std::size_t>(py - top) * one.w;
            for (int px_ = s.x0; px_ < s.x1; ++px_)
                if (const unsigned much = cover[px_ - left])
                    row[px_] = blend(row[px_], part(c, much));
        }
        int advance = 0;
        if (face) TTF_SizeUTF8(face, run.words.c_str(), &advance, nullptr);
        x += advance;
    }
}

void Painter::paint(const Scene& scene, const SDL_Rect& area, Pixels& out) {
    for (int y = area.y; y < area.y + area.h; ++y)
        std::memset(out.data() + static_cast<std::size_t>(y) * kWidth + area.x,
                    0, static_cast<std::size_t>(area.w) * 4);
    for (const Item& item : scene.items) {
        const SDL_Rect place = bounds(item);
        if (!SDL_HasIntersection(&place, &area)) continue;
        const std::uint32_t c = packed(item.color);
        switch (item.kind) {
            case Item::Box: {
                if (packed(item.color2) == c) {
                    each_in_box(item.x, item.y, item.w, item.h, item.radius,
                                area, out,
                                [c](std::uint32_t& to, int, int, unsigned much) {
                                    to = blend(to, part(c, much));
                                });
                    break;
                }
                auto mixed = [&item](int y) {
                    const float t = std::clamp(
                        (y + 0.5f - item.y) / std::max(1.0f, item.h), 0.0f, 1.0f);
                    auto mix = [t](Uint8 a, Uint8 b) {
                        return static_cast<Uint8>(a + (b - a) * t + 0.5f);
                    };
                    const gfx::Color &a = item.color, &b = item.color2;
                    return packed({mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b),
                                   mix(a.a, b.a)});
                };
                int row = -1;
                std::uint32_t now = 0;
                each_in_box(item.x, item.y, item.w, item.h, item.radius, area,
                            out,
                            [&](std::uint32_t& to, int, int y, unsigned much) {
                                if (y != row) row = y, now = mixed(y);
                                to = blend(to, part(now, much));
                            });
                break;
            }
            case Item::Frame: {
                const float r =
                    std::clamp(item.radius, 0.0f, std::min(item.w, item.h) / 2);
                // Its four sides only: the middle has nothing to be looked at.
                const float t = std::max(item.extra, r) + 1;
                const SDL_FRect sides[4] = {
                    {item.x, item.y, item.w, t},
                    {item.x, item.y + item.h - t, item.w, t},
                    {item.x, item.y + t, item.extra + 1, item.h - 2 * t},
                    {item.x + item.w - item.extra - 1, item.y + t,
                     item.extra + 1, item.h - 2 * t}};
                for (const SDL_FRect& side : sides) {
                    const Span s = within(side.x, side.y, side.w, side.h, area);
                    for (int y = s.y0; y < s.y1; ++y)
                        for (int x = s.x0; x < s.x1; ++x) {
                            const float in = into_box(x + 0.5f, y + 0.5f,
                                                      item.x, item.y, item.w,
                                                      item.h, r);
                            const unsigned much = std::min(
                                cover_of(in), cover_of(item.extra - in));
                            std::uint32_t& to =
                                out[static_cast<std::size_t>(y) * kWidth + x];
                            if (much) to = blend(to, part(c, much));
                        }
                }
                break;
            }
            case Item::Hole:
                each_in_box(item.x, item.y, item.w, item.h, item.radius, area,
                            out,
                            [](std::uint32_t& to, int, int, unsigned much) {
                                to = part(to, 255 - much);
                                if (much >= 255) to = 0;
                            });
                break;
            case Item::Image: {
                if (!item.picture || item.w < 1 || item.h < 1) break;
                const int w = static_cast<int>(std::lround(item.w));
                const int h = static_cast<int>(std::lround(item.h));
                const int left = static_cast<int>(std::lround(item.x));
                const int top = static_cast<int>(std::lround(item.y));
                PicturePtr drawn;
                for (const Fitted& one : fitted_)
                    if (one.from == item.picture && one.w == w && one.h == h)
                        drawn = one.to;
                if (!drawn) {
                    drawn = scaled(*item.picture, w, h);
                    if (fitted_.size() >= 24) fitted_.erase(fitted_.begin());
                    fitted_.push_back({item.picture, drawn, w, h});
                }
                const unsigned alpha = item.color.a;
                each_in_box(
                    static_cast<float>(left), static_cast<float>(top),
                    static_cast<float>(w), static_cast<float>(h), item.radius,
                    area, out,
                    [&](std::uint32_t& to, int x, int y, unsigned much) {
                        const int px = std::clamp(x - left, 0, w - 1);
                        const int py = std::clamp(y - top, 0, h - 1);
                        to = blend(
                            to, part(drawn->pixels[static_cast<std::size_t>(py) *
                                                       w +
                                                   px],
                                     much * alpha / 255));
                    });
                break;
            }
            case Item::Arc: {
                const float sweep = item.a1 - item.a0;
                if (sweep <= 0) break;
                const float from = item.a0 * kPi / 180, to_ = item.a1 * kPi / 180;
                const Span s = within(static_cast<float>(place.x),
                                      static_cast<float>(place.y),
                                      static_cast<float>(place.w),
                                      static_cast<float>(place.h), area);
                for (int y = s.y0; y < s.y1; ++y)
                    for (int x = s.x0; x < s.x1; ++x) {
                        const float dx = x + 0.5f - item.x, dy = y + 0.5f - item.y;
                        const float far = std::sqrt(dx * dx + dy * dy);
                        float in = std::min(item.h - far, far - item.w);
                        if (item.w <= 0) in = item.h - far;
                        if (in < -1) continue;
                        if (sweep < 360) {
                            // How far past the first side and before the last.
                            const float past =
                                dx * std::cos(from) + dy * std::sin(from);
                            const float before =
                                -(dx * std::cos(to_) + dy * std::sin(to_));
                            in = std::min(in, sweep <= 180
                                                  ? std::min(past, before)
                                                  : std::max(past, before));
                        }
                        if (const unsigned much = cover_of(in)) {
                            std::uint32_t& to =
                                out[static_cast<std::size_t>(y) * kWidth + x];
                            to = blend(to, part(c, much));
                        }
                    }
                break;
            }
            case Item::Sign:
                draw_sign(item.icon, item.x, item.y, item.w, item.extra,
                          item.color, area, out);
                break;
            case Item::Chip: {
                const float pad = chip_padding(item);
                const float w =
                    width(item.text, item.px, item.bold) + 2 * pad;
                const float x = item.align == 'r'   ? item.x - w
                                : item.align == 'c' ? item.x - w / 2
                                                    : item.x;
                const std::uint32_t back = packed(item.color2);
                each_in_box(x, item.y, w, item.h, item.radius, area, out,
                            [back](std::uint32_t& to, int, int, unsigned much) {
                                to = blend(to, part(back, much));
                            });
                TTF_Font* face = font(item.px, item.bold);
                const int tall = face ? TTF_FontHeight(face) : item.px;
                draw_text(item.text, item.px, item.bold, x + pad,
                          item.y + (item.h - tall) / 2, item.color, area, out);
                break;
            }
            case Item::Text: {
                TTF_Font* face = font(item.px, item.bold);
                float y = item.y;
                for (const std::string& one : split(item)) {
                    const int w = width(one, item.px, item.bold);
                    const float room = item.w > 0 ? item.w : 0;
                    const float x = item.align == 'r'   ? item.x + room - w
                                    : item.align == 'c' ? item.x + (room - w) / 2
                                                        : item.x;
                    draw_text(one, item.px, item.bold, x, y, item.color, area,
                              out);
                    y += face ? TTF_FontLineSkip(face) : item.px;
                }
                break;
            }
        }
    }
}

// ---- the thread ----------------------------------------------------------------

Layer::Layer(const Painter::OpenFont& open)
    : painter_(open), thread_(&Layer::work, this) {}

Layer::~Layer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Layer::show(Scene scene) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (scene.items == asked_.items) return;
    asked_ = std::move(scene);
    fresh_ = true;
    wake_.notify_one();
}

void Layer::fetch(const std::function<void(const std::uint32_t*,
                                           const SDL_Rect&)>& upload) {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock || changed_.w <= 0 || changed_.h <= 0 || ready_.empty()) return;
    upload(ready_.data(), changed_);
    changed_ = {0, 0, 0, 0};
}

void Layer::forget() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ready_.empty()) changed_ = {0, 0, kWidth, kHeight};
}

void Layer::settle() {
    std::unique_lock<std::mutex> lock(mutex_);
    idle_.wait(lock, [this] { return !fresh_ && !busy_; });
}

void Layer::work() {
#ifdef __SWITCH__
    // Away from the core where the video is decoded, if there is another.
    u64 cores = 0;
    if (R_SUCCEEDED(svcGetInfo(&cores, InfoType_CoreMask, CUR_PROCESS_HANDLE,
                               0)) &&
        (cores & 1u << 2))
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 1u << 2);
#endif
    Pixels work;
    Scene now;
    std::vector<SDL_Rect> places;
    while (true) {
        Scene next;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            busy_ = false;
            if (!fresh_) idle_.notify_all();
            wake_.wait(lock, [this] { return quit_ || fresh_; });
            if (quit_) return;
            next = asked_;
            fresh_ = false;
            busy_ = true;
        }
        if (work.empty())
            work.assign(static_cast<std::size_t>(kWidth) * kHeight, 0);
        std::vector<SDL_Rect> next_places;
        SDL_Rect changed{0, 0, 0, 0};
        const std::size_t both =
            std::min(now.items.size(), next.items.size());
        for (std::size_t i = 0; i < next.items.size(); ++i) {
            if (i < both && now.items[i] == next.items[i]) {
                next_places.push_back(places[i]);
                continue;
            }
            next_places.push_back(painter_.bounds(next.items[i]));
            if (i < both) changed = joined(changed, places[i]);
            changed = joined(changed, next_places.back());
        }
        for (std::size_t i = both; i < now.items.size(); ++i)
            changed = joined(changed, places[i]);
        if (changed.w > 0 && changed.h > 0)
            painter_.paint(next, changed, work);
        now = std::move(next);
        places = std::move(next_places);

        std::lock_guard<std::mutex> lock(mutex_);
        if (ready_.empty())
            ready_.assign(static_cast<std::size_t>(kWidth) * kHeight, 0);
        for (int y = changed.y; y < changed.y + changed.h; ++y) {
            const std::size_t at =
                static_cast<std::size_t>(y) * kWidth + changed.x;
            std::memcpy(ready_.data() + at, work.data() + at,
                        static_cast<std::size_t>(changed.w) * 4);
        }
        changed_ = joined(changed_, changed);
        visible_ = !now.items.empty();
    }
}

}  // namespace gnx::layer
