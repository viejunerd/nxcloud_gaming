#include "play_overlay.hpp"

#include <algorithm>
#include <cmath>

#include "../core/i18n.hpp"

namespace gnx {

namespace {

using gfx::Color;
using layer::Icon;
using layer::icon_text;
using layer::Scene;

Color with_alpha(Color c, int alpha) {
    c.a = static_cast<Uint8>(alpha);
    return c;
}

// A style may paint its surfaces hardly seen; over a game they have to be.
Color solid(Color c, const Color& under) {
    const float a = c.a / 255.0f;
    auto mix = [a](Uint8 top, Uint8 low) {
        return static_cast<Uint8>(top * a + low * (1 - a) + 0.5f);
    };
    return {mix(c.r, under.r), mix(c.g, under.g), mix(c.b, under.b), 255};
}

constexpr Color kWhite{255, 255, 255, 255}, kBlack{0, 0, 0, 255};
constexpr Color kGold{240, 180, 60, 255};

std::string link_word(int link) {
    static const char* const kWords[4] = {"Very poor", "Poor", "Fair", "Good"};
    return tr(kWords[std::clamp(link, 0, 3)]);
}
Color link_color(int link) {
    return link >= 3 ? Color{90, 210, 110, 255}
           : link == 2 ? kGold
                       : Color{238, 110, 100, 255};
}

std::string link_text(const PlayView& view) {
    return link_word(view.link) +
           (view.ping > 0 ? "  " + std::to_string(view.ping) + " ms"
                          : std::string());
}

Color ping_color(int ping, const gfx::Palette& c) {
    const int level = ping_level(ping);
    return level >= 3 ? c.focus : link_color(level);
}

float letters(const std::string& text) {
    return static_cast<float>(
        std::count_if(text.begin(), text.end(),
                      [](char c) { return (c & 0xC0) != 0x80; }));
}

void bar(Scene& scene, float x, float y, float w, float h, int percent,
         Color back, Color front) {
    scene.box(x, y, w, h, back, h / 2);
    const float done = w * std::clamp(percent, 0, 100) / 100;
    if (done > 0) scene.box(x, y, std::max(done, h), h, front, h / 2);
}

// An achievement's picture, or a cup while there is none.
void achievement_picture(Scene& scene, const AchievementView& one, float x,
                         float y, float size, Color back, Color sign) {
    if (one.picture) {
        scene.image(one.picture, x, y, size, size, size * 0.18f);
        return;
    }
    scene.box(x, y, size, size, back, size * 0.18f);
    scene.sign(Icon::Trophy, x + size * 0.2f, y + size * 0.2f, size * 0.6f,
               sign);
}

std::string battery_text(const PlayView& view) {
    return icon_text(view.charging ? Icon::Charging : Icon::Battery) +
           std::to_string(view.battery) + " %";
}

// ---- over the video ------------------------------------------------------------

void widgets(Scene& scene, const PlayView& view) {
    static constexpr int kBack[3] = {70, 130, 200}, kInk[3] = {190, 230, 255};
    const int strength = std::clamp(view.strength, 0, 2);
    const Color back = with_alpha(kBlack, kBack[strength]);
    const Color ink = with_alpha(kWhite, kInk[strength]);
    const bool right = view.corner == 0 || view.corner == 2;
    const bool top = view.corner < 2;
    const float x = right ? 1920 - 28 : 28;
    float y = top ? 24 : 1080 - 24 - 48;

    std::string text;
    auto add = [&text](const std::string& one) {
        if (!text.empty()) text += "   ";
        text += one;
    };
    if (view.show_clock) add(icon_text(Icon::Clock) + view.clock);
    if (view.show_battery && view.battery >= 0) add(battery_text(view));
    if (view.show_time) add(icon_text(Icon::Timer) + view.session);
    if (view.show_link) add(icon_text(Icon::Signal) + link_text(view));
    if (view.show_data && !view.data.empty())
        add(icon_text(Icon::Data) + view.data);
    if (!text.empty()) {
        scene.chip(text, x, y, 48, 24, ink, back, right ? 'r' : 'l').extra = 18;
        y += top ? 58 : -(58 + 26);
    } else if (!top) {
        y -= 26;
    }
    if (!view.show_pinned || !view.has_pinned) return;
    constexpr float kW = 430, kH = 74;
    const float left = right ? x - kW : x;
    scene.box(left, y, kW, kH, back, 16);
    achievement_picture(scene, view.pinned, left + 11, y + 11, 52,
                        with_alpha(kWhite, 30), ink);
    const bool counts = view.pinned.percent > 0 && !view.pinned.unlocked;
    scene.text(view.pinned.name, left + 76, y + (counts ? 10 : 22), kW - 92, 24,
               ink);
    if (counts) {
        scene.text(std::to_string(view.pinned.percent) + " %", left + 76, y + 40,
                   kW - 92, 20, ink, 'r');
        bar(scene, left + 76, y + 50, kW - 92 - 70, 8, view.pinned.percent,
            with_alpha(kWhite, 50), with_alpha({90, 210, 110, 255}, ink.a));
    }
}

void stats(Scene& scene, const PlayView& view) {
    if (view.stats.empty()) return;
    const int lines =
        1 + static_cast<int>(
                std::count(view.stats.begin(), view.stats.end(), '\n'));
    const float x = view.panel ? 60 : 24, y = view.panel ? 60 : 24;
    scene.box(x, y, 480, 24.0f + lines * 34, with_alpha(kBlack, 150), 14);
    scene.text(view.stats, x + 18, y + 10, 0, 24, kWhite).lines = lines;
}

// ---- around it -----------------------------------------------------------------

void panel(Scene& scene, const PlayView& view, const gfx::Palette& c) {
    const Color base = with_alpha(c.bg, 255);
    if (view.backdrop) {
        scene.image(view.backdrop, 0, 0, 1920, 1080);
        scene.box(0, 0, 1920, 1080, with_alpha(base, 150)).color2 =
            with_alpha(base, 225);
    } else {
        scene.box(0, 0, 1920, 1080, solid(c.surface_hi, base)).color2 = base;
    }
    const VideoPlace& v = kPanelVideo;
    scene.frame(v.x - 3, v.y - 3, v.w + 6, v.h + 6, with_alpha(c.focus, 200), 23,
                3);
    scene.hole(v.x, v.y, v.w, v.h, 20);

    const Color card = with_alpha(solid(c.surface, base), 225);
    const Color faint = with_alpha(c.text, 36);
    constexpr float kX = 1512, kW = 368, kPad = 22;

    // The game
    scene.box(kX, 40, kW, 176, card, 20);
    const float at = view.cover ? kX + kPad + 100 + 18 : kX + kPad;
    const float room = kX + kW - kPad - at;
    if (view.cover) scene.image(view.cover, kX + kPad, 58, 94, 141, 12);
    scene.text(view.title, at, 62, room, 28, c.text, 'l', true).lines = 2;
    scene.text(view.source, at, 138, room, 20, c.text_dim);
    scene.text(icon_text(Icon::Timer) + view.session, at, 168, room, 24, c.focus);

    // Its achievements
    float y = 232;
    const float bottom = 850;
    scene.box(kX, y, kW, bottom - y, card, 20);
    if (view.has_achievements && view.achievements > 0) {
        const float cx = kX + kPad + 44, cy = y + kPad + 44;
        const float part =
            static_cast<float>(view.unlocked) / view.achievements;
        scene.arc(cx, cy, 34, 44, 0, 360, faint);
        scene.arc(cx, cy, 34, 44, 0, 360 * part, c.focus);
        scene.text(std::to_string(static_cast<int>(part * 100)) + "%", cx - 44,
                   cy - 14, 88, 20, c.text, 'c', true);
        scene.text(std::to_string(view.unlocked) + " / " +
                       std::to_string(view.achievements),
                   cx + 60, cy - 36, 200, 32, c.text, 'l', true);
        scene.text(std::to_string(view.score) + " / " +
                       std::to_string(view.max_score) + " G",
                   cx + 60, cy + 6, 200, 24, kGold);
        y = cy + 62;
        int shown = 0;
        auto one_of = [&](const AchievementView& one, bool pinned) {
            constexpr float kH = 100;
            if (y + kH > bottom - 8) return;
            if (shown++) scene.box(kX + kPad, y - 1, kW - 2 * kPad, 1, faint);
            achievement_picture(scene, one, kX + kPad, y + 16, 64, faint,
                                c.text_dim);
            const float tx = kX + kPad + 80, tw = kW - 2 * kPad - 80;
            scene.text((pinned ? icon_text(Icon::Pin) : "") + one.name, tx,
                       y + 14, tw, 24, pinned ? c.focus : c.text);
            if (one.percent > 0) {
                bar(scene, tx, y + 62, tw - 62, 8, one.percent, faint, c.focus);
                scene.text(std::to_string(one.percent) + " %", tx, y + 52, tw, 20,
                           c.text_dim, 'r');
            } else {
                scene.text(one.about, tx, y + 48, tw, 20, c.text_dim);
            }
            y += kH;
        };
        if (view.has_pinned) one_of(view.pinned, true);
        for (const AchievementView& one : view.next) one_of(one, false);
        if (shown == 0)
            scene.text(tr("You have them all"), kX + kPad, y + 20,
                       kW - 2 * kPad, 24, c.text_dim, 'c');
    } else {
        scene.sign(Icon::Trophy, kX + kW / 2 - 40, y + 190, 80,
                   with_alpha(c.text, 70));
        scene.text(tr("No achievements to show"), kX + kPad, y + 290,
                   kW - 2 * kPad, 24, c.text_dim, 'c')
            .lines = 2;
    }

    // Below: the time, and how everything goes
    constexpr float kY = 874, kH = 166;
    scene.box(40, kY, 1840, kH, card, 20);
    scene.text(view.clock, 40 + 34, kY + 22, 0, 92, c.text, 'l', true);
    struct Figure {
        Icon icon;
        const char* name;
        std::string value;
        Color color;
    };
    std::vector<Figure> figures;
    figures.push_back({Icon::Timer, "Playing for", view.session, c.text});
    if (!view.total.empty())
        figures.push_back({Icon::Gamepad, "In all", view.total, c.text});
    if (view.battery >= 0)
        figures.push_back({view.charging ? Icon::Charging : Icon::Battery,
                           "Battery", std::to_string(view.battery) + " %",
                           view.battery <= 15 && !view.charging
                               ? Color{238, 110, 100, 255}
                               : c.text});
    figures.push_back({Icon::Signal, "Connection", link_text(view),
                       view.link >= 3 ? c.text : link_color(view.link)});
    float x = 400;
    const float step = (1840.0f + 40 - 30 - x) / figures.size();
    for (const Figure& one : figures) {
        scene.box(x - 24, kY + 34, 2, kH - 68, faint);
        scene.sign(one.icon, x, kY + 40, 36, c.focus);
        scene.text(tr(one.name), x + 50, kY + 43, step - 80, 24, c.text_dim);
        scene.text(one.value, x, kY + 82, step - 40, 38, one.color, 'l', true);
        x += step;
    }
    if (!view.panel_hint.empty())
        scene.text(view.panel_hint, 40, 1046, 1840, 20, with_alpha(c.text, 150),
                   'c');
}

// ---- the menu ------------------------------------------------------------------

// Figures in two columns, and the last minute of pings below.
void link(Scene& scene, const LinkView& view, const gfx::Palette& c, float x,
          float y, float w) {
    const Color faint = with_alpha(c.text, 26);
    constexpr float kGap = 12, kCardH = 78;
    const float card_w = (w - kGap) / 2;
    const int count = static_cast<int>(view.figures.size());
    for (int i = 0; i < count; ++i) {
        const LinkView::Figure& one = view.figures[i];
        const float left = x + (i % 2) * (card_w + kGap);
        const float top = y + (i / 2) * (kCardH + kGap);
        scene.box(left, top, card_w, kCardH, faint, 14);
        scene.text(one.name, left + 18, top + 9, card_w - 36, 20, c.text_dim);
        scene.text(one.value, left + 18, top + 34, card_w - 36, 28,
                   one.level >= 3 ? c.text : link_color(one.level), 'l', true);
    }
    y += (count + 1) / 2 * (kCardH + kGap) + 4;

    constexpr float kH = 168, kBars = 108;
    scene.box(x, y, w, kH, faint, 14);
    scene.text(tr("Ping in the last minute"), x + 18, y + 10, w - 36, 20,
               c.text_dim);
    int most = 0;
    for (int ping : view.pings) most = std::max(most, ping);
    if (most == 0) return;
    // Not to make a drama of 20 ms that become 25.
    const float full = static_cast<float>(std::max(most, 60));
    scene.text(trf("up to {} ms", std::to_string(most)), x + 18, y + 10, w - 36,
               20, c.text_dim, 'r');
    const float step = (w - 36) / kPingsKept;
    const int shown = std::min<int>(kPingsKept, view.pings.size());
    for (int i = 0; i < shown; ++i) {
        const int ping = view.pings[view.pings.size() - shown + i];
        if (ping <= 0) continue;
        const float h = std::max(4.0f, kBars * ping / full);
        scene.box(x + 18 + (kPingsKept - shown + i) * step, y + kH - 16 - h,
                  step - 3, h, ping_color(ping, c), 3);
    }
}

void menu(Scene& scene, const PlayView& view, const gfx::Palette& c,
          std::vector<OverlayHit>* hits) {
    const Color base = with_alpha(c.bg, 255);
    constexpr float kX = 36, kY = 36, kW = 760, kH = 1008, kPad = 32;
    constexpr float kIn = kX + kPad, kRoom = kW - 2 * kPad;
    const Color faint = with_alpha(c.text, 30);
    // The game goes a little darker behind it, less the further it is.
    scene.box(0, 0, 1920, 1080, with_alpha(kBlack, 90));
    scene.box(kX, kY, kW, kH, with_alpha(solid(c.surface, base), 240), 30).color2 =
        with_alpha(base, 248);
    scene.frame(kX, kY, kW, kH, with_alpha(c.focus, 90), 30, 2);

    // The game
    float at = kIn;
    if (view.cover) {
        scene.image(view.cover, kIn, kY + 28, 96, 144, 12);
        at += 96 + 24;
    }
    const float room = kX + kW - kPad - at;
    scene.text(view.title, at, kY + 30, room, 38, c.text, 'l', true);
    scene.text(view.source, at, kY + 84, room, 24, c.text_dim);
    std::string line = icon_text(Icon::Clock) + view.clock;
    if (view.battery >= 0) line += "   " + battery_text(view);
    line += "   " + icon_text(Icon::Timer) + view.session;
    scene.text(line, at, kY + 128, room, 28, c.text);

    // The tabs
    const float tabs_y = kY + 196;
    const int count = static_cast<int>(view.tabs.size());
    const float tab_w = kRoom / std::max(1, count);
    scene.box(kIn, tabs_y, kRoom, 62, faint, 20);
    for (int i = 0; i < count; ++i) {
        const float x = kIn + i * tab_w;
        const bool on = i == view.tab;
        if (on) scene.box(x + 4, tabs_y + 4, tab_w - 8, 54, c.accent, 16);
        scene.sign(view.tabs[i].first, x + tab_w / 2 - 18, tabs_y + 13, 36,
                   on ? c.on_accent : c.text_dim);
        if (hits)
            hits->push_back({OverlayHit::Tab,
                             {static_cast<int>(x), static_cast<int>(tabs_y),
                              static_cast<int>(tab_w), 62},
                             i});
    }
    if (view.tab >= 0 && view.tab < count)
        scene.text(view.tabs[view.tab].second, kIn, tabs_y + 76, kRoom, 28,
                   c.focus, 'l', true);

    if (view.link_tab) {
        link(scene, view.link_view, c, kIn, tabs_y + 124, kRoom);
        scene.box(kIn, kY + kH - 142, kRoom, 1, faint);
        scene.text(view.link_view.about, kIn, kY + kH - 128, kRoom, 24,
                   c.text_dim)
            .lines = 2;
        scene.text("L R  " + std::string(tr("Section")) + "      B  " +
                       tr("Back to the game"),
                   kIn, kY + kH - 50, kRoom, 24, c.text, 'c');
        return;
    }

    // The rows
    const int rows = static_cast<int>(view.rows.size());
    const int first = first_menu_row(view.row, rows);
    constexpr float kRowH = 76;
    float y = tabs_y + 122;
    if (rows > kMenuRowsShown) {
        scene.text(std::to_string(view.row + 1) + " / " + std::to_string(rows),
                   kIn, tabs_y + 80, kRoom, 24, c.text_dim, 'r');
    }
    for (int i = first; i < std::min(rows, first + kMenuRowsShown); ++i) {
        const MenuRowView& row = view.rows[i];
        const bool on = i == view.row;
        if (on) {
            scene.box(kIn - 10, y, kRoom + 20, kRowH - 6,
                      with_alpha(solid(c.surface_hi, base), 255), 16);
            scene.frame(kIn - 10, y, kRoom + 20, kRowH - 6, c.focus, 16, 3);
        }
        const Color ink = on ? c.text : with_alpha(c.text, 215);
        float x = kIn + 10;
        if (row.picture) {
            scene.image(row.picture, x, y + 8, 54, 54, 10);
            x += 72;
        } else if (row.icon != Icon::None) {
            scene.sign(row.icon, x, y + 17, 36, on ? c.focus : c.text_dim);
            x += 56;
        }
        const float end = kIn + kRoom - 10;
        if (!row.value.empty()) {
            // The value has the right of the row, and the label what is left.
            const float value_w =
                std::clamp(100 + 17 * letters(row.value), (end - x) * 0.25f,
                           std::max((end - x) * 0.4f,
                                    end - x - 30 - 15 * letters(row.label)));
            scene.text(on ? "‹  " + row.value + "  ›" : row.value, end - value_w,
                       y + 16, value_w, 28, on ? c.focus : c.text_dim, 'r', on);
            scene.text(row.label, x, y + 16, end - value_w - 16 - x, 28, ink);
        } else if (row.percent >= 0) {
            scene.text((row.marked ? icon_text(Icon::Pin) : "") + row.label, x,
                       y + 5, end - x, 28, row.marked ? c.focus : ink);
            bar(scene, x, y + 46, end - x - 80, 8, row.percent, faint, c.focus);
            scene.text(std::to_string(row.percent) + " %", end - 90, y + 36, 90,
                       20, c.text_dim, 'r');
        } else {
            scene.text((row.marked ? icon_text(Icon::Pin) : "") + row.label, x,
                       y + 16, end - x, 28, row.marked ? c.focus : ink);
        }
        if (hits) {
            const SDL_Rect place = {static_cast<int>(kIn - 10),
                                    static_cast<int>(y),
                                    static_cast<int>(kRoom + 20),
                                    static_cast<int>(kRowH)};
            hits->push_back({OverlayHit::Row, place, i});
            if (!row.value.empty())
                hits->push_back({OverlayHit::Row,
                                 {place.x + place.w * 52 / 100, place.y,
                                  place.w * 22 / 100, place.h},
                                 i, -1});
        }
        y += kRowH;
    }
    if (rows == 0)
        scene.text(view.empty, kIn, y + 60, kRoom, 28, c.text_dim, 'c').lines = 3;

    // About the chosen one, and the keys
    const float foot = kY + kH - 142;
    scene.box(kIn, foot, kRoom, 1, faint);
    if (rows > 0)
        scene.text(view.rows[std::clamp(view.row, 0, rows - 1)].help, kIn,
                   foot + 14, kRoom, 24, c.text_dim)
            .lines = 2;
    std::string keys = "L R  " + std::string(tr("Section"));
    for (const auto& [key, what] : view.keys) keys += "      " + key + "  " + what;
    if (view.keys.empty())
        keys += "      A  " + std::string(tr("Choose")) + "      B  " +
                tr("Back to the game");
    scene.text(keys, kIn, kY + kH - 50, kRoom, 24, c.text, 'c');
}

// ---- the wheel -----------------------------------------------------------------

void wheel(Scene& scene, const PlayView& view, const gfx::Palette& c,
           std::vector<OverlayHit>* hits) {
    const Color base = with_alpha(c.bg, 255);
    const int count = static_cast<int>(view.choices.size());
    if (count < 1) return;
    constexpr float kCx = 960, kCy = 540, kInner = 172, kOuter = 372;
    scene.box(0, 0, 1920, 1080, with_alpha(kBlack, 70));
    const float each = 360.0f / count;
    for (int i = 0; i < count; ++i) {
        const bool on = i == view.choice;
        const float middle = each * i;
        scene.arc(kCx, kCy, kInner, kOuter + (on ? 14 : 0), middle - each / 2 + 1,
                  middle + each / 2 - 1,
                  on ? with_alpha(c.accent, 245)
                     : with_alpha(solid(c.surface, base), 225));
        const float angle = middle * 3.14159265f / 180;
        const float far = (kInner + kOuter) / 2;
        const float x = kCx + far * std::sin(angle), y = kCy - far * std::cos(angle);
        scene.sign(view.choices[i].icon, x - 34, y - 34, 68,
                   on ? c.on_accent : c.text);
        if (hits)
            hits->push_back({OverlayHit::Wheel,
                             {static_cast<int>(x) - 80, static_cast<int>(y) - 80,
                              160, 160},
                             i});
    }
    scene.arc(kCx, kCy, 0, kInner - 8, 0, 360,
              with_alpha(solid(c.surface, base), 240));
    const std::string label = view.choice >= 0 && view.choice < count
                                  ? view.choices[view.choice].label
                                  : std::string(tr("Point with the right stick"));
    auto& text = scene.text(label, kCx - 140, kCy - 56, 280, 32,
                            view.choice >= 0 ? c.text : c.text_dim, 'c',
                            view.choice >= 0);
    text.lines = 3;
    if (view.choice >= 0)
        scene.text(tr("Let go to do it"), kCx - 130, kCy + 62, 260, 20, c.text_dim,
                   'c');
}

// ---- something for the phone ----------------------------------------------------

void code_card(Scene& scene, const CodeView& view, const gfx::Palette& c) {
    if (!view.code) return;
    const Color base = with_alpha(c.bg, 255);
    const float side = static_cast<float>(view.code->w);
    const float w = std::max(side + 120, 720.0f), h = side + 296;
    const float x = (1920 - w) / 2, y = (1080 - h) / 2;
    scene.box(0, 0, 1920, 1080, with_alpha(kBlack, 150));
    scene.box(x, y, w, h, with_alpha(solid(c.surface, base), 250), 30).color2 =
        base;
    scene.frame(x, y, w, h, with_alpha(c.focus, 160), 30, 3);
    scene.text(view.title, x + 40, y + 30, w - 80, 32, c.text, 'c', true);
    scene.text(view.line, x + 40, y + 78, w - 80, 24, c.focus, 'c').lines = 2;
    scene.image(view.code, x + (w - side) / 2, y + 152, side, side);
    scene.text(view.hint, x + 40, y + h - 124, w - 80, 24, c.text_dim, 'c')
        .lines = 2;
    scene.text("B  " + std::string(tr("Close")), x + 40, y + h - 50, w - 80, 24,
               c.text, 'c');
}

// ---- notices -------------------------------------------------------------------

void notices(Scene& scene, const PlayView& view) {
    if (!view.notice.empty())
        scene.chip(icon_text(Icon::Signal) + view.notice, 960, 30, 60, 28, kGold,
                   with_alpha(kBlack, 205), 'c');
    if (!view.note.empty())
        scene.chip((view.note_icon == Icon::None ? std::string()
                                                 : icon_text(view.note_icon)) +
                       view.note,
                   view.panel ? kPanelVideo.x + kPanelVideo.w / 2 : 960,
                   view.panel ? 760 : 970, 66, 28, kWhite,
                   with_alpha(kBlack, 215), 'c');
    if (!view.toast) return;
    constexpr float kW = 720, kH = 132, kX = (1920 - kW) / 2;
    const float y = view.notice.empty() ? 36 : 106;
    scene.box(kX, y, kW, kH, {16, 20, 16, 240}, kH / 2);
    scene.frame(kX, y, kW, kH, {47, 191, 47, 255}, kH / 2, 3);
    scene.arc(kX + kH / 2, y + kH / 2, 0, kH / 2 - 12, 0, 360, {16, 124, 16, 255});
    if (view.won.picture)
        scene.image(view.won.picture, kX + 14, y + 14, kH - 28, kH - 28,
                    (kH - 28) / 2);
    else
        scene.sign(Icon::Trophy, kX + kH / 2 - 32, y + kH / 2 - 32, 64, kWhite);
    const float at = kX + kH + 14, room = kW - kH - 14 - 48;
    scene.text(tr("Achievement unlocked"), at, y + 24, room, 24,
               {120, 220, 130, 255});
    scene.text(view.won.name, at, y + 58, room - (view.won.score ? 120 : 0), 32,
               kWhite, 'l', true);
    if (view.won.score > 0)
        scene.text("+" + std::to_string(view.won.score) + " G", at, y + 58, room, 32,
                   kGold, 'r', true);
}

}  // namespace

int ping_level(int ms) {
    return ms < 60 ? 3 : ms < 110 ? 2 : ms < 180 ? 1 : 0;
}

int first_menu_row(int row, int count) {
    return std::clamp(row - kMenuRowsShown / 2, 0,
                      std::max(0, count - kMenuRowsShown));
}

int wheel_choice(float x, float y, int count) {
    if (count < 1 || std::hypot(x, y) < 0.5f) return -1;
    float turn = std::atan2(x, -y) / (2 * 3.14159265f);  // 0 up, clockwise
    if (turn < 0) turn += 1;
    return static_cast<int>(turn * count + 0.5f) % count;
}

layer::Scene play_scene(const PlayView& view, const gfx::Palette& style,
                        std::vector<OverlayHit>* hits) {
    Scene scene;
    if (hits) hits->clear();
    if (view.panel) panel(scene, view, style);
    else widgets(scene, view);
    stats(scene, view);
    if (view.wheel) wheel(scene, view, style, hits);
    else if (view.menu) menu(scene, view, style, hits);
    code_card(scene, view.code, style);
    notices(scene, view);
    return scene;
}

}  // namespace gnx
