// A game's achievements, as the player's Xbox profile has them.
#pragma once

#include <string>
#include <vector>

#include "auth.hpp"
#include "http.hpp"

namespace gnx {

struct Achievement {
    std::string id;  // among those of its game
    std::string name, description;  // empty in one that is secret still
    std::string date;               // unlocked on, "YYYY-MM-DD"; may be empty
    int score = 0;
    int percent = 0;  // of the way there, for those that count something
    double rarity = 0;  // percent of the players that have it; 0: not told
    std::string icon;   // its picture, to be asked for small; may be empty
    bool unlocked = false;
    bool secret = false;
};

struct AchievementList {
    std::vector<Achievement> all;  // the unlocked ones first, newest first
    int unlocked = 0;
    int score = 0, max_score = 0;
};

// Those unlocked in `now` that were there and locked in `before`.
std::vector<Achievement> newly_unlocked(const AchievementList& before,
                                        const AchievementList& now);

// What the service answered. False if it isn't that.
bool parse_achievements(const std::string& body, AchievementList& list);

// `title_id`: Xbox's number for the game (StorePage::xbox_title_id). `locale`
// is the language to have them in, "es-ES". False if they could not be had.
bool fetch_achievements(Http& http, const XboxLiveToken& token,
                        const std::string& title_id, const std::string& locale,
                        AchievementList& list);

// Its guide in TrueAchievements, or the game's with no `achievement_id`. Empty
// if the game's number is not known.
std::string guide_url(const std::string& title_id,
                      const std::string& achievement_id);

}  // namespace gnx
