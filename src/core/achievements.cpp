#include "achievements.hpp"

#include <algorithm>
#include <cstdlib>

#include "../../vendor/json.hpp"

using nlohmann::json;

namespace gnx {

namespace {

std::string text_at(const json& object, const char* key) {
    auto found = object.find(key);
    return found != object.end() && found->is_string()
               ? found->get<std::string>()
               : "";
}

const json& child(const json& object, const char* key) {
    static const json none;
    if (!object.is_object()) return none;
    auto found = object.find(key);
    return found == object.end() ? none : *found;
}

// The service writes its numbers as text, or not.
double number_at(const json& object, const char* key) {
    const json& value = child(object, key);
    if (value.is_number()) return value.get<double>();
    return value.is_string()
               ? std::strtod(value.get_ref<const std::string&>().c_str(),
                             nullptr)
               : 0;
}

// They are as large as a screen, and Xbox's picture service gives them at any
// size. From anywhere else they are left out: a dozen of those is too much.
std::string small_picture(const std::string& url) {
    const std::string service = "://images-eds-ssl.xboxlive.com/image?";
    const size_t at = url.find(service);
    if (at == std::string::npos || at > 5) return "";
    return "https" + url.substr(at) + "&w=240&h=240&format=jpg";
}

}  // namespace

bool parse_achievements(const std::string& body, AchievementList& list) {
    const json parsed = json::parse(body, nullptr, false);
    const json& entries = child(parsed, "achievements");
    if (!entries.is_array()) return false;
    list = {};
    for (const json& entry : entries) {
        if (!entry.is_object()) continue;
        Achievement one;
        one.id = text_at(entry, "id");
        one.unlocked = text_at(entry, "progressState") == "Achieved";
        one.secret = child(entry, "isSecret") == true;
        if (one.unlocked || !one.secret) {
            one.name = text_at(entry, "name");
            one.description = text_at(
                entry, one.unlocked ? "description" : "lockedDescription");
            if (one.description.empty())
                one.description = text_at(entry, "description");
        }
        const json& rewards = child(entry, "rewards");
        if (rewards.is_array())
            for (const json& reward : rewards)
                if (reward.is_object() &&
                    text_at(reward, "type") == "Gamerscore")
                    one.score += static_cast<int>(number_at(reward, "value"));
        const double share =
            number_at(child(entry, "rarity"), "currentPercentage");
        if (share > 0 && share <= 100) one.rarity = share;
        const json& media = child(entry, "mediaAssets");
        if (media.is_array() && (one.unlocked || !one.secret))
            for (const json& asset : media)
                if (asset.is_object() && one.icon.empty() &&
                    text_at(asset, "type") == "Icon")
                    one.icon = small_picture(text_at(asset, "url"));
        const json& progression = child(entry, "progression");
        if (one.unlocked) {
            one.date = text_at(progression, "timeUnlocked").substr(0, 10);
            if (one.date.compare(0, 4, "0001") == 0) one.date.clear();
        } else {
            // Told only when there is a single thing to count.
            const json& needs = child(progression, "requirements");
            if (needs.is_array() && needs.size() == 1) {
                const double target = number_at(needs[0], "target");
                const double current = number_at(needs[0], "current");
                if (target > 1)
                    one.percent = static_cast<int>(
                        std::clamp(current / target, 0.0, 0.99) * 100);
            }
        }
        list.max_score += one.score;
        if (one.unlocked) {
            ++list.unlocked;
            list.score += one.score;
        }
        list.all.push_back(std::move(one));
    }
    std::stable_sort(list.all.begin(), list.all.end(),
                     [](const Achievement& a, const Achievement& b) {
                         return a.unlocked != b.unlocked ? a.unlocked
                                                         : a.date > b.date;
                     });
    return true;
}

std::vector<Achievement> newly_unlocked(const AchievementList& before,
                                        const AchievementList& now) {
    std::vector<Achievement> won;
    for (const Achievement& one : now.all) {
        if (!one.unlocked || one.id.empty()) continue;
        for (const Achievement& old : before.all)
            if (old.id == one.id && !old.unlocked) won.push_back(one);
    }
    return won;
}

bool fetch_achievements(Http& http, const XboxLiveToken& token,
                        const std::string& title_id, const std::string& locale,
                        AchievementList& list) {
    if (token.xuid.empty() || title_id.empty() ||
        title_id.find_first_not_of("0123456789") != std::string::npos)
        return false;
    const HttpResponse response = http.get(
        "https://achievements.xboxlive.com/users/xuid(" + token.xuid +
            ")/achievements?titleId=" + title_id + "&maxItems=1000",
        {"x-xbl-contract-version: 2", "Accept: application/json",
         "Accept-Language: " + locale,
         "Authorization: " + token.authorization});
    return response.ok() && parse_achievements(response.body, list);
}

std::string guide_url(const std::string& title_id,
                      const std::string& achievement_id) {
    auto number = [](const std::string& text) {
        return !text.empty() &&
               text.find_first_not_of("0123456789") == std::string::npos;
    };
    if (!number(title_id)) return "";
    return "https://www.trueachievements.com/deeplink/" + title_id +
           (number(achievement_id) ? "/" + achievement_id : "");
}

}  // namespace gnx
