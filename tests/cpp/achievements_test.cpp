// c++ -std=c++17 tests/cpp/achievements_test.cpp src/core/{achievements,http}.cpp -lcurl
#include "../../src/core/achievements.hpp"

#include <cstdio>

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

int main() {
    AchievementList list;
    CHECK(parse_achievements(R"({"achievements":[
      {"name":"Half way","progressState":"InProgress","isSecret":false,
       "description":"Done it","lockedDescription":"Do it",
       "progression":{"requirements":[{"current":"25","target":"50"}],
                      "timeUnlocked":"0001-01-01T00:00:00.0000000Z"},
       "rarity":{"currentCategory":"Rare","currentPercentage":7.5},
       "mediaAssets":[{"type":"Art","url":"https://a/b"},{"type":"Icon",
         "url":"http://images-eds-ssl.xboxlive.com/image?url=abc"}],
       "rewards":[{"type":"Gamerscore","value":"30"}]},
      {"name":"First","progressState":"Achieved","isSecret":true,
       "description":"Began","progression":{"timeUnlocked":"2026-01-02T10:00:00Z"},
       "rewards":[{"type":"Gamerscore","value":"10"},{"type":"Art","value":"x"}]},
      {"name":"Later","progressState":"Achieved","description":"Went on",
       "mediaAssets":[{"type":"Icon","url":"https://elsewhere/x.png"},4],
       "rarity":{"currentPercentage":"x"},
       "progression":{"timeUnlocked":"2026-03-04T10:00:00Z"},"rewards":null},
      {"name":"The end","progressState":"NotStarted","isSecret":true,
       "mediaAssets":[{"type":"Icon",
         "url":"https://images-eds-ssl.xboxlive.com/image?url=spoiler"}],
       "description":"Spoiler","rewards":[{"type":"Gamerscore","value":100}]},
      7]})", list));
    CHECK(list.all.size() == 4 && list.unlocked == 2);
    CHECK(list.score == 10 && list.max_score == 140);
    if (list.all.size() == 4) {
        CHECK(list.all[0].name == "Later" && list.all[0].date == "2026-03-04");
        CHECK(list.all[1].name == "First" && list.all[1].description == "Began");
        CHECK(list.all[2].name == "Half way" && list.all[2].percent == 50 &&
              list.all[2].description == "Do it" && list.all[2].date.empty());
        CHECK(list.all[2].rarity == 7.5 &&
              list.all[2].icon == "https://images-eds-ssl.xboxlive.com/"
                                  "image?url=abc&w=240&h=240&format=jpg");
        CHECK(list.all[0].rarity == 0 && list.all[0].icon.empty());
        CHECK(list.all[3].icon.empty());
        CHECK(list.all[3].secret && list.all[3].name.empty() &&
              list.all[3].description.empty() && list.all[3].score == 100);
    }
    CHECK(parse_achievements(R"({"achievements":[]})", list) && list.all.empty());
    for (const char* bad : {"", "[]", "null", "<html>", "{}",
                            R"({"achievements":{}})"})
        CHECK(!parse_achievements(bad, list));
    CHECK(parse_achievements(
        R"({"achievements":[{"name":3,"rewards":[1],"progression":[],"isSecret":"x"}]})",
        list));
    {   // The new ones: there before and locked, unlocked now.
        auto one = [](const char* id, bool unlocked) {
            Achievement a;
            a.id = id;
            a.name = id;
            a.unlocked = unlocked;
            return a;
        };
        AchievementList before, now;
        before.all = {one("1", true), one("2", false), one("3", false),
                      one("", false)};
        now.all = {one("2", true), one("1", true), one("3", false),
                   one("4", true), one("", true)};
        const auto won = newly_unlocked(before, now);
        CHECK(won.size() == 1 && won[0].id == "2");
        CHECK(newly_unlocked(now, now).empty());
        CHECK(newly_unlocked({}, now).empty());
    }
    const std::string site = "https://www.trueachievements.com/deeplink/";
    CHECK(guide_url("1234567", "12") == site + "1234567/12");
    CHECK(guide_url("1234567", "") == site + "1234567");
    CHECK(guide_url("1234567", "a/b") == site + "1234567");
    CHECK(guide_url("", "12").empty() && guide_url("x?y", "12").empty());
    std::printf(failures ? "%d failed\n" : "achievements OK\n", failures);
    return failures != 0;
}
