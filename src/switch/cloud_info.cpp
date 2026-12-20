#include "cloud_info.hpp"

#include <algorithm>
#include <chrono>

namespace gnx {

namespace {
constexpr int kTokenAge = 2 * 3600;  // the sign-in is good for four hours
constexpr std::time_t kQueueAge = 60;
}  // namespace

CloudInfo::CloudInfo(XboxAuth& auth)
    : auth_(auth), thread_(&CloudInfo::work, this) {}

CloudInfo::~CloudInfo() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = hurry_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

CloudInfo::State CloudInfo::queue(const std::string& title_id, bool ad_supported,
                                  int& seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    Queue& one = queues_[title_id];
    const std::time_t age = std::time(nullptr) - one.at;
    const bool old = age < 0 || age >= kQueueAge;
    if (title_ != title_id && (one.state == State::None || old)) {
        title_ = title_id;
        title_free_ = ad_supported;
        if (one.state != State::Known) one.state = State::Asking;
        wake_.notify_one();
    }
    seconds = one.seconds;
    return one.state;
}

void CloudInfo::ask_servers() {
    std::lock_guard<std::mutex> lock(mutex_);
    hurry_ = false;
    list_wanted_ = true;
    if (list_.empty()) list_state_ = State::Asking;
    for (Server& one : list_) one.ms = kNotYet;
    wake_.notify_one();
}

CloudInfo::State CloudInfo::servers(std::vector<Server>& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    out = list_;
    return list_state_;
}

void CloudInfo::rest() {
    std::lock_guard<std::mutex> lock(mutex_);
    list_wanted_ = false;
    title_.clear();
    hurry_ = true;  // out of the one that is being measured
}

void CloudInfo::forget() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++turn_;
    queues_.clear();
    title_.clear();
    list_wanted_ = false;
    list_state_ = State::None;
    list_.clear();
    hurry_ = true;
}

// With the lock held, but for what takes time.
void CloudInfo::measure(std::unique_lock<std::mutex>& lock, unsigned turn) {
    Http http;
    http.set_abort_flag(&hurry_);
    for (size_t i = 0; turn == turn_ && list_wanted_ && i < list_.size(); ++i) {
        if (list_[i].ms != kNotYet) continue;
        const std::string host = list_[i].server.host;
        lock.unlock();
        // The first trip may wait for somebody to wake up on the way.
        int best = kNoAnswer;
        for (int trip = 0; trip < 3 && !hurry_; ++trip) {
            const int ms = http.reach_ms(host);
            if (ms < 0) break;
            best = best < 0 ? ms : std::min(best, ms);
        }
        lock.lock();
        if (turn == turn_ && !hurry_ && i < list_.size()) list_[i].ms = best;
    }
}

void CloudInfo::work() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!quit_) {
        if (title_.empty() && !list_wanted_) {
            wake_.wait(lock);
            continue;
        }
        const unsigned turn = turn_;
        const std::string title = title_;
        const bool free = title_free_, list = list_wanted_;
        hurry_ = quit_.load();
        lock.unlock();
        StreamingCredentials credentials;
        int seconds = -1;
        bool ok = false;
        // Once more if it fails: another request of the app's may have been
        // given up, and this one with it.
        for (int trial = 0; trial < 2 && !ok && !hurry_; ++trial) {
            if (trial)
                std::this_thread::sleep_for(std::chrono::milliseconds(800));
            try {
                credentials = auth_.fetch_streaming_credentials(kTokenAge);
                if (!title.empty()) {
                    const EndpointCredentials& where =
                        free && credentials.cloud_f2p ? *credentials.cloud_f2p
                                                      : credentials.cloud;
                    Http http;
                    http.set_abort_flag(&hurry_);
                    seconds =
                        fetch_queue(http, where.host, where.token, title);
                }
                ok = true;
            } catch (const std::exception&) {
                // The page goes without it.
            }
        }
        lock.lock();
        if (turn != turn_) continue;
        if (!title.empty() && title_ == title) {
            title_.clear();
            queues_[title] = {ok && seconds >= 0 ? State::Known : State::Failed,
                              std::max(0, seconds), std::time(nullptr)};
        }
        if (list && list_wanted_) {
            if (!ok) {
                list_wanted_ = false;
                if (list_.empty()) list_state_ = State::Failed;
                continue;
            }
            if (list_.empty())
                for (const CloudServer& one : credentials.cloud.servers)
                    list_.push_back({one});
            list_state_ = list_.empty() ? State::Failed : State::Known;
            measure(lock, turn);
            if (turn == turn_) list_wanted_ = false;
        }
    }
}

}  // namespace gnx
