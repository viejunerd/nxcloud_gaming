#include "play_companion.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>

namespace gnx {

PlayCompanion::PlayCompanion(std::string cache_dir)
    : cache_dir_(std::move(cache_dir)), thread_(&PlayCompanion::work, this) {}

PlayCompanion::~PlayCompanion() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void PlayCompanion::follow(const std::string& xbox_title_id,
                           const std::string& locale,
                           const XboxLiveToken& token,
                           std::shared_ptr<const AchievementList> known) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++game_;
    title_id_ = xbox_title_id;
    locale_ = locale;
    token_ = token;
    list_ = std::move(known);
    won_.clear();
    next_ = title_id_.empty() || token.xuid.empty()
                ? 0
                : SDL_GetTicks64() + (list_ ? kEvery * 1000 : 3000);
    wake_.notify_one();
}

void PlayCompanion::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++game_;
    title_id_.clear();
    next_ = 0;
    list_ = nullptr;
    won_.clear();
    jobs_.clear();
    pictures_.clear();
}

std::shared_ptr<const AchievementList> PlayCompanion::achievements() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return list_;
}

bool PlayCompanion::take_won(Achievement& one) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (won_.empty()) return false;
    one = std::move(won_.front());
    won_.pop_front();
    return true;
}

layer::PicturePtr PlayCompanion::picture(const std::string& key,
                                         const std::string& url, int most,
                                         Kind kind) {
    if (url.empty()) return nullptr;
    const std::string name = key + (kind == Kind::Blurred ? "~" : "");
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = pictures_.find(name);
    if (found != pictures_.end()) return found->second;
    pictures_[name] = nullptr;  // asked for once
    jobs_.push_back({key, url, most, kind});
    wake_.notify_one();
    return nullptr;
}

layer::PicturePtr PlayCompanion::fetch(Http& http, const Job& job) const {
    std::string bytes;
    std::ifstream in(cache_dir_ + "/" + job.key + ".img", std::ios::binary);
    if (in) bytes.assign(std::istreambuf_iterator<char>(in), {});
    if (bytes.empty()) {
        try {
            HttpResponse response = http.get(job.url);
            if (response.ok()) bytes = std::move(response.body);
        } catch (const std::exception&) {
            return nullptr;  // drawn without it
        }
    }
    layer::PicturePtr picture =
        layer::decode_picture(bytes.data(), bytes.size(), job.most);
    return picture && job.kind == Kind::Blurred ? layer::blurred(*picture)
                                                : picture;
}

void PlayCompanion::work() {
    Http http;
    http.set_abort_flag(&quit_);
    std::unique_lock<std::mutex> lock(mutex_);
    while (!quit_) {
        if (!jobs_.empty()) {
            const Job job = jobs_.front();
            jobs_.pop_front();
            const unsigned game = game_;
            lock.unlock();
            layer::PicturePtr picture = fetch(http, job);
            lock.lock();
            if (game == game_)
                pictures_[job.key + (job.kind == Kind::Blurred ? "~" : "")] =
                    std::move(picture);
            continue;
        }
        const std::uint64_t now = SDL_GetTicks64();
        if (next_ == 0 || now < next_) {
            // A second at a time: the console may have been asleep.
            wake_.wait_for(lock, std::chrono::milliseconds(
                                     next_ == 0 ? 60000
                                                : std::min<std::uint64_t>(
                                                      next_ - now, 1000)));
            continue;
        }
        next_ = now + kEvery * 1000;
        const unsigned game = game_;
        const std::string title_id = title_id_, locale = locale_;
        const XboxLiveToken token = token_;
        const std::shared_ptr<const AchievementList> before = list_;
        lock.unlock();
        auto list = std::make_shared<AchievementList>();
        bool ok = false;
        try {
            ok = fetch_achievements(http, token, title_id, locale, *list);
        } catch (const std::exception&) {
            // It will be asked again.
        }
        lock.lock();
        if (!ok || game != game_) continue;
        if (before)
            for (Achievement& one : newly_unlocked(*before, *list))
                won_.push_back(std::move(one));
        list_ = std::move(list);
    }
}

}  // namespace gnx
