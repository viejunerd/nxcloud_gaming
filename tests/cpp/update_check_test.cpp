// c++ -std=c++17 tests/cpp/update_check_test.cpp src/core/{update_check,http}.cpp -lcurl
// With an "owner/name" it also asks GitHub for it.
#include "../../src/core/update_check.hpp"

#include <cstdio>

using gnx::is_newer_version;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

int main(int argc, char** argv) {
    CHECK(is_newer_version("v1.10.0", "1.9.9"));
    CHECK(is_newer_version("2", "1.9.9"));
    CHECK(is_newer_version("v1.3.1pre1-switch2", "1.3.0"));
    CHECK(!is_newer_version("v1.3.0", "1.3.0"));
    CHECK(!is_newer_version("v1.0.31pre1-switch2", "1.3.0"));
    CHECK(!is_newer_version("", "1.3.0"));
    CHECK(!is_newer_version("latest", "1.3.0"));
    if (argc > 1) {
        gnx::Http http;
        const std::string tag = gnx::latest_release(http, argv[1]);
        std::printf("%s: \"%s\"\n", argv[1], tag.c_str());
        CHECK(!tag.empty());
        CHECK(gnx::latest_release(http, "nobody-x/no-such-repo-x").empty());
    }
    std::printf("%s\n", failures ? "FAILED" : "update check OK");
    return failures != 0;
}
