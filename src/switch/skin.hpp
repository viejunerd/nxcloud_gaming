// SPDX-License-Identifier: GPL-2.0-or-later

// The library's styles: which one is in use, how the user changed its look, and drawing the library as it says. The styles
// and their engine (styles/) are nx2-flow's; this is what nx2-flow's menu/source/app.cpp does with them, for this app's games,
// tabs and buttons.
//
// "Classic" is this app's own grid, drawn by main.cpp: here it is only a name and a look (its colours).
#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "gfx.hpp"
#include "styles/style.h"

namespace gnx {

// One frame's presses, for the two style screens.
struct SkinInput {
    bool up = false, down = false, left = false, right = false;
    bool a = false, b = false, x = false, y = false;
};

// What the library is showing.
struct SkinView {
    std::string key;  // changes whenever the list below is another one
    int count = 0;
    int selected = 0;
    std::vector<std::string> tabs;
    int tab = 0;
    std::string counter;      // top right, after "3 of 120"
    std::string empty_title;  // said when count is 0
    std::string empty_text;
    int battery = -1;         // percent; -1 unknown
    float spin = 0;           // the selected case turned by hand, -1..1
    const SwitchFrontend::Ui::Image* hero = nullptr;  // its wide picture
    // A game as the shelf shows it. `height` in pixels of the screen, for
    // choosing which of its pictures to ask for, and how large: its cover's and
    // its square icon's, 0 for one that is not going to be seen.
    std::function<SwitchFrontend::Ui::ShelfItem(int index, float cover,
                                                float icon)> item;
    // Something about a game: title, publisher, kind, added, released, ...
    std::function<std::string(int index, const std::string& field)> fact;
};

class Skin {
public:
    // Something on screen that a tap reaches: a game, or a button's action.
    struct Hit {
        float x0, y0, x1, y1;
        int game = -1;
        std::string action;
        int place = 0;  // the game's, which an endless shelf counts on
    };

    // Reads the styles (built in, then the user's) and the saved choices.
    // `home` is the app's folder on the card: styles/ is in it.
    void load(const std::string& home);

    bool classic() const { return current_ == 0; }
    const std::string& name() const { return styles_[current_].name; }
    const std::string& about() const { return styles_[current_].description; }
    int place() const { return current_; }
    int count() const { return static_cast<int>(styles_.size()); }
    void step(int direction);   // next style in the cycle
    void refresh_palette();     // the app's colours, from the style in use
    static void plain_palette();  // ... the app's own, over a video

    void draw(gfx::Gfx& gfx, const SkinView& view, float dt);
    void notice(std::string text, float seconds = 2.2f);  // shown for a moment
    bool noticing() const { return notice_left_ > 0; }
    void draw_notice(gfx::Gfx& gfx, float dt);

    // Moves the selection as the style is laid out. False: it did not move.
    bool move(int dx, int dy, int count, int& selected);
    void page(int direction, int count, int& selected);
    void select(const Hit& hit, int count, int& selected);
    bool paged() const { return styles_[current_].arrange; }
    bool vertical() const { return styles_[current_].navigation == "vertical"; }
    bool shows_tabs() const { return classic() || styles_[current_].show_header; }
    bool wants_hero() const;  // the style puts the game's picture behind it
    void flip() { flipped_ = !flipped_; }
    const Hit* hit(int x, int y) const;  // what is drawn there (1920x1080)

    // The screens: the style list, and the look of the one in use. Both are
    // a panel beside the library. They return false once left.
    void open_styles();
    void open_look();
    bool on_style_row() const { return look_cursor_ == 0; }  // A: the list
    bool update_styles(const SkinInput& input);
    bool update_look(const SkinInput& input,
                     const std::function<std::string(const std::string&)>& ask);
    void draw_styles(gfx::Gfx& gfx);
    void draw_look(gfx::Gfx& gfx);
    // A tap on either panel: the row it chose is under the cursor. False when
    // it was outside.
    bool tap_panel(int x, int y);
    bool panel_row(int x, int y, SDL_Rect* row) const;  // the one there
    int panel_cursor() const { return panel_cursor_ ? *panel_cursor_ : 0; }

    void drop_textures();  // before the renderer is destroyed

private:
    struct Row {
        int id = 0;
        std::string label, value, help;
        bool arrows = true;
    };

    Flow::Style& style() { return styles_[current_]; }
    const Flow::StyleLook* look_of(const std::string& id) const;
    int find(const std::string& id) const;
    void read_styles();
    void use(int index);
    void failed(const std::string& error);
    void save() const;
    void set_look(const Flow::StyleLook& look);
    bool loops(int count) const;
    bool draw_games(const SkinView& view, const SwitchFrontend::Ui::ShelfView& shelf);
    void draw_frame(const SkinView& view);
    std::string words(const std::string& text, const SkinView& view) const;
    std::vector<Row> look_rows() const;
    void draw_panel(gfx::Gfx& gfx, const std::string& title, const std::string& subtitle,
                    const std::vector<Row>& rows, int cursor, int& first,
                    const std::vector<std::pair<std::string, std::string>>& hints);

    std::vector<Flow::Style> styles_;
    int current_ = 0;
    std::set<std::string> off_;  // styles left out of the stick's cycle
    std::map<std::string, Flow::StyleLook> looks_;
    bool reflections_ = true, floating_ = true, cases_ = true;
    Flow::StyleScript script_;
    std::vector<Flow::LayoutItem> items_;
    int slow_ = 0;       // frames in a row whose layout took too long
    bool glass_ = false;  // a pane was drawn last frame

    std::string key_;
    float position_ = 0, page_ = 0, flip_ = 0, time_ = 0, spin_ = 0;
    int lap_ = 0;  // times round an endless shelf
    bool flipped_ = false;

    SwitchFrontend::Ui::Canvas canvas_;
    SwitchFrontend::Ui::Font font_;
    std::vector<Hit> hits_;
    std::string notice_;
    float notice_left_ = 0;

    int styles_cursor_ = 0, styles_first_ = 0, styles_was_ = 0;
    int look_cursor_ = 0, look_first_ = 0;
    int panel_first_ = 0, panel_rows_ = 0;  // as last drawn, for taps
    int* panel_cursor_ = nullptr;
};

}  // namespace gnx
