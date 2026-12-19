#include "browse.hpp"

#include "i18n.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "../../vendor/json.hpp"

using nlohmann::json;

namespace gnx {

const char* const kSortLabels[kSortOrders] = {
    "Recently added",       "Release date: newest", "Release date: oldest",
    "Title: A-Z",           "Title: Z-A",           "Most popular on cloud",
    "Price: low to high",   "Price: high to low",   "Biggest discount"};

namespace {

// xbox.com's "Most popular on cloud" list, ordered by popularity.
constexpr const char* kPopularList = "e7590b22-e299-44db-ae22-25c61405454c";

// Store ids of the subscriptions, in order of preference for the "added"
// date. Console Game Pass first: that is the date the official "Recently
// added" list sorts by. PC last, because a game can reach the PC plan a year
// before it can be streamed.
constexpr const char* kPassConsole = "CFQ7TTC0K6L8";
constexpr const char* kPassEaPlay = "CFQ7TTC0K5DH";
constexpr const char* kPassPremium = "CFQ7TTC0P85B";
constexpr const char* kPassUltimate = "CFQ7TTC0KHS0";
constexpr const char* kPassEssential = "CFQ7TTC0K5DJ";
constexpr const char* kPassUbisoft = "CFQ7TTC0QH5H";
constexpr const char* kPassPc = "CFQ7TTC0KGQ8";
const char* const kPassOrder[] = {kPassConsole,   kPassEaPlay,  kPassPremium,
                                  kPassUltimate,  kPassEssential, kPassUbisoft,
                                  kPassPc};

using Label = std::pair<const char*, const char*>;

// Groups whose values are ids rather than display text, listed in the order
// the panel shows them.
const Label kFixedLabels[] = {
    {"a:gamepass", "In your Game Pass"},
    {"a:owned", "Games you own"},
    {"a:ads", "Free with ads"},
    {"c:popular", "Most popular on cloud"},
    {"c:new", "New since you last looked"},
    {"c:leaving", "Leaving Game Pass soon"},
    {"s:ultimate", "Game Pass Ultimate"},
    {"s:premium", "Game Pass Premium"},
    {"s:essential", "Game Pass Essential"},
    {"s:pc", "PC Game Pass"},
    {"s:eaplay", "EA Play"},
    {"s:ubisoft", "Ubisoft+"},
    {"m:SinglePlayer", "Single player"},
    {"m:XblOnlineMultiPlayer", "Online multiplayer"},
    {"m:XblOnlineCoop", "Online co-op"},
    {"m:XblLocalMultiPlayer", "Local multiplayer"},
    {"m:XblLocalCoop", "Local co-op"},
    {"m:SharedSplitScreen", "Split screen"},
    {"m:XblCrossPlatformMultiPlayer", "Cross-platform multiplayer"},
    {"m:XblCrossPlatformCoop", "Cross-platform co-op"},
    {"p:touch", "Touch controls"},
    {"p:mkb", "Mouse and keyboard"},
    {"p:XboxSeriesX", "Xbox Series X|S"},
    {"p:XboxOne", "Xbox One"},
    {"p:PC", "PC"},
    {"p:Handheld", "Handheld"},
    {"p:XPA", "Xbox Play Anywhere"},
    {"$:sale", "On sale"},
    {"$:free", "Free"},
    {"$:5", "Less than $5"},
    {"$:10", "$5 - $10"},
    {"$:20", "$10 - $20"},
    {"$:40", "$20 - $40"},
    {"$:60", "$40 - $60"},
    {"$:max", "$60 and up"},
    {"t:ConsoleGen9Optimized", "Optimized for Xbox Series X|S"},
    {"t:ConsoleCrossGen", "Smart Delivery"},
    {"t:CapabilityXboxEnhanced", "Xbox One X Enhanced"},
    {"t:Capability4k", "4K"},
    {"t:CapabilityHDR", "HDR"},
    {"t:60fps", "60 fps+"},
    {"t:120fps", "120 fps"},
    {"t:RayTracing", "Ray tracing"},
    {"l:ar-SA", "Arabic"},
    {"l:bg-BG", "Bulgarian"},
    {"l:ca-ES", "Catalan"},
    {"l:zh-CN", "Chinese (Simplified)"},
    {"l:zh-TW", "Chinese (Traditional)"},
    {"l:cs-CZ", "Czech"},
    {"l:da-DK", "Danish"},
    {"l:nl-NL", "Dutch"},
    {"l:en-GB", "English (United Kingdom)"},
    {"l:en-US", "English (United States)"},
    {"l:fi-FI", "Finnish"},
    {"l:fr-FR", "French"},
    {"l:de-DE", "German"},
    {"l:el-GR", "Greek"},
    {"l:he-IL", "Hebrew"},
    {"l:hu-HU", "Hungarian"},
    {"l:it-IT", "Italian"},
    {"l:ja-JP", "Japanese"},
    {"l:ko-KR", "Korean"},
    {"l:nb-NO", "Norwegian"},
    {"l:pl-PL", "Polish"},
    {"l:pt-BR", "Portuguese (Brazil)"},
    {"l:pt-PT", "Portuguese (Portugal)"},
    {"l:ro-RO", "Romanian"},
    {"l:ru-RU", "Russian"},
    {"l:sk-SK", "Slovak"},
    {"l:es-MX", "Spanish (Mexico)"},
    {"l:es-ES", "Spanish (Spain)"},
    {"l:sv-SE", "Swedish"},
    {"l:th-TH", "Thai"},
    {"l:tr-TR", "Turkish"},
    {"l:vi-VN", "Vietnamese"}};

const char* fixed_label(const std::string& tag) {
    for (const Label& entry : kFixedLabels)
        if (tag == entry.first) return entry.second;
    return nullptr;
}

const std::pair<char, const char*> kGroups[] = {
    {'g', "Genre"},           {'a', "Availability"},
    {'c', "Collections"},     {'s', "Subscription"},
    {'m', "Players"},         {'p', "Play with"},
    {'r', "Age rating"},      {'$', "Price"},
    {'t', "Technical features"}, {'l', "Supported language"},
    {'x', "Accessibility"}};

// The catalog answers null for anything it does not know, which json::value()
// treats as a type error; these fall back instead.
std::string str(const json& object, const char* key) {
    auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

const json& child(const json& object, const char* key) {
    static const json kNull;
    if (!object.is_object()) return kNull;
    auto it = object.find(key);
    return it != object.end() ? *it : kNull;
}

double amount(const json& price) {
    const json& value = child(price, "value");
    return value.is_number() ? value.get<double>() : -1.0;
}

std::string upper(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

// "MATURE 17+" -> "Mature 17+"
std::string title_case(std::string text) {
    bool start = true;
    for (char& c : text) {
        unsigned char u = static_cast<unsigned char>(c);
        c = static_cast<char>(start ? std::toupper(u) : std::tolower(u));
        start = c == ' ';
    }
    return text;
}

// Date part of an ISO timestamp. The store writes 9998-12-30 for "never set".
std::string iso_day(const std::string& timestamp) {
    if (timestamp.size() < 10 || timestamp >= "2100" || timestamp < "1980")
        return "";
    return timestamp.substr(0, 10);
}

// Today plus `days`, as an ISO day (UTC, like the store's dates).
std::string day_from_now(int days) {
    std::time_t when = std::time(nullptr) + days * 24L * 60 * 60;
    std::tm utc{};
    gmtime_r(&when, &utc);
    char text[16] = {};
    std::strftime(text, sizeof(text), "%Y-%m-%d", &utc);
    return text;
}

void add_tag(Game& game, const std::string& tag) {
    if (std::find(game.tags.begin(), game.tags.end(), tag) == game.tags.end())
        game.tags.push_back(tag);
}

void read_passes(Game& game, const json& passes) {
    if (!passes.is_object()) return;
    // Plans a game has left stay listed with their exit date in the past.
    const std::string today = day_from_now(0);
    auto has = [&](const char* id) {
        const json& pass = child(passes, id);
        if (!pass.is_object()) return false;
        std::string exit = str(pass, "ExitDateUTC");
        return exit.empty() || exit >= today;
    };
    // Ultimate bundles the console and PC libraries plus EA Play, and the
    // catalog files those games under their own plan rather than under it.
    if (has(kPassUltimate) || has(kPassConsole) || has(kPassPc) ||
        has(kPassEaPlay))
        add_tag(game, "s:ultimate");
    if (has(kPassPremium)) add_tag(game, "s:premium");
    if (has(kPassEssential)) add_tag(game, "s:essential");
    if (has(kPassPc)) add_tag(game, "s:pc");
    if (has(kPassEaPlay)) add_tag(game, "s:eaplay");
    if (has(kPassUbisoft)) add_tag(game, "s:ubisoft");

    for (const char* id : kPassOrder) {
        if (!has(id)) continue;
        game.added = iso_day(str(passes[id], "EntryDateUTC"));
        if (game.added.empty()) continue;
        game.leaving = iso_day(str(passes[id], "ExitDateUTC"));
        return;
    }
}

void read_product(Game& game, const json& product) {
    if (game.name.empty()) {
        game.name = str(product, "ProductTitle");
        std::string poster;
        for (const char* image : {"Image_Poster", "Image_Tile"}) {
            const json& entry = child(product, image);
            if (poster.empty() && entry.is_object()) poster = str(entry, "URL");
        }
        if (!game.name.empty() && !poster.empty())
            game.box_art_url = "https:" + poster + "?h=300";
    }

    game.publisher = str(product, "PublisherName");
    auto picture = [](const json& entry) {
        std::string url = entry.is_object() ? str(entry, "URL") : "";
        return url.empty() ? url : "https:" + url;
    };
    game.tile_url = picture(child(product, "Image_Tile"));
    game.hero_url = picture(child(product, "Image_Hero"));
    const json& shots = child(product, "Screenshots");
    if (game.hero_url.empty() && shots.is_array() && !shots.empty())
        game.hero_url = picture(shots[0]);

    game.tags.clear();
    game.added.clear();
    game.leaving.clear();
    game.released = iso_day(str(product, "OriginalReleaseDate"));

    for (const json& genre : child(product, "Categories"))
        if (genre.is_string()) add_tag(game, "g:" + genre.get<std::string>());

    read_passes(game, child(product, "PassMetadataByPassProductId"));

    // One flat list of attributes feeds three groups; what has no label in
    // any of them (achievements, cloud saves...) is not a filter.
    for (const json& attribute : child(product, "Attributes")) {
        if (!attribute.is_object()) continue;
        std::string name = str(attribute, "Name");
        for (const char* prefix : {"m:", "t:", "p:"})
            if (fixed_label(prefix + name)) add_tag(game, prefix + name);
    }
    for (const json& platform : child(product, "AvailablePlatforms"))
        if (platform.is_string() &&
            fixed_label("p:" + platform.get<std::string>()))
            add_tag(game, "p:" + platform.get<std::string>());
    const json& inputs =
        child(child(child(product, "XCloudOfferings"), "XGPUWEB"),
              "SupportedInputTypes");
    for (const json& input : inputs) {
        if (!input.is_string()) continue;
        const std::string name = input.get<std::string>();
        if (name == "mkb") add_tag(game, "p:mkb");
        if (name.find("touch") != std::string::npos) add_tag(game, "p:touch");
    }

    const json& rating = child(product, "ContentRating");
    if (rating.is_object() && !str(rating, "LongName").empty()) {
        add_tag(game, "r:" + title_case(str(rating, "LongName")));
    }

    const json& price = child(product, "AnonymousPrice");
    game.msrp = amount(child(price, "MSRP"));
    double sale = amount(child(price, "SalePrice"));
    game.price = sale >= 0 ? sale : game.msrp;

    const json& languages = child(product, "LanguageSupport");
    if (languages.is_object())
        for (const auto& entry : languages.items())
            if (fixed_label("l:" + entry.key()))
                add_tag(game, "l:" + entry.key());

    // {"Audio": {"MonoSound": {"Tag": "Mono sound"}, ...}, "Input": {...}}
    const json& sections = child(product, "AccessibilityFeatures");
    if (sections.is_object())
        for (const json& section : sections)
            if (section.is_object())
                for (const json& feature : section)
                    if (feature.is_object() && !str(feature, "Tag").empty())
                        add_tag(game, "x:" + str(feature, "Tag"));
}

bool has_tag(const Game& game, const std::string& tag) {
    // Account state and prices are plain fields rather than stored tags.
    if (tag == "a:owned") return game.owned;
    if (tag == "a:gamepass") return game.in_subscription;
    if (tag == "a:ads") return game.ad_playable;
    if (tag == "c:popular") return game.popular_rank > 0;
    if (tag == "c:new") return game.fresh;
    if (tag == "c:leaving") return leaving_soon(game);
    if (tag[0] == '$') {
        double p = game.price;
        if (p < 0) return false;
        if (tag == "$:sale") return p < game.msrp;
        if (tag == "$:free") return p == 0;
        if (tag == "$:5") return p > 0 && p < 5;
        if (tag == "$:10") return p >= 5 && p < 10;
        if (tag == "$:20") return p >= 10 && p < 20;
        if (tag == "$:40") return p >= 20 && p < 40;
        if (tag == "$:60") return p >= 40 && p < 60;
        return p >= 60;
    }
    return std::find(game.tags.begin(), game.tags.end(), tag) !=
           game.tags.end();
}

// True when every group with a pick (other than `skip`) is satisfied.
bool matches_tags(const Game& game, const BrowseState& state, char skip = 0) {
    for (const auto& group : kGroups) {
        if (group.first == skip) continue;
        bool any = false, hit = false;
        for (const std::string& tag : state.tags) {
            if (tag[0] != group.first) continue;
            any = true;
            if (has_tag(game, tag)) { hit = true; break; }
        }
        if (any && !hit) return false;
    }
    return true;
}

// Age order for the ratings; everything else in the group sorts after.
int rating_rank(const std::string& label) {
    const char* const order[] = {"Early Childhood", "Everyone", "Everyone 10+",
                                 "Teen", "Mature 17+", "Adults Only 18+"};
    for (int i = 0; i < 6; ++i)
        if (label == order[i]) return i;
    return 6;
}

}  // namespace

bool BrowseState::selected(const std::string& tag) const {
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

void BrowseState::toggle(const std::string& tag) {
    auto it = std::find(tags.begin(), tags.end(), tag);
    if (it != tags.end()) tags.erase(it);
    else tags.push_back(tag);
}

int BrowseState::selected_in(char prefix) const {
    return static_cast<int>(
        std::count_if(tags.begin(), tags.end(), [prefix](const std::string& t) {
            return !t.empty() && t[0] == prefix;
        }));
}

void fetch_details(Http& http, const std::vector<Game*>& games,
                   const std::string& market, const std::string& language) {
    // The reply upper-cases the ids whatever case they were sent in, and two
    // titles can share a product, hence the folded multimap.
    std::unordered_multimap<std::string, Game*> by_product;
    std::vector<std::string> ids;
    for (Game* game : games) {
        if (game->product_id.empty()) continue;
        std::string id = upper(game->product_id);
        if (by_product.count(id) == 0) ids.push_back(id);
        by_product.emplace(std::move(id), game);
    }

    const std::string locale = "market=" + market + "&language=" + language;
    const std::vector<std::string> headers = {
        "Content-Type: application/json", "ms-cv: 0",
        "calling-app-name: Xbox Cloud Gaming Web",
        "calling-app-version: 26.1.97"};

    // ~550 KB of JSON per batch (~100 KB on the wire): a bounded amount to
    // hold in memory on the console.
    constexpr size_t kBatch = 50;
    for (size_t start = 0; start < ids.size(); start += kBatch) {
        json wanted = json::array();
        for (size_t i = start; i < std::min(start + kBatch, ids.size()); ++i)
            wanted.push_back(ids[i]);
        const std::string body = json{{"Products", wanted}}.dump();

        json parsed;
        for (int attempt = 0; attempt < 2 && !parsed.is_object(); ++attempt) {
            try {
                HttpResponse response = http.post(
                    "https://catalog.gamepass.com/v3/products?" + locale +
                        "&hydration=RemoteHighSapphire0",
                    body, headers);
                if (response.ok())
                    parsed = json::parse(response.body, nullptr, false);
            } catch (const std::runtime_error&) {
                // Dropped connection: try the batch once more, then move on.
            }
        }
        const json& products = child(parsed, "Products");
        if (!products.is_object()) continue;
        for (const auto& entry : products.items()) {
            if (!entry.value().is_object()) continue;
            auto range = by_product.equal_range(upper(entry.key()));
            for (auto it = range.first; it != range.second; ++it)
                read_product(*it->second, entry.value());
        }
    }

    try {
        HttpResponse response =
            http.get("https://catalog.gamepass.com/sigls/v2?id=" +
                     std::string(kPopularList) + "&" + locale);
        json list = json::parse(response.body, nullptr, false);
        if (!response.ok() || !list.is_array()) return;
        int rank = 0;
        for (const json& entry : list) {
            std::string id = entry.is_object() ? str(entry, "id") : "";
            if (id.empty()) continue;  // the first entry describes the list
            ++rank;
            auto range = by_product.equal_range(upper(id));
            for (auto it = range.first; it != range.second; ++it)
                it->second->popular_rank = rank;
        }
    } catch (const std::runtime_error&) {
        // Best-effort like the rest: no popularity order this time.
    }
}

std::vector<FilterGroup> build_filter_groups(const std::vector<Game>& games,
                                             const BrowseState& state,
                                             const std::string& query_key) {
    std::vector<const Game*> playable;
    for (const Game& game : games)
        if (game.playable()) playable.push_back(&game);

    std::vector<FilterGroup> groups;
    for (const auto& [prefix, title] : kGroups) {
        FilterGroup group{title, prefix, {}};
        std::vector<const Game*> pool;  // what the other groups let through
        for (const Game* game : playable)
            if (matches_query(*game, query_key) &&
                matches_tags(*game, state, prefix))
                pool.push_back(game);

        // Fixed groups keep their table order; the rest are whatever values
        // the library actually has.
        std::vector<std::string> tags;
        for (const Label& entry : kFixedLabels)
            if (entry.first[0] == prefix) tags.push_back(entry.first);
        if (tags.empty()) {
            std::map<std::pair<int, std::string>, std::string> found;
            for (const Game* game : playable)
                for (const std::string& tag : game->tags)
                    if (tag[0] == prefix) {
                        std::string label = filter_label(tag);
                        int rank = prefix == 'r' ? rating_rank(tag.substr(2)) : 0;
                        // With the tag: two may translate alike.
                        found[{rank, label + "\n" + tag}] = tag;
                    }
            for (const auto& entry : found) tags.push_back(entry.second);
        }

        for (const std::string& tag : tags) {
            auto hit = [&tag](const Game* game) { return has_tag(*game, tag); };
            // A pick stays listed even if the library no longer has it, so
            // it can always be unticked.
            if (!state.selected(tag) &&
                std::none_of(playable.begin(), playable.end(), hit))
                continue;
            group.options.push_back(
                {tag, filter_label(tag),
                 static_cast<int>(std::count_if(pool.begin(), pool.end(), hit))});
        }
        for (const std::string& tag : state.tags) {
            bool listed = std::any_of(
                group.options.begin(), group.options.end(),
                [&tag](const FilterOption& o) { return o.tag == tag; });
            if (tag[0] == prefix && !listed)
                group.options.push_back({tag, filter_label(tag), 0});
        }
        if (!group.options.empty()) groups.push_back(std::move(group));
    }
    return groups;
}

std::vector<int> browse_games(const std::vector<Game>& games,
                              const BrowseState& state,
                              const std::string& query_key) {
    struct Entry {
        int index;
        std::string title;
    };
    std::vector<Entry> entries;
    for (int i = 0; i < static_cast<int>(games.size()); ++i) {
        const Game& game = games[i];
        if (!game.playable() || !matches_query(game, query_key) ||
            !matches_tags(game, state))
            continue;
        entries.push_back(
            {i, upper(game.name.empty() ? game.title_id : game.name)});
    }

    // Each order compares what it can and reports a tie as 0, which falls
    // through to the title. Games missing the value always go last, in
    // ascending orders too -- "unknown" is neither oldest nor cheapest.
    auto by_text = [](const std::string& a, const std::string& b, bool desc) {
        if (a == b) return 0;
        if (a.empty() || b.empty()) return a.empty() ? 1 : -1;
        return (a < b) != desc ? -1 : 1;
    };
    auto by_number = [](double a, double b, bool desc) {
        if (a == b) return 0;
        if (a < 0 || b < 0) return a < 0 ? 1 : -1;
        return (a < b) != desc ? -1 : 1;
    };
    auto discount = [](const Game& game) {
        return game.msrp > 0 && game.price >= 0
                   ? (game.msrp - game.price) / game.msrp
                   : 0.0;
    };
    auto order = [&](const Game& a, const Game& b) {
        int c = 0;
        switch (state.sort) {
            case SortOrder::Popular:
                c = by_number(a.popular_rank > 0 ? a.popular_rank : -1,
                              b.popular_rank > 0 ? b.popular_rank : -1, false);
                if (c != 0) return c;
                [[fallthrough]];  // unranked games: newest additions first
            case SortOrder::RecentlyAdded:
                // Games that never were in a subscription (your own copies)
                // have no added date; they follow, newest release first.
                c = by_text(a.added, b.added, true);
                return c != 0 || !a.added.empty()
                           ? c
                           : by_text(a.released, b.released, true);
            case SortOrder::ReleaseNewest:
                return by_text(a.released, b.released, true);
            case SortOrder::ReleaseOldest:
                return by_text(a.released, b.released, false);
            case SortOrder::PriceLow:
                return by_number(a.price, b.price, false);
            case SortOrder::PriceHigh:
                return by_number(a.price, b.price, true);
            case SortOrder::Discount:
                return by_number(discount(a), discount(b), true);
            case SortOrder::TitleAZ:
            case SortOrder::TitleZA:
                break;
        }
        return 0;
    };
    std::stable_sort(entries.begin(), entries.end(),
                     [&](const Entry& a, const Entry& b) {
                         int c = order(games[a.index], games[b.index]);
                         if (c != 0) return c < 0;
                         return state.sort == SortOrder::TitleZA
                                    ? b.title < a.title
                                    : a.title < b.title;
                     });

    std::vector<int> indices;
    indices.reserve(entries.size());
    for (const Entry& entry : entries) indices.push_back(entry.index);
    return indices;
}

bool added_lately(const Game& game) {
    return game.added > day_from_now(-7) && game.added <= day_from_now(0);
}

bool leaving_soon(const Game& game) {
    // Checked against the clock rather than at download time, so a library
    // cached weeks ago does not keep announcing games that already left. The
    // upper bound drops the store's "never" (dates in 2099).
    return !game.leaving.empty() && game.leaving >= day_from_now(0) &&
           game.leaving <= day_from_now(60);
}

bool leaves_game_pass(const Game& game) {
    return game.in_subscription && !game.owned && leaving_soon(game);
}

std::string filter_label(const std::string& tag) {
    if (const char* label = fixed_label(tag)) return tr(label);
    return tr(tag.size() > 2 ? tag.substr(2) : tag);
}

std::string pretty_date(const std::string& iso) {
    static const char* const kMonths[12] = {"Jan", "Feb", "Mar", "Apr",
                                            "May", "Jun", "Jul", "Aug",
                                            "Sep", "Oct", "Nov", "Dec"};
    if (iso.size() < 10) return "";
    int month = std::atoi(iso.substr(5, 2).c_str());
    if (month < 1 || month > 12) return "";
    return std::to_string(std::atoi(iso.substr(8, 2).c_str())) + " " +
           tr(kMonths[month - 1]) + " " + iso.substr(0, 4);
}

}  // namespace gnx
