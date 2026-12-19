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

void StorePages::open(const std::string& product_id, const std::string& locale) {
    if (product_id.empty()) return;
    const std::string key = locale + "/" + product_id;
    std::lock_guard<std::mutex> lock(mutex_);
    Entry& entry = entries_[key];
    if (entry.state == State::Ready) return;
    entry.state = State::Loading;
    wanted_ = key;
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

void StorePages::worker() {
    Http http;
    http.set_abort_flag(&quit_);
    while (true) {
        std::string key;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || !wanted_.empty(); });
            if (quit_) return;
            key.swap(wanted_);
            if (entries_[key].state == State::Ready) continue;
        }
        const size_t slash = key.find('/');
        StorePage page;
        bool ok = false;
        try {
            ok = fetch_store_page(http, key.substr(slash + 1), page, "US",
                                  key.substr(0, slash));
        } catch (const std::exception&) {
            // No page: the screen does without it, and opening it asks again.
        }
        std::lock_guard<std::mutex> lock(mutex_);
        Entry& entry = entries_[key];
        if (ok) entry.page = std::move(page);
        entry.state = ok ? State::Ready : State::Failed;
    }
}

}  // namespace gnx
