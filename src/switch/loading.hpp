// What is on screen from pressing Play until the game's picture arrives: the
// game's own pictures behind, its case, the player's achievements in it and how
// far along the connection is.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../core/achievements.hpp"
#include "gfx.hpp"
#include "styles/ui_views.h"

namespace gnx {

constexpr int kLoadingSteps = 4;

struct LoadingView {
    using Image = SwitchFrontend::Ui::Image;

    std::string title;
    SwitchFrontend::Ui::ShelfItem item;  // its case
    bool boxed = true;                   // it has one
    // The pictures that go by behind; null while one is not here.
    int pictures = 0;
    std::function<const Image*(int)> picture;

    std::vector<std::string> chips;  // top right
    std::string about;               // publisher, genres
    std::string notice;              // worth knowing before playing
    std::vector<std::pair<std::string, std::string>> figures;  // what, how much
    std::string description;
    std::vector<std::string> facts;  // a line each, under the description

    std::shared_ptr<const AchievementList> achievements;  // may be null
    std::string achievements_line;
    std::function<const Image*(const Achievement&)> icon;

    std::string status;  // in the player's language
    std::string wait;    // the queue, when there is one
    int step = 0;        // of kLoadingSteps
    int usual = 0;       // seconds it takes other times; 0: not known
};

class LoadingScreen {
public:
    void start();          // from the beginning: another game, or a retry
    void turn(int pages);  // the panel's, by hand
    int pages() const { return pages_; }  // as last drawn
    bool on_panel(int x, int y) const;    // in 1920x1080
    float seconds() const { return time_; }

    void draw(gfx::Gfx& gfx, const LoadingView& view, float dt);

private:
    using Canvas = SwitchFrontend::Ui::Canvas;
    using Font = SwitchFrontend::Ui::Font;
    using u32 = SwitchFrontend::Ui::u32;

    void draw_pictures(const LoadingView& view, float dt);
    void draw_game(const LoadingView& view);
    void draw_panel(const LoadingView& view, float dt);
    void draw_steps(const LoadingView& view, float dt);
    void draw_achievement(const LoadingView& view, const Achievement& one,
                          float x, float y, float w, float seen);
    void draw_controls(float x, float y, float w, float seen);
    // Cut to lines, the last one with dots if there are more. Kept: measuring
    // every word in every frame takes long.
    const std::vector<std::string>& lines(const std::string& text, int size,
                                          int width, int most);
    int say(const std::string& text, float x, float baseline, int size,
            u32 color, bool bold = false);
    int wide(const std::string& text, int size, bool bold = false);

    Canvas canvas_;
    Font font_;
    std::unordered_map<std::string, std::vector<std::string>> lines_;

    float time_ = 0;
    int at_ = 0, before_ = -1;  // the picture behind, and the one it covers
    float at_time_ = 0, before_time_ = 0, missing_ = 0;
    bool arrived_ = false;

    int page_ = 0, pages_ = 1;
    float page_time_ = 0, by_hand_ = 0;
    size_t known_ = 0;  // achievements there were in the last frame
    float done_[kLoadingSteps] = {};  // of each step, as drawn
    float step_time_ = 0;
    int step_ = -1;
};

}  // namespace gnx
