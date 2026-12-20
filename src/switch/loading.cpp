#include "loading.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../core/browse.hpp"
#include "../core/i18n.hpp"

namespace gnx {

using namespace SwitchFrontend::Ui;

namespace {

// Everything here is placed on the styles' 1280x720.
constexpr float kLeft = 40, kRight = kPanelW - 40;
constexpr float kPictureTime = 8.0f, kPictureFade = 1.4f;
constexpr float kPageTime = 7.0f, kHandTime = 25.0f;
constexpr float kPanelX = 770, kPanelY = 92, kPanelWide = kRight - kPanelX,
                kPanelTall = 434;
constexpr float kRowH = 73;
constexpr int kRows = 4;

u32 color_of(gfx::Color c) { return MakeColor(c.r, c.g, c.b, c.a); }

u32 seen_at(u32 color, float seen) {
    return WithAlpha(color, static_cast<u8>((color >> 24) *
                                            std::clamp(seen, 0.0f, 1.0f)));
}

float ease(float t) {
    t = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - t * t * t;
}

void quad(Canvas& c, float x0, float y0, float x1, float y1, u32 tl, u32 tr,
          u32 br, u32 bl) {
    const float xy[12] = {x0, y0, x1, y0, x1, y1, x0, y0, x1, y1, x0, y1};
    const u32 colors[6] = {tl, tr, br, tl, br, bl};
    GpuFor(c)->Triangles(xy, colors, 6);
}

void arc(Canvas& c, float cx, float cy, float r, float width, float part,
         u32 color) {
    constexpr int kPieces = 40;
    const int count = static_cast<int>(std::lround(kPieces * part));
    for (int k = 0; k < count; ++k) {
        const float a = -1.5707963f + 6.2831853f * k / kPieces;
        const float b = -1.5707963f + 6.2831853f * (k + 1) / kPieces;
        StrokeLine(c, cx + std::cos(a) * r, cy + std::sin(a) * r,
                   cx + std::cos(b) * r, cy + std::sin(b) * r, width, color);
    }
}

void padlock(Canvas& c, float cx, float cy, float size, u32 color) {
    const float r = size * 0.24f;
    for (int k = 0; k < 12; ++k) {
        const float a = 3.1415927f * (1 + k / 12.0f);
        const float b = 3.1415927f * (1 + (k + 1) / 12.0f);
        StrokeLine(c, cx + std::cos(a) * r, cy - size * 0.10f + std::sin(a) * r,
                   cx + std::cos(b) * r, cy - size * 0.10f + std::sin(b) * r,
                   size * 0.10f, color);
    }
    FillRoundRectShaded(c, cx - size * 0.36f, cy - size * 0.10f, size * 0.72f,
                        size * 0.54f, size * 0.10f, color, color);
}

// The locked ones that are nearest: the farthest along first, then those most
// players have. Not the secret ones: there is nothing to say of them.
std::vector<const Achievement*> within_reach(const AchievementList& list,
                                             size_t most) {
    std::vector<const Achievement*> near;
    for (const Achievement& one : list.all)
        if (!one.unlocked && !one.secret) near.push_back(&one);
    std::stable_sort(near.begin(), near.end(),
                     [](const Achievement* a, const Achievement* b) {
                         return a->percent != b->percent
                                    ? a->percent > b->percent
                                    : a->rarity > b->rarity;
                     });
    if (near.size() > most) near.resize(most);
    return near;
}

std::string clock_text(int seconds) {
    const std::string rest = std::to_string(seconds % 60);
    return std::to_string(seconds / 60) + (rest.size() < 2 ? ":0" : ":") + rest;
}

}  // namespace

void LoadingScreen::start() {
    lines_.clear();
    time_ = at_time_ = before_time_ = missing_ = page_time_ = by_hand_ =
        step_time_ = 0;
    at_ = page_ = 0;
    before_ = step_ = -1;
    arrived_ = false;
    pages_ = 1;
    known_ = 0;
    std::fill(std::begin(done_), std::end(done_), 0.0f);
}

void LoadingScreen::turn(int pages) {
    if (pages == 0 || pages_ < 2) return;
    page_ = ((page_ + pages) % pages_ + pages_) % pages_;
    page_time_ = 0;
    by_hand_ = kHandTime;
}

bool LoadingScreen::on_panel(int x, int y) const {
    return x >= kPanelX * 1.5f && x < kRight * 1.5f && y >= kPanelY * 1.5f &&
           y < (kPanelY + kPanelTall) * 1.5f;
}

int LoadingScreen::say(const std::string& text, float x, float baseline,
                       int size, u32 color, bool bold) {
    font_.bold = bold;
    return font_.Draw(canvas_, static_cast<int>(std::lround(x)),
                      static_cast<int>(std::lround(baseline)), text, size,
                      color);
}

int LoadingScreen::wide(const std::string& text, int size, bool bold) {
    font_.bold = bold;
    return font_.Measure(text, size);
}

const std::vector<std::string>& LoadingScreen::lines(const std::string& text,
                                                     int size, int width,
                                                     int most) {
    const std::string key = std::to_string(size) + "/" + std::to_string(width) +
                            "/" + std::to_string(most) + "/" + text;
    auto found = lines_.find(key);
    if (found != lines_.end()) return found->second;
    std::string plain = text;
    std::replace(plain.begin(), plain.end(), '\n', ' ');
    for (size_t at; (at = plain.find("  ")) != std::string::npos;)
        plain.erase(at, 1);
    // Enough of it to fill the lines: a long description is not all measured.
    const size_t enough = static_cast<size_t>(most) * width / 3;
    if (plain.size() > enough) {
        size_t end = plain.find(' ', enough);
        if (end != std::string::npos) plain.resize(end);
    }
    font_.bold = false;
    std::vector<std::string> cut = WrapLines(font_, plain, size, width);
    if (static_cast<int>(cut.size()) > most) {
        cut.resize(most);
        cut.back() += " …";
    }
    for (std::string& line : cut) line = font_.Truncate(line, size, width);
    return lines_[key] = std::move(cut);
}

// ---- behind -----------------------------------------------------------------

void LoadingScreen::draw_pictures(const LoadingView& view, float dt) {
    const u32 bg = color_of(gfx::kBg);
    // Its cover's own colour in the shadows, so that each game has its air.
    const u32 average =
        view.item.cover && view.item.cover->average
            ? view.item.cover->average | 0xFF000000u
            : view.item.color | 0xFF000000u;
    const u32 shade = MixColor(bg, average, 0.16f);
    FillGradientV(canvas_, 0, 0, kPanelW, kPanelH, MixColor(bg, average, 0.45f),
                  shade);

    auto put = [&](int index, const Image* image, float time, float alpha) {
        // It comes closer little by little, each one towards another side.
        const float part = time / (kPictureTime + kPictureFade);
        const float zoom = 1.04f + 0.10f * std::min(part, 1.5f);
        const float shape = static_cast<float>(image->w) / image->h;
        constexpr float kScreen = static_cast<float>(kPanelW) / kPanelH;
        const float w = (shape > kScreen ? kScreen / shape : 1.0f) / zoom;
        const float h = (shape > kScreen ? 1.0f : shape / kScreen) / zoom;
        static constexpr float kTo[4][2] = {{1, 0.2f}, {0, 0.6f}, {0.7f, 0}, {0.2f, 1}};
        const float go = 0.5f * std::min(part, 1.0f);
        const float* to = kTo[index % 4];
        const float u = (1 - w) * (0.5f + (to[0] - 0.5f) * go);
        const float v = (1 - h) * (0.5f + (to[1] - 0.5f) * go);
        GpuFor(canvas_)->Picture(*image, 0, 0, kPanelW, kPanelH, u, v, u + w,
                                 v + h, alpha);
    };
    if (view.pictures > 0) {
        at_ %= view.pictures;
        const int next = (at_ + 1) % view.pictures;
        const Image* now = view.picture(at_);
        const Image* coming = next != at_ ? view.picture(next) : nullptr;
        at_time_ += dt;
        before_time_ += dt;
        if (!now) {
            at_time_ = 0;
            missing_ += dt;
            // One that can't be had doesn't stop the others.
            if (coming || missing_ > 4) at_ = next, missing_ = 0;
        } else {
            missing_ = 0;
            const float fade = arrived_ ? kPictureFade : 0.6f;
            if (before_ >= 0 && before_ < view.pictures && at_time_ < fade)
                if (const Image* old = view.picture(before_))
                    put(before_, old, before_time_, 1);
            put(at_, now, at_time_, std::min(1.0f, at_time_ / fade));
            if (at_time_ > fade) before_ = -1, arrived_ = true;
            if (coming && at_time_ > kPictureTime) {
                before_ = at_;
                before_time_ = at_time_;
                at_ = next;
                at_time_ = 0;
            }
        }
    }
    // What is written has to be read over any of them.
    canvas_.FillRect(0, 0, kPanelW, kPanelH, seen_at(shade, 0.30f));
    canvas_.FillRect(0, 0, 420, kPanelH, seen_at(shade, 0.72f));
    quad(canvas_, 420, 0, 980, kPanelH, seen_at(shade, 0.72f), seen_at(shade, 0),
         seen_at(shade, 0), seen_at(shade, 0.72f));
    quad(canvas_, 0, 0, kPanelW, 110, seen_at(shade, 0.65f),
         seen_at(shade, 0.65f), seen_at(shade, 0), seen_at(shade, 0));
    quad(canvas_, 0, 400, kPanelW, 590, seen_at(shade, 0), seen_at(shade, 0),
         seen_at(shade, 0.92f), seen_at(shade, 0.92f));
    canvas_.FillRect(0, 590, kPanelW, kPanelH - 590, seen_at(shade, 0.92f));
}

// ---- the game ---------------------------------------------------------------

void LoadingScreen::draw_game(const LoadingView& view) {
    const u32 text = color_of(gfx::kText), dim = color_of(gfx::kTextDim);
    const u32 soft = MixColor(dim, text, 0.55f);  // it lies on the picture
    const float in = ease(time_ / 0.7f);

    BoxPose pose;
    pose.h = 326;
    pose.aspect = 0.667f;
    pose.depth = 0.085f;
    pose.cx = 168;
    pose.cy = 282 + 5 * std::sin(time_ * 1.3f);
    // It comes round to the front, and then sways.
    pose.yaw = 0.34f * std::sin(time_ * 0.7f) - 2.2f * (1 - in);
    pose.pitch = 0.03f * std::sin(time_ * 0.9f + 1);
    const u32 ground = color_of(gfx::kBg);
    if (view.boxed) {
        DrawCase3D(canvas_, font_, view.item, pose, ground, 458);
        DrawCase3D(canvas_, font_, view.item, pose, ground);
    }

    const float x = 318 + 30 * (1 - in);
    const int width = static_cast<int>(kPanelX - 34 - 318);
    int size = 42;
    while (size > 26 && (lines(view.title, size, width, 9).size() > 3)) size -= 4;
    const auto& title = lines(view.title, size, width, 4);
    float y = 150;
    font_.shadow = seen_at(ground, 0.6f);
    for (const std::string& line : title) {
        say(line, x, y + size * 0.4f, size, seen_at(text, in));
        y += size * 1.16f;
    }
    y += 10;
    if (!view.about.empty())
        for (const std::string& line : lines(view.about, 17, width, 2)) {
            say(line, x, y, 17, seen_at(soft, in));
            y += 24;
        }
    if (!view.notice.empty())
        for (const std::string& line : lines(view.notice, 17, width, 2)) {
            say(line, x, y, 17, seen_at(color_of(gfx::kWarn), in));
            y += 24;
        }
    font_.shadow = 0;

    // Its figures, side by side.
    float fx = x;
    y += 4;
    for (size_t k = 0; k < view.figures.size(); ++k) {
        const auto& [what, much] = view.figures[k];
        const float show = ease((time_ - 0.25f - 0.12f * k) / 0.6f);
        const float w = std::max(wide(what, 15), wide(much, 22, true)) + 34.0f;
        if (fx + w > x + width && fx > x) fx = x, y += 80;
        const u32 pane = seen_at(color_of(gfx::kSurface), 0.72f * show);
        FillGlass(canvas_, fx, y, w, 68, 10, pane, pane,
                  {18, 0, 0, seen_at(text, 0.22f * show), 1, 0.2f * show, 1});
        say(what, fx + 17, y + 25, 15, seen_at(dim, show));
        say(much, fx + 17, y + 52, 22, seen_at(text, show), true);
        fx += w + 12;
    }
}

// ---- the panel --------------------------------------------------------------

void LoadingScreen::draw_achievement(const LoadingView& view,
                                     const Achievement& one, float x, float y,
                                     float w, float seen) {
    const u32 text = color_of(gfx::kText), dim = color_of(gfx::kTextDim);
    const u32 gold = color_of(gfx::kWarn), focus = color_of(gfx::kFocus);
    constexpr float kIcon = 50;
    const bool hidden = one.secret && !one.unlocked;
    const float ix = x, iy = y + 8;
    const Image* icon = !hidden && view.icon ? view.icon(one) : nullptr;
    if (icon) {
        const float part = std::min(1.0f, static_cast<float>(icon->h) / icon->w);
        const float tall = std::min(1.0f, static_cast<float>(icon->w) / icon->h);
        GpuFor(canvas_)->Picture(*icon, ix, iy, ix + kIcon, iy + kIcon,
                                 0.5f - part / 2, 0.5f - tall / 2,
                                 0.5f + part / 2, 0.5f + tall / 2,
                                 seen * (one.unlocked ? 1.0f : 0.45f));
    } else {
        const u32 back = one.unlocked ? MixColor(color_of(gfx::kSurface), gold, 0.22f)
                                      : color_of(gfx::kChip);
        FillRoundRectShaded(canvas_, ix, iy, kIcon, kIcon, 10,
                            seen_at(back, seen), seen_at(back, seen));
        if (one.unlocked)
            DrawIcon(canvas_, Icon::Star, ix + kIcon / 2, iy + kIcon / 2 + 1, 30,
                     seen_at(gold, seen));
    }
    if (!one.unlocked)
        padlock(canvas_, ix + kIcon / 2, iy + kIcon / 2, 26,
                seen_at(icon ? text : dim, seen * 0.9f));

    const float tx = x + kIcon + 16, right = x + w;
    const std::string score =
        one.score > 0 ? std::to_string(one.score) + " G" : "";
    const int score_w = wide(score, 16, true);
    say(score, right - score_w, y + 24, 16,
        seen_at(one.unlocked ? gold : dim, seen), true);
    const int room = static_cast<int>(right - tx) - 4;
    say(lines(hidden ? std::string(tr("Secret achievement")) : one.name, 18,
              room - score_w - 12, 1)
            .front(),
        tx, y + 24, 18, seen_at(text, seen * (one.unlocked ? 1.0f : 0.85f)));

    std::string known;
    if (one.unlocked) known = one.date.empty() ? "" : pretty_date(one.date);
    if (one.rarity > 0) {
        char number[16];
        std::snprintf(number, sizeof(number),
                      one.rarity < 10 ? "%.1f" : "%.0f", one.rarity);
        if (ui_language() != 0)  // all the others write it with a comma
            std::replace(number, number + std::strlen(number), '.', ',');
        known += (known.empty() ? "" : "  ·  ") +
                 trf("{} % of players have it", number);
    }
    const bool bar = !one.unlocked && one.percent > 0;
    const bool below = bar || !known.empty();
    float ty = y + 45;
    const std::string said =
        hidden ? std::string(tr("Keep playing to find out")) : one.description;
    if (!said.empty())
        for (const std::string& line : lines(said, 15, room, below ? 1 : 2)) {
            say(line, tx, ty, 15, seen_at(dim, seen));
            ty += 19;
        }
    if (bar) {
        const std::string much = std::to_string(one.percent) + " %";
        const float bw = 150;
        FillRoundRectShaded(canvas_, tx, ty - 8, bw, 6, 3,
                            seen_at(color_of(gfx::kChipEdge), seen),
                            seen_at(color_of(gfx::kChipEdge), seen));
        FillRoundRectShaded(canvas_, tx, ty - 8,
                            std::max(6.0f, bw * one.percent / 100), 6, 3,
                            seen_at(focus, seen), seen_at(focus, seen));
        say(much, tx + bw + 12, ty, 15, seen_at(focus, seen), true);
    } else if (below) {
        const bool rare = one.unlocked && one.rarity > 0 && one.rarity < 10;
        say(lines(known, 15, room, 1).front(), tx, ty, 15,
            seen_at(rare            ? gold
                    : one.unlocked ? focus
                                   : color_of(gfx::kFaint),
                    seen));
    }
}

// What can be pressed in the game, as keys. On Switch 1 nothing can be drawn
// over the video, so this is the place to learn it.
void LoadingScreen::draw_controls(float x, float y, float w, float seen) {
    struct Combo {
        std::vector<const char*> keys;
        const char* does;
    };
    static const Combo kCombos[] = {
        {{"−", "+"}, "Hold them to leave the game"},
        {{"ZL", "ZR", "▼"}, "Menu: volume, picture, buttons..."},
        {{"ZL", "ZR", "▲"}, "If the controller stops responding"},
        {{"ZL", "ZR", "−"}, "Picture and network figures"},
    };
    const u32 text = color_of(gfx::kText);
    for (const Combo& combo : kCombos) {
        float kx = x;
        for (const char* key : combo.keys) {
            const float kw = std::max(38.0f, wide(key, 17, true) + 20.0f);
            const u32 chip = seen_at(color_of(gfx::kChip), seen);
            const u32 edge = seen_at(color_of(gfx::kChipEdge), seen);
            FillRoundRectShaded(canvas_, kx, y, kw, 38, 9, edge, edge);
            FillRoundRectShaded(canvas_, kx + 1.5f, y + 1.5f, kw - 3, 33, 8, chip,
                                chip);
            say(key, kx + (kw - wide(key, 17, true)) / 2, y + 24, 17,
                seen_at(text, seen), true);
            kx += kw + 7;
        }
        const float tx = x + 158;
        const auto& said =
            lines(tr(combo.does), 17, static_cast<int>(x + w - tx), 2);
        float ty = y + (said.size() > 1 ? 15 : 25);
        for (const std::string& line : said) {
            say(line, tx, ty, 17, seen_at(color_of(gfx::kTextDim), seen));
            ty += 22;
        }
        y += 72;
    }
}

void LoadingScreen::draw_panel(const LoadingView& view, float dt) {
    const AchievementList* list =
        view.achievements && !view.achievements->all.empty()
            ? view.achievements.get()
            : nullptr;
    const size_t count = list ? list->all.size() : 0;
    const bool about = !view.description.empty() || !view.facts.empty();
    // First what matters most of them, then all, then the game, then the keys.
    const int listed =
        count ? 1 + (static_cast<int>(count) + kRows - 1) / kRows : 0;
    pages_ = listed + about + 1;
    if (known_ != count) {
        known_ = count;
        if (by_hand_ <= 0) page_ = 0, page_time_ = 0;
    }
    page_ = std::min(page_, pages_ - 1);
    page_time_ += dt;
    by_hand_ = std::max(0.0f, by_hand_ - dt);
    if (page_time_ > kPageTime && by_hand_ <= 0 && pages_ > 1)
        page_ = (page_ + 1) % pages_, page_time_ = 0;

    const u32 text = color_of(gfx::kText), dim = color_of(gfx::kTextDim);
    const u32 focus = color_of(gfx::kFocus);
    const float in = ease((time_ - 0.15f) / 0.7f);
    const float x0 = kPanelX + 50 * (1 - in);
    const u32 pane = seen_at(color_of(gfx::kSurface), 0.74f * in);
    FillGlass(canvas_, x0, kPanelY, kPanelWide, kPanelTall, 16, pane, pane,
              {24, 0, 0, seen_at(text, 0.20f * in), 1, 0.25f * in, 1});

    const float seen = in * ease(page_time_ / 0.45f);
    const float x = x0 + 24 + 14 * (1 - ease(page_time_ / 0.45f));
    const float w = kPanelWide - 48;
    auto heading = [&](const char* title) {
        say(title, x0 + 24, kPanelY + 42, 24, seen_at(text, in), true);
    };
    auto label = [&](const char* said, float y) {
        say(said, x, y, 15, seen_at(focus, seen), true);
    };

    if (page_ < listed) {
        heading(tr("Achievements"));
        say(view.achievements_line, x0 + 24, kPanelY + 64, 16, seen_at(dim, in));
        // How many of them, as a ring that fills when it appears.
        const float part = static_cast<float>(list->unlocked) / count;
        const float cx = x0 + kPanelWide - 52, cy = kPanelY + 42;
        FillDisc(canvas_, cx, cy, 28, seen_at(color_of(gfx::kChipEdge), in), 23);
        arc(canvas_, cx, cy, 25.5f, 5, part * ease((time_ - 0.4f) / 1.2f),
            seen_at(focus, in));
        const std::string share =
            std::to_string(static_cast<int>(part * 100)) + "%";
        say(share, cx - wide(share, 16, true) / 2.0f, cy + 6, 16,
            seen_at(text, in), true);

        float y = kPanelY + 82;
        if (page_ == 0) {
            const std::vector<const Achievement*> near = within_reach(
                *list, list->unlocked == 0 ? kRows : list->unlocked == 1 ? 3 : 2);
            if (!near.empty()) {
                label(tr("Within your reach"), y + 14);
                y += 16;
                for (const Achievement* one : near) {
                    draw_achievement(view, *one, x, y, w, seen);
                    y += kRowH;
                }
                y += 4;
            }
            const int last = std::min<int>(
                list->unlocked, kRows - static_cast<int>(near.size()));
            if (last > 0) {
                label(tr("The last you got"), y + 14);
                y += 16;
                for (int k = 0; k < last; ++k, y += kRowH)
                    draw_achievement(view, list->all[k], x, y, w, seen);
            }
        } else {
            const size_t first = static_cast<size_t>(page_ - 1) * kRows;
            y += 6;
            for (size_t k = first; k < std::min(count, first + kRows); ++k) {
                draw_achievement(view, list->all[k], x, y, w, seen);
                y += kRowH;
            }
        }
    } else if (about && page_ == listed) {
        heading(tr("About the game"));
        float y = kPanelY + 78;
        const int room = 13 - static_cast<int>(view.facts.size());
        if (!view.description.empty())
            for (const std::string& line :
                 lines(view.description, 17, static_cast<int>(w), room)) {
                say(line, x, y, 17, seen_at(dim, seen));
                y += 24;
            }
        y += 8;
        for (const std::string& fact : view.facts) {
            say(lines(fact, 16, static_cast<int>(w), 1).front(), x, y, 16,
                seen_at(focus, seen));
            y += 24;
        }
    } else {
        heading(tr("While you play"));
        draw_controls(x, kPanelY + 84, w, seen);
    }

    // Where we are among the pages.
    if (pages_ > 1) {
        const float gap = std::min(16.0f, (w - 20) / pages_);
        float dx = x0 + kPanelWide / 2 - gap * (pages_ - 1) / 2;
        for (int k = 0; k < pages_; ++k, dx += gap)
            FillDisc(canvas_, dx, kPanelY + kPanelTall - 13, k == page_ ? 4 : 3,
                     seen_at(k == page_ ? focus : color_of(gfx::kFaint), in));
    }
}

// ---- the connection ---------------------------------------------------------

void LoadingScreen::draw_steps(const LoadingView& view, float dt) {
    const u32 text = color_of(gfx::kText), dim = color_of(gfx::kTextDim);
    const u32 focus = color_of(gfx::kFocus), warn = color_of(gfx::kWarn);
    if (step_ != view.step) step_ = view.step, step_time_ = 0;
    step_time_ += dt;

    const int seconds = static_cast<int>(time_);
    std::string clock = clock_text(seconds);
    if (view.usual > 0)
        clock += "  ·  " + trf("it usually takes {}", clock_text(view.usual));
    const int clock_w = wide(clock, 17);
    say(clock, kRight - clock_w, 568, 17, dim);
    const std::string& said = view.wait.empty() ? view.status : view.wait;
    say(font_.Truncate(said, 22, static_cast<int>(kRight - kLeft) - clock_w - 30),
        kLeft, 568, 22, view.wait.empty() ? text : warn);

    const char* steps[kLoadingSteps] = {tr("Server"), tr("Connection"),
                                        tr("Encryption"), tr("Picture")};
    constexpr float kGap = 10, kY = 586, kH = 7;
    constexpr float kW = (kRight - kLeft - kGap * (kLoadingSteps - 1)) / kLoadingSteps;
    for (int k = 0; k < kLoadingSteps; ++k) {
        const float x = kLeft + k * (kW + kGap);
        // The one under way creeps on and never quite gets there: how long it
        // takes is the server's to say. The first is the long one.
        const float pace = k == 0 ? std::max(8.0f, view.usual * 0.6f) : 4.0f;
        const float to = k < view.step    ? 1.0f
                         : k == view.step ? 0.92f * (1 - std::exp(-step_time_ / pace))
                                          : 0.0f;
        done_[k] += (to - done_[k]) * std::min(1.0f, dt * 7);
        const u32 track = seen_at(color_of(gfx::kChipEdge), 0.85f);
        FillRoundRectShaded(canvas_, x, kY, kW, kH, kH / 2, track, track);
        const float fill = std::max(kH, kW * done_[k]);
        if (k <= view.step) {
            FillRoundRectShaded(canvas_, x, kY, fill, kH, kH / 2, focus, focus);
            if (k == view.step) {  // a gleam goes along it: it is alive
                const float at = std::fmod(time_ * 0.75f, 1.4f) * fill;
                const float a = std::max(x, x + at - 50), b = std::min(x + fill, x + at);
                if (b > a)
                    quad(canvas_, a, kY, b, kY + kH, seen_at(0xFFFFFFFFu, 0),
                         seen_at(0xFFFFFFFFu, 0.7f), seen_at(0xFFFFFFFFu, 0.7f),
                         seen_at(0xFFFFFFFFu, 0));
            }
        }
        float lx = x;
        if (k < view.step) {
            DrawIcon(canvas_, Icon::Check, lx + 7, kY + 25, 14, focus);
            lx += 22;
        }
        say(steps[k], lx, kY + 31, 16,
            k == view.step  ? text
            : k < view.step ? focus
                            : color_of(gfx::kFaint),
            k == view.step);
    }
}

void LoadingScreen::draw(gfx::Gfx& gfx, const LoadingView& view, float dt) {
    time_ += dt;
    font_.pixel = 0;
    font_.shadow = 0;
    BeginStage(gfx, true);
    draw_pictures(view, dt);
    draw_game(view);
    draw_panel(view, dt);
    draw_steps(view, dt);

    float right = kRight;
    for (const std::string& chip : view.chips) {
        const float w = wide(chip, 16) + 26.0f;
        const u32 back = seen_at(color_of(gfx::kSurface), 0.80f);
        FillRoundRectShaded(canvas_, right - w, 32, w, 32, 16, back, back);
        say(chip, right - w + 13, 54, 16, color_of(gfx::kTextDim));
        right -= w + 10;
    }
    EndStage();
    if (!view.boxed)  // no game, so no case: the app's own logo
        gfx.logo({252 - 170, 423 - 170 + static_cast<int>(8 * std::sin(time_ * 1.3f)),
                  340, 340},
                 static_cast<Uint8>(255 * ease(time_ / 0.7f)));
}

}  // namespace gnx
