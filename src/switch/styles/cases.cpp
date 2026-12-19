// SPDX-License-Identifier: GPL-2.0-or-later

// The games of a style's shelf: cases seen in perspective, a style's own models, and what goes round them. The poses, the
// light and the details of a case are nx2-flow's (menu/source/ui_views.h's DrawCase3D, CaseDetail, DrawModel3D and
// DrawShelfPlaced); it draws a case's details pixel by pixel in a shader, here they are laid on its faces as pieces.

#include <array>

#include "ui_views.h"

namespace SwitchFrontend::Ui {

namespace {

constexpr u32 kBlack = MakeColor(0, 0, 0);
constexpr u32 kWhite = 0xFFFFFFFFu;

struct P3 {
    float x, y, z;
};

/// A pose as a camera sees it: a point of the case, turned and put on the screen.
struct View {
    float cx, cy, eye;
    float cyaw, syaw, croll, sroll, cpitch, spitch;

    explicit View(const BoxPose& p)
        : cx(p.cx), cy(p.cy), eye(3.4f * p.h), cyaw(std::cos(p.yaw)), syaw(std::sin(p.yaw)), croll(std::cos(p.roll)),
          sroll(std::sin(p.roll)), cpitch(std::cos(p.pitch)), spitch(std::sin(p.pitch)) {}

    P3 Turn(float x, float y, float z) const {
        const float x1 = x * cyaw + z * syaw, z1 = -x * syaw + z * cyaw;
        const float x2 = x1 * croll - y * sroll, y2 = x1 * sroll + y * croll;
        return {x2, y2 * cpitch - z1 * spitch, y2 * spitch + z1 * cpitch};
    }
    SDL_FPoint Project(const P3& p) const {
        const float s = eye / std::max(eye + p.z, eye * 0.2f);
        return {cx + p.x * s, cy + p.y * s};
    }
};

/// One flat face, and how it is to be drawn: places on it are s (left to right) and t (top to bottom), 0 to 1.
struct Face {
    const View* view;
    P3 tl, tr, bl; // (its corners, turned)
    float floor{-1.0f}, span{1.0f}; // (a reflection: the floor's height, and how far down it fades out)
    float alpha{1.0f};
    bool turned{}; // (seen at an angle: cut in pieces, or its picture would bend)

    SDL_FPoint At(float s, float t) const {
        SDL_FPoint p = view->Project({tl.x + (tr.x - tl.x) * s + (bl.x - tl.x) * t, tl.y + (tr.y - tl.y) * s + (bl.y - tl.y) * t,
                                      tl.z + (tr.z - tl.z) * s + (bl.z - tl.z) * t});
        if (floor >= 0.0f) {
            p.y = 2.0f * floor - p.y;
        }
        return p;
    }
    u32 Lit(u32 color, float y) const {
        float a = alpha;
        if (floor >= 0.0f) {
            const float f = std::clamp(1.0f - (y - floor) / std::max(span, 1.0f), 0.0f, 1.0f);
            a *= y < floor - 1.0f ? 0.0f : 0.25f * f * f;
        }
        return WithAlpha(color, static_cast<u8>((color >> 24) * a));
    }
};

/// A part of a face (s0, t0 to s1, t1), its corners rounded by rs, rt (in s and t), its edge softened when `soft`.
struct Part {
    float s0{0}, t0{0}, s1{1}, t1{1};
    float rs{0}, rt{0};
    bool soft{};
    SDL_Texture* texture{};
    float u0{0}, v0{0}, u1{1}, v1{1}; // (the picture's part on it)
    u32 color{kWhite};
};

void DrawPart(const Face& f, const Part& p) {
    struct Row {
        float t, inset;
    };
    static std::vector<Row> rows;
    static std::vector<Corner> grid, out;
    rows.clear();
    const bool round = p.rs > 0.0f && p.rt > 0.0f;
    // (only a picture has to be cut in pieces to bend right; a plain colour is the same all over, but for a reflection's fading)
    const bool cut = f.turned && p.texture != nullptr;
    const SDL_FPoint p0 = f.At(p.s0, p.t0), p1 = f.At(p.s1, p.t0), p2 = f.At(p.s0, p.t1);
    const float wide = std::abs(p1.x - p0.x) + std::abs(p1.y - p0.y), tall = std::abs(p2.x - p0.x) + std::abs(p2.y - p0.y);
    const int kArc = std::min(p.rt * tall, 20.0f) > 6.0f ? 4 : 3;
    const int across = cut ? std::clamp(static_cast<int>(wide / 28.0f), 2, 8) : 1;
    const int down = f.floor >= 0.0f ? 6 : cut ? std::clamp(static_cast<int>(tall / 45.0f), 2, 6) : 1;
    if (round) {
        for (int k = 0; k < kArc; ++k) {
            const float a = k * 1.5707963f / kArc;
            rows.push_back({p.t0 + p.rt * (1 - std::cos(a)), p.rs * (1 - std::sin(a))});
        }
    }
    const float top = p.t0 + (round ? p.rt : 0.0f), bottom = p.t1 - (round ? p.rt : 0.0f);
    for (int k = 0; k <= down; ++k) {
        rows.push_back({top + (bottom - top) * k / down, 0.0f});
    }
    if (round) {
        for (int k = kArc - 1; k >= 0; --k) {
            const float a = k * 1.5707963f / kArc;
            rows.push_back({p.t1 - p.rt * (1 - std::cos(a)), p.rs * (1 - std::sin(a))});
        }
    }
    // The corners of its pieces; a soft part has one more all round, see-through, a pixel out.
    const int nx = across + 1 + (p.soft ? 2 : 0), ny = static_cast<int>(rows.size()) + (p.soft ? 2 : 0);
    grid.assign(static_cast<std::size_t>(nx) * ny, {});
    const int edge = p.soft ? 1 : 0;
    for (int j = 0; j < static_cast<int>(rows.size()); ++j) {
        const Row& row = rows[static_cast<std::size_t>(j)];
        for (int i = 0; i <= across; ++i) {
            const float s = p.s0 + row.inset + (p.s1 - p.s0 - 2 * row.inset) * i / across;
            const SDL_FPoint at = f.At(s, row.t);
            Corner& c = grid[static_cast<std::size_t>(j + edge) * nx + i + edge];
            c = {at.x, at.y, f.Lit(p.color, at.y), p.u0 + (p.u1 - p.u0) * (s - p.s0) / (p.s1 - p.s0),
                 p.v0 + (p.v1 - p.v0) * (row.t - p.t0) / (p.t1 - p.t0)};
        }
    }
    if (p.soft) {
        constexpr float kOut = 0.8f;
        const auto outward = [&](int to, int from, float s, float t, float s_in, float t_in) {
            // (a pixel past the edge, the way the face goes there)
            const SDL_FPoint a = f.At(s, t), b = f.At(s_in, t_in);
            const float dx = a.x - b.x, dy = a.y - b.y, len = std::max(std::sqrt(dx * dx + dy * dy), 0.0001f);
            Corner c = grid[static_cast<std::size_t>(from)];
            c.x += dx / len * kOut, c.y += dy / len * kOut;
            c.color &= 0x00FFFFFFu;
            grid[static_cast<std::size_t>(to)] = c;
        };
        for (int j = 1; j < ny - 1; ++j) {
            const float t = rows[static_cast<std::size_t>(j - 1)].t;
            outward(j * nx, j * nx + 1, p.s0, t, p.s0 + 0.02f, t);
            outward(j * nx + nx - 1, j * nx + nx - 2, p.s1, t, p.s1 - 0.02f, t);
        }
        for (int i = 0; i < nx; ++i) {
            const float s = p.s0 + (p.s1 - p.s0) * std::clamp(i - 1, 0, across) / across;
            outward(i, nx + i, s, p.t0, s, p.t0 + 0.02f);
            outward((ny - 1) * nx + i, (ny - 2) * nx + i, s, p.t1, s, p.t1 - 0.02f);
        }
    }
    out.clear();
    for (int j = 0; j + 1 < ny; ++j) {
        for (int i = 0; i + 1 < nx; ++i) {
            const std::size_t at = static_cast<std::size_t>(j) * nx + i;
            const Corner &a = grid[at], &b = grid[at + 1], &c = grid[at + nx + 1], &d = grid[at + nx];
            if (((a.color | b.color | c.color | d.color) >> 24) == 0) {
                continue;
            }
            out.insert(out.end(), {a, b, c, a, c, d});
        }
    }
    Emit(p.texture, out);
}

/// A colour under the shade of its face.
u32 Shaded(u32 color, float shade, u32 shade_to) {
    return MixColor(color, shade_to, shade) | 0xFF000000u;
}

u32 Dark(float amount) {
    return MakeColor(0, 0, 0, static_cast<u8>(amount * 255.0f));
}

/// A picture on a part of a face, shaded. Towards black the picture itself is darkened; towards another colour, that colour is
/// laid over it.
void DrawShadedPicture(const Face& f, Part p, float shade, u32 shade_to) {
    const bool to_black = (shade_to & 0x00FFFFFFu) == 0;
    const u8 keep = static_cast<u8>((1.0f - shade) * 255.0f);
    p.color = to_black ? MakeColor(keep, keep, keep) : f.floor >= 0.0f ? MakeColor(255, 255, 255, keep) : kWhite;
    DrawPart(f, p);
    if (!to_black && f.floor < 0.0f && shade > 0.01f) {
        p.texture = nullptr;
        p.color = WithAlpha(shade_to, static_cast<u8>(shade * 255.0f));
        DrawPart(f, p);
    }
}

/// The back of a case: what is known about the game, as text.
void DrawTextBack(Canvas& c, Font& font, const ShelfItem& item, int x, int y, int w, int h) {
    c.FillRoundRect(x, y, w, h, 10, kColSurface | 0xFF000000u);
    c.FillRoundRect(x, y, std::max(3, w / 40), h, 2, kColAccent);
    const int pad = w / 12;
    int ty = y + pad + 22;
    for (const std::string& line : WrapLines(font, item.title, 22, w - 2 * pad)) {
        font.Draw(c, x + pad, ty, line, 22, kColText);
        ty += 28;
    }
    if (!item.publisher.empty()) {
        font.Draw(c, x + pad, ty, font.Truncate(item.publisher, 16, w - 2 * pad), 16, kColAccent);
        ty += 26;
    }
    ty += 8;
    for (const std::string& said : item.back_text) {
        for (const std::string& line : WrapLines(font, said, 16, w - 2 * pad)) {
            if (ty > y + h - pad) {
                return;
            }
            font.Draw(c, x + pad, ty, line, 16, kColTextDim);
            ty += 23;
        }
    }
}

u32 SideColor(const Image* art, const ShelfItem& item) {
    if (!art) {
        return (item.color ? item.color : kColSurface) | 0xFF000000u;
    }
    if (art->average == 0) {
        return kColSurface | 0xFF000000u;
    }
    const auto dim = [&](int shift) { return static_cast<u8>(((art->average >> shift) & 0xFF) * 7 / 10); };
    return MakeColor(dim(0), dim(8), dim(16));
}

/// The small things that make a case a case rather than a painted block, laid on one of its faces (kinds as in DrawCase3D).
void DrawDetails(const Face& f, int kind, float w, float h, float shade, bool whole) {
    const auto dark = [&](float s0, float t0, float s1, float t1, float amount) {
        Part p;
        p.s0 = s0, p.t0 = t0, p.s1 = s1, p.t1 = t1;
        p.color = Dark(amount * (1.0f - shade));
        DrawPart(f, p);
    };
    constexpr float kRim = 0.014f, kLip = 0.004f;
    switch (kind) {
    case 0:
    case 1: {
        // (the spine is at the front's left, at the back's right) the lip the sleeve stops at, the hinge and its crease
        const auto from_spine = [&](float a, float b, float t0, float t1, float amount) {
            kind == 0 ? dark(a / w, t0, b / w, t1, amount) : dark(1 - b / w, t0, 1 - a / w, t1, amount);
        };
        from_spine(0.0f, 0.030f, kRim, 1 - kRim, 0.06f);
        from_spine(0.030f, 0.036f, kRim, 1 - kRim, 0.20f);
        if (whole) {
            from_spine(0.0f, w - kRim + kLip, kRim - kLip, kRim, 0.22f);
            from_spine(0.0f, w - kRim + kLip, 1 - kRim, 1 - kRim + kLip, 0.22f);
            from_spine(w - kRim, w - kRim + kLip, kRim, 1 - kRim, 0.22f);
        }
        break;
    }
    case 3: // the side that opens: two halves meeting, and the notch for a thumb
        dark(0.40f, 0.0f, 0.60f, 1.0f, 0.14f);
        dark(0.44f, 0.0f, 0.56f, 1.0f, 0.34f);
        dark(0.24f, 0.44f, 0.76f, 0.56f, 0.14f);
        dark(0.30f, 0.44f, 0.70f, 0.56f, 0.36f);
        break;
    case 4:
    case 5: // top and bottom: the same seam, ending at the hinge
        dark(0.045f / w, 0.40f, 1.0f, 0.60f, 0.14f);
        dark(0.045f / w, 0.44f, 1.0f, 0.56f, 0.34f);
        break;
    default:
        break;
    }
    (void)h;
}

} // namespace

void DrawCase3D(Canvas& c, Font& font, const ShelfItem& item, const BoxPose& pose, u32 shade_to, float mirror_floor) {
    const Image* art = item.cover && !item.cover->Empty() ? item.cover : item.icon && !item.icon->Empty() ? item.icon : nullptr;
    const u32 plastic = g_theme_light ? MakeColor(214, 218, 224) : MakeColor(226, 229, 234), plastic_dark = MakeColor(150, 155, 164);
    const u32 card = SideColor(art, item);
    const float H = pose.h, W = H * pose.aspect, D = H * pose.depth;
    const View view{pose};
    const bool mirrored = mirror_floor >= 0.0f;

    struct Side {
        int corner[4][3]; // TL, TR, BR, BL as seen from outside.
        int normal[3];
        int kind; // 0 front, 1 back, 2 spine, 3 the side that opens, 4 top, 5 bottom
    };
    static constexpr Side kSides[] = {
        {{{-1, -1, 1}, {-1, -1, -1}, {-1, 1, -1}, {-1, 1, 1}}, {-1, 0, 0}, 2},
        {{{1, -1, -1}, {1, -1, 1}, {1, 1, 1}, {1, 1, -1}}, {1, 0, 0}, 3},
        {{{-1, -1, 1}, {1, -1, 1}, {1, -1, -1}, {-1, -1, -1}}, {0, -1, 0}, 4},
        {{{-1, 1, -1}, {1, 1, -1}, {1, 1, 1}, {-1, 1, 1}}, {0, 1, 0}, 5},
        {{{1, -1, 1}, {-1, -1, 1}, {-1, 1, 1}, {1, 1, 1}}, {0, 0, 1}, 1},
        {{{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}}, {0, 0, -1}, 0},
    };
    for (const Side& side : kSides) {
        if (D < 0.5f && side.kind >= 2) {
            continue;
        }
        const auto corner = [&](int k) {
            return view.Turn(side.corner[k][0] * W / 2, side.corner[k][1] * H / 2, side.corner[k][2] * D / 2);
        };
        Face f{&view, corner(0), corner(1), corner(3)};
        // Clockwise on screen means it faces the eye.
        const SDL_FPoint a = f.At(0, 0), b = f.At(1, 0), d = f.At(1, 1), e = f.At(0, 1);
        if ((b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x) <= 0.5f) {
            continue;
        }
        f.floor = mirror_floor;
        f.span = H * 0.42f;
        f.turned = std::abs(pose.yaw) > 0.004f || std::abs(pose.pitch) > 0.004f;
        // Faces turned away from the eye take less light.
        const P3 n = view.Turn(static_cast<float>(side.normal[0]), static_cast<float>(side.normal[1]), static_cast<float>(side.normal[2]));
        const float light = 0.62f + 0.38f * std::clamp(-n.z, 0.0f, 1.0f);
        const float shade = std::clamp(pose.shade + (1.0f - light) * 0.75f, 0.0f, 1.0f);

        const float fw = side.kind == 2 || side.kind == 3 ? pose.depth : pose.aspect, fh = side.kind >= 4 ? pose.depth : 1.0f;
        const float radius = std::min(pose.radius, std::min(fw, fh) * (pose.plain ? 0.5f : 0.30f));
        // What is printed on it, and what shows round the print.
        const u32 print = side.kind == 1 ? (g_theme_light ? MakeColor(236, 238, 242) : MakeColor(44, 48, 58)) : card;
        const bool bare = !pose.plain && side.kind >= 3;
        const u32 base = bare || !pose.plain ? (side.kind == 5 ? plastic_dark : plastic) : side.kind >= 3 ? MixColor(card, kBlack, 0.12f) : print;

        Part whole;
        whole.rs = radius / fw, whole.rt = radius / fh;
        whole.soft = true;
        const bool details = !pose.plain && !mirrored && H > 60.0f;
        // (a small or a mirrored case is its print alone: the rim would be thinner than a pixel, or show through)
        const bool rimmed = details && side.kind <= 2;
        Part sleeve = whole;
        if (rimmed) {
            constexpr float kRim = 0.014f;
            sleeve = Part{};
            sleeve.t0 = kRim, sleeve.t1 = 1 - kRim;
            if (side.kind == 0) {
                sleeve.s1 = 1 - kRim / fw;
            } else if (side.kind == 1) {
                sleeve.s0 = kRim / fw;
            }
        }
        const bool pictured = side.kind == 0 && art != nullptr;
        if (rimmed || bare || !pictured || (pose.plain && art && art == item.icon)) {
            whole.color = Shaded(rimmed || bare ? base : pictured ? card : pose.plain ? base : print, shade, shade_to);
            DrawPart(f, whole);
        }
        if (pictured) {
            sleeve.texture = TextureOf(*art, true);
            // (the picture keeps its shape: its middle fills the face)
            const float face = pose.aspect, shape = static_cast<float>(art->w) / art->h;
            if (face > shape) {
                const float keep = shape / face;
                sleeve.v0 = 0.5f - keep / 2, sleeve.v1 = 0.5f + keep / 2;
            } else {
                const float keep = face / shape;
                sleeve.u0 = 0.5f - keep / 2, sleeve.u1 = 0.5f + keep / 2;
            }
            DrawShadedPicture(f, sleeve, shade, shade_to);
        } else if (rimmed) {
            sleeve.color = Shaded(print, shade, shade_to);
            DrawPart(f, sleeve);
        }
        if (details) {
            DrawDetails(f, side.kind, fw, fh, shade, H > 150.0f);
        }
        // A back says what is known about the game, once it is square on and large enough to read.
        if (side.kind == 1 && !mirrored && std::abs(b.y - a.y) < 2.5f && std::abs(e.x - a.x) < 2.5f && b.x - a.x > 150.0f) {
            DrawTextBack(c, font, item, static_cast<int>(a.x), static_cast<int>(a.y), static_cast<int>(b.x - a.x), static_cast<int>(e.y - a.y));
        }
    }
}

namespace {

/// A model drawn as a case is: turned, seen in perspective, lit by how each triangle faces the eye; farthest first.
void DrawModel3D(const Model& m, const BoxPose& pose, const Image* art, u32 shade_to, float mirror_floor) {
    const float H = pose.h;
    const View view{pose};
    struct Drawn {
        P3 q[3];
        float depth, shade;
        const ModelTri* t;
    };
    static std::vector<Drawn> list;
    list.clear();
    // (each box's depth: the middle of all its corners, turned)
    std::vector<float> part_depth, part_n;
    for (const ModelTri& t : m.tris) {
        if (t.part < 0) {
            continue;
        }
        if (static_cast<std::size_t>(t.part) >= part_depth.size()) {
            part_depth.resize(static_cast<std::size_t>(t.part) + 1, 0.0f);
            part_n.resize(static_cast<std::size_t>(t.part) + 1, 0.0f);
        }
        for (const auto& p : t.p) {
            part_depth[static_cast<std::size_t>(t.part)] += view.Turn(p[0], p[1], p[2]).z;
            part_n[static_cast<std::size_t>(t.part)] += 1.0f;
        }
    }
    for (const ModelTri& t : m.tris) {
        Drawn d;
        SDL_FPoint v[3];
        for (int i = 0; i < 3; ++i) {
            d.q[i] = view.Turn(t.p[i][0] * H, t.p[i][1] * H, t.p[i][2] * H);
            v[i] = view.Project(d.q[i]);
        }
        if ((v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[1].y - v[0].y) * (v[2].x - v[0].x) <= 0.0f) {
            continue; // (turned away from the eye)
        }
        const float ax = d.q[1].x - d.q[0].x, ay = d.q[1].y - d.q[0].y, az = d.q[1].z - d.q[0].z;
        const float bx = d.q[2].x - d.q[0].x, by = d.q[2].y - d.q[0].y, bz = d.q[2].z - d.q[0].z;
        const float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        const float light = 0.62f + 0.38f * std::clamp(len > 0 ? -nz / len : 0.0f, 0.0f, 1.0f);
        d.shade = std::clamp(pose.shade + (1.0f - light) * 0.75f, 0.0f, 1.0f);
        const std::size_t part = static_cast<std::size_t>(std::max(0, t.part));
        d.depth = t.part >= 0 ? part_depth[part] / std::max(1.0f, part_n[part]) * H : (d.q[0].z + d.q[1].z + d.q[2].z) / 3.0f;
        d.t = &t;
        list.push_back(d);
    }
    std::stable_sort(list.begin(), list.end(), [](const Drawn& a, const Drawn& b) { return a.depth > b.depth; });

    Face fade{&view, {}, {}, {}}; // (only for how a reflection fades)
    fade.floor = mirror_floor;
    fade.span = H * 0.42f;
    static std::vector<Corner> out;
    for (const Drawn& d : list) {
        SDL_Texture* texture = d.t->label && art ? TextureOf(*art, true) : nullptr;
        const u32 color = texture ? Shaded(kWhite, d.shade, kBlack) : Shaded(d.t->label ? m.label_color : d.t->color, d.shade, shade_to);
        // (a picture, or a reflection's fading, in pieces: straight across a whole triangle it would bend)
        const int cut = texture ? 4 : mirror_floor >= 0.0f ? 3 : 1;
        const auto at = [&](int i, int j) {
            const float b = static_cast<float>(i) / cut, e = static_cast<float>(j) / cut, a = 1.0f - b - e;
            const auto mix = [&](float x, float y, float z) { return x * a + y * b + z * e; };
            const SDL_FPoint p = view.Project({mix(d.q[0].x, d.q[1].x, d.q[2].x), mix(d.q[0].y, d.q[1].y, d.q[2].y), mix(d.q[0].z, d.q[1].z, d.q[2].z)});
            const float y = mirror_floor >= 0.0f ? 2.0f * mirror_floor - p.y : p.y;
            return Corner{p.x, y, fade.Lit(color, y), mix(d.t->uv[0][0], d.t->uv[1][0], d.t->uv[2][0]),
                          mix(d.t->uv[0][1], d.t->uv[1][1], d.t->uv[2][1])};
        };
        out.clear();
        for (int i = 0; i < cut; ++i) {
            for (int j = 0; i + j < cut; ++j) {
                out.insert(out.end(), {at(i, j), at(i + 1, j), at(i, j + 1)});
                if (i + j + 2 <= cut) {
                    out.insert(out.end(), {at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
                }
            }
        }
        Emit(texture, out);
    }
}

std::string Initials(const std::string& title) {
    std::string out;
    bool start = true;
    for (const char ch : title) {
        const bool letter = std::isalnum(static_cast<unsigned char>(ch)) != 0;
        if (letter && start && out.size() < 2) {
            out += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        start = !letter && ch != '\'';
    }
    return out;
}

} // namespace

void DrawShelfPlaced(Canvas& c, Font& font, const ShelfView& v, std::vector<ShelfPlaced> items,
                     const std::function<ShelfItem(int)>& get) {
    std::stable_sort(items.begin(), items.end(), [](const ShelfPlaced& a, const ShelfPlaced& b) { return a.z < b.z; });
    const float floor = ShelfFloorY(v);
    const u32 shade_to = g_theme_light ? kColShelfHorizon : kBlack;
    const int centre = v.chosen != -0x7fffffff ? v.chosen : static_cast<int>(std::lround(v.position));
    std::vector<ShelfItem> got;
    got.reserve(items.size());
    for (ShelfPlaced& it : items) {
        got.push_back(it.empty ? ShelfItem{} : get(ShelfIndex(v, it.place)));
        ShelfItem& item = got.back();
        if (it.icon) {
            item.cover = nullptr; // (the icon on its face; without one its initials, not its tall cover squeezed into a square)
        }
        it.letter = !it.empty && !(item.cover && !item.cover->Empty()) && !(item.icon && !item.icon->Empty());
        if (item.dimmed) {
            it.pose.shade = std::max(it.pose.shade, 0.55f);
        }
    }
    const auto art_of = [&](std::size_t k) -> const Image* {
        const ShelfItem& item = got[k];
        return item.cover && !item.cover->Empty() ? item.cover : item.icon && !item.icon->Empty() ? item.icon : nullptr;
    };
    if (g_shelf_reflections) {
        for (std::size_t k = 0; k < items.size(); ++k) {
            if (items[k].reflect && !items[k].empty) {
                const BoxPose p = items[k].place == centre ? ForwardPose(v, items[k].pose) : items[k].pose;
                if (items[k].model) {
                    DrawModel3D(*items[k].model, p, art_of(k), shade_to, floor);
                } else {
                    DrawCase3D(c, font, got[k], p, shade_to, floor);
                }
            }
        }
    }
    for (std::size_t k = 0; k < items.size(); ++k) {
        const ShelfPlaced& it = items[k];
        const bool selected = it.place == centre && !it.empty;
        const BoxPose p = selected ? ForwardPose(v, it.pose) : it.pose;
        // (seen from the front: what is behind it, its shine and its ring, round its face's rectangle)
        const float w = p.h * p.aspect, h = p.h;
        const float x0 = p.cx - w / 2, y0 = p.cy - h / 2;
        if (it.outline) {
            // (round the plate when it has one, else round its face)
            const u32 ring = it.outline_color ? it.outline_color : kColAccent;
            const u32 pulse = WithAlpha(ring, static_cast<u8>(205 + 50 * std::sin(v.time * 4.0f)));
            const float ring_w = std::max(5.0f, h * 0.04f);
            const float px = it.plate_pad + ring_w, py = it.plate_pad_y + ring_w;
            const float r = (it.plate_radius > 0 ? it.plate_radius : h * p.radius + std::min(it.plate_pad, it.plate_pad_y)) + ring_w;
            FillRoundRectShaded(c, x0 - px, y0 - py, w + 2 * px, h + 2 * py, r, pulse, pulse);
        }
        if (it.plate_pad > 0.0f || it.plate_pad_y > 0.0f) {
            const float px = it.plate_pad, py = it.plate_pad_y;
            const float pr = it.plate_radius > 0 ? it.plate_radius : h * p.radius + std::min(px, py);
            if (it.plate_glass) {
                FillGlass(c, x0 - px, y0 - py, w + 2 * px, h + 2 * py, pr, it.plate_top, it.plate_bottom);
            } else {
                FillRoundRectShaded(c, x0 - px, y0 - py, w + 2 * px, h + 2 * py, pr, it.plate_top, it.plate_bottom);
            }
        }
        if (it.empty) {
            continue;
        }
        if (it.model) {
            DrawModel3D(*it.model, p, art_of(k), shade_to, -1.0f);
            continue;
        }
        DrawCase3D(c, font, got[k], p, shade_to);
        const bool flat = std::abs(std::remainder(p.yaw, 6.2831853f)) < 0.35f && std::abs(p.pitch) < 0.35f && std::abs(p.roll) < 0.2f;
        if (it.letter && flat && h > 24.0f) {
            // its initials in the middle of its face, until (or unless) it has a picture
            const std::string letters = Initials(got[k].title);
            const int size = static_cast<int>(std::min(w * 0.42f, h * 0.42f));
            font.Draw(c, static_cast<int>(p.cx) - font.Measure(letters, size) / 2, static_cast<int>(p.cy + size * 0.36f), letters, size,
                      WithAlpha(got[k].color ? kWhite : kColText, 90));
        }
        if (it.gloss > 0.0f) {
            const u8 a = static_cast<u8>(std::clamp(it.gloss, 0.0f, 1.0f) * 150.0f);
            const float r = std::min(h * p.radius, h * 0.24f);
            FillRoundRectShaded(c, x0 + 2, y0 + 2, w - 4, h * 0.48f, r, WithAlpha(kWhite, a), WithAlpha(kWhite, 0));
        }
        if (got[k].star && flat && h > 70.0f) {
            const float r = std::clamp(h * 0.05f, 9.0f, 16.0f), cx = x0 + r * 1.5f, cy = y0 + r * 1.5f;
            FillDisc(c, cx, cy, r, MakeColor(0xF0, 0xB4, 0x3C));
            DrawIcon(c, Icon::Star, cx, cy, r * 1.25f, MakeColor(0x1A, 0x1A, 0x1A));
        }
    }
}

} // namespace SwitchFrontend::Ui
