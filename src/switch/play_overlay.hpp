// What is seen over a game, or around it: the menu, the wheel of shortcuts, the
// widgets, the panel and the notices. Here it is only laid out; main.cpp says
// what there is in it, and layer.cpp paints it.
#pragma once

#include <string>
#include <vector>

#include "gfx.hpp"
#include "layer.hpp"

namespace gnx {

// Where the video is, of a screen of 1920 x 1080.
struct VideoPlace {
    float x = 0, y = 0, w = 1920, h = 1080;
    bool operator==(const VideoPlace& o) const {
        return x == o.x && y == o.y && w == o.w && h == o.h;
    }
};
constexpr VideoPlace kPanelVideo{40, 40, 1440, 810};

// Something of it that a tap or the pointer reaches.
struct OverlayHit {
    enum What { Tab, Row, Wheel } what;
    SDL_Rect rect;
    int index;
    int step = 0;  // -1: the ‹ of the row
};

struct AchievementView {
    std::string name, about;
    int percent = 0;  // of the way there; 0 for those that don't count
    int score = 0;
    bool unlocked = false;
    layer::PicturePtr picture;  // null while it is not here
};

struct MenuRowView {
    layer::Icon icon = layer::Icon::None;
    layer::PicturePtr picture;  // instead of the icon
    std::string label;
    std::string value;   // between ‹ and ›; empty for one that only does
    std::string help;    // about it, below, while it is chosen
    int percent = -1;    // a bar of how far it is; -1: none
    bool marked = false;
};

struct WheelView {
    layer::Icon icon = layer::Icon::None;
    std::string label;
};

// How the connection goes: figures, and a minute of pings.
struct LinkView {
    struct Figure {
        std::string name, value;
        int level = 3;  // as PlayView::link: what is not well is seen
    };
    std::vector<Figure> figures;  // in two columns
    std::vector<int> pings;       // one a second, the last one now; 0: none
    std::string about;
};

// A card with something to be read by a phone.
struct CodeView {
    layer::PicturePtr code;  // drawn at its own size
    std::string title, line, hint;
};

struct PlayView {
    // The game and the moment
    std::string title, source;  // "xCloud  ·  1440p"
    layer::PicturePtr cover, backdrop;
    std::string clock, session, total;
    int battery = -1;  // -1: not known
    bool charging = false;
    int link = 3;      // from 0, awful, to 3, good
    int ping = 0;      // in ms; 0: not known
    std::string data;  // how much has come, "1.2 GB"

    // Widgets
    bool show_clock = false, show_battery = false, show_time = false,
         show_link = false, show_data = false, show_pinned = false;
    int corner = 0;    // 0 top right, 1 top left, 2 bottom right, 3 bottom left
    int strength = 1;  // how solid they are: 0, 1, 2
    bool has_pinned = false;
    AchievementView pinned;

    // The panel around the game
    bool panel = false;
    bool has_achievements = false;
    int unlocked = 0, achievements = 0, score = 0, max_score = 0;
    std::vector<AchievementView> next;  // the nearest ones
    std::string panel_hint;             // how to take it away

    // The menu
    bool menu = false;
    std::vector<std::pair<layer::Icon, std::string>> tabs;
    int tab = 0;
    std::vector<MenuRowView> rows;
    int row = 0;
    std::string empty;  // said when there are no rows
    std::vector<std::pair<std::string, std::string>> keys;  // not the usual ones
    bool link_tab = false;  // these instead of the rows
    LinkView link_view;
    CodeView code;          // over the menu, while there is one

    // The wheel
    bool wheel = false;
    std::vector<WheelView> choices;  // the first one, at the top
    int choice = -1;

    // Notices
    std::string notice;  // the connection, at the top
    std::string note;    // what was just done
    layer::Icon note_icon = layer::Icon::None;
    bool toast = false;  // an achievement just got
    AchievementView won;
    std::string stats;   // lines for who wants the figures
};

// `style`: the colours of the app's style, for what has its own background.
// What goes over the video as it is has white on black always. `hits`, for
// what can be reached, may be null.
layer::Scene play_scene(const PlayView& view, const gfx::Palette& style,
                        std::vector<OverlayHit>* hits);

// How good a ping is for playing, from 0 to 3.
int ping_level(int ms);
constexpr int kPingsKept = 60;

// Rows of the menu on screen, and the first of them with `row` chosen.
constexpr int kMenuRowsShown = 7;
int first_menu_row(int row, int count);

// The choice of the wheel the stick points at; -1: near the centre.
int wheel_choice(float x, float y, int count);

}  // namespace gnx
