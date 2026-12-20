// What the app does on the side while a game is on screen: it asks Xbox for the
// achievements every so often, to tell of the new ones, and brings the pictures
// that go over the game. SDL has no textures then, so Covers is of no use.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "../core/achievements.hpp"
#include "layer.hpp"

namespace gnx {

class PlayCompanion {
public:
    // `cache_dir`: where Covers keeps its files; they are used if they are there.
    explicit PlayCompanion(std::string cache_dir);
    ~PlayCompanion();
    PlayCompanion(const PlayCompanion&) = delete;
    PlayCompanion& operator=(const PlayCompanion&) = delete;

    // A game begins. `known`: its achievements, if they are here already.
    // Without Xbox's number for it there are none to ask for.
    void follow(const std::string& xbox_title_id, const std::string& locale,
                const XboxLiveToken& token,
                std::shared_ptr<const AchievementList> known);
    // It ended: nothing is asked any more, and the pictures go.
    void stop();

    std::shared_ptr<const AchievementList> achievements() const;
    // One that was not there when it was last asked; false when there are no
    // more of them.
    bool take_won(Achievement& one);

    enum class Kind { Plain, Blurred };
    // Null while it is not here; asking brings it. `key` is its name in the
    // cache, and it has `most` pixels on a side at the most.
    layer::PicturePtr picture(const std::string& key, const std::string& url,
                              int most, Kind kind = Kind::Plain);

    static constexpr int kEvery = 60;  // seconds between one time and the next

private:
    struct Job {
        std::string key, url;
        int most;
        Kind kind;
    };
    void work();
    layer::PicturePtr fetch(Http& http, const Job& job) const;

    const std::string cache_dir_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::string title_id_, locale_;
    XboxLiveToken token_;
    std::shared_ptr<const AchievementList> list_;
    std::deque<Achievement> won_;
    std::uint64_t next_ = 0;  // when to ask, in SDL's ticks; 0: not to
    unsigned game_ = 0;       // an answer about another one is of no use
    std::map<std::string, layer::PicturePtr> pictures_;  // null: not yet
    std::deque<Job> jobs_;
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

}  // namespace gnx
