// What Xbox's servers say before playing: how long the queue for a game is, and
// how far each one of them is. On a thread of its own.
#pragma once

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/auth.hpp"

namespace gnx {

class CloudInfo {
public:
    explicit CloudInfo(XboxAuth& auth);
    ~CloudInfo();

    // The queue of a game in the server in use, asked again once it is a minute
    // old. Cheap to call on every frame; `seconds`: 0 for nobody in front.
    enum class State { None, Asking, Known, Failed };
    State queue(const std::string& title_id, bool ad_supported, int& seconds);

    struct Server {
        CloudServer server;
        int ms = kNotYet;  // there and back
    };
    static constexpr int kNotYet = -1, kNoAnswer = -2;
    // All the servers of the account, measured one after another.
    void ask_servers();
    State servers(std::vector<Server>& out) const;
    // Nobody is looking any more.
    void rest();
    // The account, the region or the server is another one.
    void forget();

private:
    struct Queue {
        State state = State::None;
        int seconds = 0;
        std::time_t at = 0;
    };
    void work();
    void measure(std::unique_lock<std::mutex>& lock, unsigned turn);

    XboxAuth& auth_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::map<std::string, Queue> queues_;
    std::string title_;  // the one to ask about, if any
    bool title_free_ = false;
    bool list_wanted_ = false;
    State list_state_ = State::None;
    std::vector<Server> list_;
    unsigned turn_ = 0;  // an answer from before the last forget() is no good
    std::atomic<bool> quit_{false}, hurry_{false};
    std::thread thread_;
};

}  // namespace gnx
