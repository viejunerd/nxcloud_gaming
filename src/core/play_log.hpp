// How long each game has been played, and when it was last: one per account.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace gnx {

class PlayLog {
public:
    struct Entry {
        std::int64_t seconds = 0;  // with the game on screen, in all
        std::int64_t last = 0;     // when it was last played, Unix time
    };

    void load(const std::string& path);
    const Entry& of(const std::string& title_id) const;

    // Called all the time with the game on screen now ("" = none), a clock in
    // milliseconds and the Unix time. Counts, and writes the file when a game
    // ends and every few minutes while it lasts.
    void tick(const std::string& playing, std::uint64_t ms, std::int64_t now);

private:
    void count(std::int64_t now);

    std::string path_;
    std::unordered_map<std::string, Entry> entries_;
    std::string playing_;
    std::uint64_t last_tick_ = 0;
    std::uint64_t pending_ms_ = 0;  // played, not in entries_ yet
};

// "45 min", "3 h 20 min"; "" under a minute.
std::string played_text(std::int64_t seconds);
// "today", "yesterday", "5 days ago", or the date; "" for never.
std::string last_played_text(std::int64_t last, std::int64_t now);

}  // namespace gnx
