#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "../core/achievements.hpp"
#include "../core/catalog.hpp"

namespace gnx {

// What the store says about a game (its description and screenshots), asked
// for when the game is opened, off the UI thread. Kept while the app runs. And
// the player's achievements in it, asked for again every time.
class StorePages {
public:
    StorePages();
    ~StorePages();

    // Fetches the page unless it is here already; one that failed is tried
    // again. `locale` is the language to have it in, "es-ES". `token` is for the
    // achievements: with none, they are left out. `xbox_title_id` is the game's
    // number if the store does not give it.
    void open(const std::string& product_id, const std::string& locale,
              const XboxLiveToken& token, const std::string& xbox_title_id);

    enum class State { None, Loading, Ready, Failed };
    // The page when it is Ready: good for as long as this object is.
    State state(const std::string& product_id, const std::string& locale,
                const StorePage** page);
    // Null until they are here; also when Xbox does not give them.
    std::shared_ptr<const AchievementList> achievements(
        const std::string& product_id, const std::string& locale);

    // Still fetching something: the console has few TLS sessions.
    bool busy() const { return busy_; }

private:
    struct Entry {
        State state = State::None;
        StorePage page;
        std::shared_ptr<const AchievementList> achievements;
        std::string xuid;  // whose they are
    };
    void worker();

    std::mutex mutex_;
    std::condition_variable wake_;
    std::unordered_map<std::string, Entry> entries_;  // "es-ES/9NBLGG..."
    std::string wanted_;  // the only one worth fetching: the last opened
    std::string wanted_id_;
    XboxLiveToken token_;
    std::atomic<bool> quit_{false}, busy_{false};
    std::thread thread_;
};

}  // namespace gnx
