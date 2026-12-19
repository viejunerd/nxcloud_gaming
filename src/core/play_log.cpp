#include "play_log.hpp"

#include <cstdio>
#include <ctime>
#include <fstream>

#include "../../vendor/json.hpp"

#include "browse.hpp"
#include "i18n.hpp"

namespace gnx {

using nlohmann::json;

namespace {

constexpr std::uint64_t kSaveEveryMs = 5 * 60 * 1000;
// A longer gap between two ticks is the console asleep, not time played.
constexpr std::uint64_t kLongestTickMs = 5000;

std::tm local(std::int64_t when) {
    const std::time_t time = static_cast<std::time_t>(when);
    const std::tm* parts = std::localtime(&time);
    return parts ? *parts : std::tm{};
}

// Days between two moments as the calendar counts them.
int days_between(std::int64_t from, std::int64_t to) {
    std::tm a = local(from), b = local(to);
    a.tm_hour = b.tm_hour = 12;
    a.tm_min = b.tm_min = a.tm_sec = b.tm_sec = 0;
    a.tm_isdst = b.tm_isdst = -1;
    return static_cast<int>(
        (std::difftime(std::mktime(&b), std::mktime(&a)) + 43200) / 86400);
}

}  // namespace

void PlayLog::load(const std::string& path) {
    path_ = path;
    entries_.clear();
    playing_.clear();
    pending_ms_ = 0;
    json data;
    // The second one is there alone if the power went between the two steps of
    // saving it.
    for (const std::string& file : {path, path + ".new"}) {
        std::ifstream in(file);
        data = json::parse(in, nullptr, false);
        if (data.is_object()) break;
    }
    if (!data.is_object()) return;
    for (const auto& item : data.items()) {
        const json& value = item.value();
        if (!value.is_array() || value.size() != 2 ||
            !value[0].is_number_integer() || !value[1].is_number_integer())
            continue;
        entries_[item.key()] = {value[0].get<std::int64_t>(),
                                value[1].get<std::int64_t>()};
    }
}

const PlayLog::Entry& PlayLog::of(const std::string& title_id) const {
    static const Entry none;
    auto found = entries_.find(title_id);
    return found == entries_.end() ? none : found->second;
}

void PlayLog::tick(const std::string& playing, std::uint64_t ms,
                   std::int64_t now) {
    const std::uint64_t passed = ms - last_tick_;
    last_tick_ = ms;
    if (!playing_.empty()) {
        if (passed <= kLongestTickMs) pending_ms_ += passed;
        if (playing != playing_ || pending_ms_ >= kSaveEveryMs) count(now);
    }
    if (playing != playing_) {
        playing_ = playing;
        pending_ms_ = 0;
    }
}

void PlayLog::count(std::int64_t now) {
    Entry& entry = entries_[playing_];
    entry.seconds += static_cast<std::int64_t>(pending_ms_ / 1000);
    entry.last = now;
    pending_ms_ %= 1000;

    json data = json::object();
    for (const auto& [id, played] : entries_)
        data[id] = {played.seconds, played.last};
    // Written aside first: years of hours must not go with a flat battery.
    const std::string fresh = path_ + ".new";
    bool written = false;
    {
        std::ofstream out(fresh, std::ios::trunc);
        out << data.dump();
        out.flush();
        written = out.good();
    }
    if (!written) return;
    std::remove(path_.c_str());  // the card's filesystem won't rename over it
    std::rename(fresh.c_str(), path_.c_str());
}

std::string played_text(std::int64_t seconds) {
    const std::int64_t minutes = seconds / 60;
    if (minutes < 1) return "";
    std::string text;
    if (minutes >= 60) text = std::to_string(minutes / 60) + " h";
    if (minutes % 60)
        text += (text.empty() ? "" : " ") + std::to_string(minutes % 60) +
                " min";
    return text;
}

std::string last_played_text(std::int64_t last, std::int64_t now) {
    if (last <= 0) return "";
    const int days = days_between(last, now);
    if (days <= 0) return tr("today");
    if (days == 1) return tr("yesterday");
    if (days < 30) return trf("{} days ago", std::to_string(days));
    const std::tm when = local(last);
    char iso[40];
    std::snprintf(iso, sizeof(iso), "%04d-%02d-%02d", when.tm_year + 1900,
                  when.tm_mon + 1, when.tm_mday);
    return pretty_date(iso);
}

}  // namespace gnx
