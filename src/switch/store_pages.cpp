#include "store_pages.hpp"

#include "../core/http.hpp"

namespace gnx {

StorePages::StorePages() : thread_(&StorePages::worker, this) {}

StorePages::~StorePages() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void StorePages::open(const std::string& product_id, const std::string& locale,
                      const XboxLiveToken& token,
                      const std::string& xbox_title_id) {
    if (product_id.empty()) return;
    const std::string key = locale + "/" + product_id;
    std::lock_guard<std::mutex> lock(mutex_);
    Entry& entry = entries_[key];
    if (entry.xuid != token.xuid) {  // another player's
        entry.achievements = nullptr;
        entry.xuid = token.xuid;
    }
    if (entry.state != State::Ready) entry.state = State::Loading;
    wanted_ = key;
    wanted_id_ = xbox_title_id;
    token_ = token;
    wake_.notify_one();
}

StorePages::State StorePages::state(const std::string& product_id,
                                    const std::string& locale,
                                    const StorePage** page) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = entries_.find(locale + "/" + product_id);
    if (found == entries_.end()) return State::None;
    // A Ready page is never written again, so it is safe to read unlocked.
    if (found->second.state == State::Ready) *page = &found->second.page;
    return found->second.state;
}

std::shared_ptr<const AchievementList> StorePages::achievements(
    const std::string& product_id, const std::string& locale) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = entries_.find(locale + "/" + product_id);
    return found == entries_.end() ? nullptr : found->second.achievements;
}

void StorePages::worker() {
    Http http;
    http.set_abort_flag(&quit_);
    while (true) {
        std::string key, xbox_id, spare_id;
        XboxLiveToken token;
        bool here = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            busy_ = !wanted_.empty();
            wake_.wait(lock, [&] { return quit_ || !wanted_.empty(); });
            if (quit_) return;
            busy_ = true;
            key.swap(wanted_);
            spare_id = wanted_id_;
            token = token_;
            const Entry& entry = entries_[key];
            here = entry.state == State::Ready;
            xbox_id = entry.page.xbox_title_id;
        }
        const size_t slash = key.find('/');
        const std::string locale = key.substr(0, slash);
        if (!here) {
            StorePage page;
            bool ok = false;
            try {
                ok = fetch_store_page(http, key.substr(slash + 1), page, "US",
                                      locale);
            } catch (const std::exception&) {
                // No page: the screen does without it, and opening it asks
                // again.
            }
            if (page.xbox_title_id.empty()) page.xbox_title_id = spare_id;
            xbox_id = page.xbox_title_id;
            std::lock_guard<std::mutex> lock(mutex_);
            Entry& entry = entries_[key];
            if (ok) entry.page = std::move(page);
            entry.state = ok ? State::Ready : State::Failed;
            if (!wanted_.empty()) continue;  // another one is open by now
        }
        if (xbox_id.empty()) xbox_id = spare_id;
        try {
            auto list = std::make_shared<AchievementList>();
            if (!fetch_achievements(http, token, xbox_id, locale, *list))
                continue;
            std::lock_guard<std::mutex> lock(mutex_);
            Entry& entry = entries_[key];
            if (entry.xuid == token.xuid) entry.achievements = std::move(list);
        } catch (const std::exception&) {
            // The page goes without them.
        }
    }
}

}  // namespace gnx
