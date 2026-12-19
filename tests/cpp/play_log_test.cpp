// c++ -std=c++17 tests/cpp/play_log_test.cpp src/core/{play_log,browse,i18n,catalog,http}.cpp -lcurl
#include "../../src/core/play_log.hpp"

#include <cstdio>
#include <fstream>

#include "../../src/core/i18n.hpp"

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

int main(int, char** argv) {
    const std::string path = std::string(argv[1]) + "/playtime.json";
    const std::int64_t noon = 1750075200;  // 16 June 2025, 12:00 UTC
    std::uint64_t ms = 1000;
    auto run = [&](PlayLog& log, const char* id, int seconds) {
        for (int i = 0; i < seconds * 10; ++i) log.tick(id, ms += 100, noon);
    };

    PlayLog log;
    log.load(path);  // nothing there yet
    CHECK(log.of("A").seconds == 0 && log.of("A").last == 0);
    run(log, "", 100);
    run(log, "A", 90);
    log.tick("", ms += 100, noon);
    CHECK(log.of("A").seconds == 90 && log.of("A").last == noon);
    run(log, "", 100);  // menus don't count
    CHECK(log.of("A").seconds == 90);

    run(log, "B", 30);
    log.tick("B", ms += 3600 * 1000, noon);  // an hour asleep
    run(log, "B", 30);
    run(log, "A", 10);  // straight from one to the other
    log.tick("", ms += 100, noon + 60);
    CHECK(log.of("B").seconds >= 59 && log.of("B").seconds <= 61);
    CHECK(log.of("A").seconds >= 99 && log.of("A").seconds <= 101);

    PlayLog again;  // what was saved
    again.load(path);
    CHECK(again.of("A").seconds == log.of("A").seconds);
    CHECK(again.of("A").last == noon + 60);
    run(again, "C", 16 * 60);  // the app dies in the middle: up to 5 min lost
    PlayLog after;
    after.load(path);
    CHECK(after.of("C").seconds >= 15 * 60 - 1);

    std::rename(path.c_str(), (path + ".new").c_str());  // cut while saving
    after.load(path);
    CHECK(after.of("C").seconds >= 15 * 60 - 1);
    std::ofstream(path) << "{\"A\":[1";  // half a file
    after.load(path);
    CHECK(after.of("C").seconds >= 15 * 60 - 1);
    std::ofstream(path) << "{\"A\":[\"x\",2],\"B\":7,\"C\":[5,6]}";
    after.load(path);
    CHECK(after.of("A").seconds == 0 && after.of("C").seconds == 5);

    CHECK(played_text(59) == "" && played_text(60) == "1 min");
    CHECK(played_text(3600) == "1 h" && played_text(12000) == "3 h 20 min");
    CHECK(last_played_text(0, noon) == "");
    CHECK(last_played_text(noon - 60, noon) == "today");
    CHECK(last_played_text(noon - 86400, noon) == "yesterday");
    CHECK(last_played_text(noon - 5 * 86400, noon) == "5 days ago");
    CHECK(last_played_text(noon + 86400, noon) == "today");  // clock set back
    CHECK(last_played_text(noon - 60 * 86400, noon) == "17 Apr 2025");
    set_ui_language(1);
    CHECK(last_played_text(noon - 5 * 86400, noon) == "hace 5 días");
    std::printf("%s\n", failures ? "FAILED" : "play log OK");
    return failures != 0;
}
