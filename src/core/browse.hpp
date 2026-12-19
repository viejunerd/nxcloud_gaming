#pragma once

#include <string>
#include <vector>

#include "catalog.hpp"
#include "http.hpp"

namespace gnx {

// Sorting and filtering for the library's Browse tab, with the same choices
// xbox.com offers. Everything runs on metadata already in memory: one fetch
// per library refresh, then no network at all while the user plays with it.

// Sort orders, in the order the panel lists them. The values are persisted,
// so new ones only ever go at the end.
enum class SortOrder {
    RecentlyAdded, ReleaseNewest, ReleaseOldest, TitleAZ, TitleZA,
    Popular, PriceLow, PriceHigh, Discount
};
constexpr int kSortOrders = 9;
extern const char* const kSortLabels[kSortOrders];

// A selectable filter value. Tags are "<group letter>:<value>", e.g.
// "g:Shooter" or "m:SinglePlayer"; the same strings sit in Game::tags.
struct FilterOption {
    std::string tag;
    std::string label;
    int count = 0;  // games it would show, given the other groups' picks
};

struct FilterGroup {
    std::string title;
    char prefix;
    std::vector<FilterOption> options;
};

// What the user picked. Within a group any pick matches (Shooter or Racing);
// across groups all must (... and Single player).
struct BrowseState {
    SortOrder sort = SortOrder::RecentlyAdded;
    std::vector<std::string> tags;

    bool selected(const std::string& tag) const;
    void toggle(const std::string& tag);
    int selected_in(char prefix) const;
};

// Fills the store metadata the filters need (genres, dates, features...) from
// the Game Pass catalog, which is public. It also carries the display name
// and poster, so games resolved here need no fetch_names() round trip -- at
// ~11 KB per product instead of ~53 KB. Best-effort: a batch that fails just
// leaves its games without details.
void fetch_details(Http& http, const std::vector<Game*>& games,
                   const std::string& market = "US",
                   const std::string& language = "en-US");

// The filter groups that make sense for this library: only values at least
// one playable game has. Counts honour the current picks and search query.
std::vector<FilterGroup> build_filter_groups(const std::vector<Game>& games,
                                             const BrowseState& state,
                                             const std::string& query_key);

// Indices of the playable games matching the state and query, sorted.
std::vector<int> browse_games(const std::vector<Game>& games,
                              const BrowseState& state,
                              const std::string& query_key);

// The game joined the subscription less than a week ago.
bool added_lately(const Game& game);

// The game has an announced exit from the subscription in the next weeks.
bool leaving_soon(const Game& game);

// ... and that is what will take it from this account.
bool leaves_game_pass(const Game& game);

// "g:Shooter" -> "Shooter", "l:es-ES" -> "Spanish (Spain)".
std::string filter_label(const std::string& tag);

// "2026-12-10" -> "10 Dec 2026"; empty in, empty out.
std::string pretty_date(const std::string& iso);

}  // namespace gnx
