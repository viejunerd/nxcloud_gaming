// c++ -std=c++17 tests/cpp/cloud_servers_test.cpp src/core/cloud_servers.cpp
//     src/core/http.cpp -lcurl
#include "../../src/core/cloud_servers.hpp"

#include <cstdio>

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

int main() {
    const auto servers = parse_servers(R"({"gsToken": "x", "offeringSettings": {
        "regions": [
            {"name": "EastUS", "baseUri": "https://eus.example.com/", "isDefault": false},
            {"name": "WestEurope", "baseUri": "https://weu.example.com", "isDefault": true},
            {"name": "Plain", "baseUri": "http://plain.example.com"},
            {"name": "Broken", "baseUri": 7, "isDefault": "yes"},
            "nothing",
            {"name": "MarsNorth", "baseUri": "https://mars.example.com"}]}})");
    CHECK(servers.size() == 3);
    CHECK(servers[0].name == "EastUS" && servers[0].host == "https://eus.example.com");
    CHECK(!servers[0].automatic && servers[1].automatic);
    CHECK(choose_server(servers, "")->name == "WestEurope");
    CHECK(choose_server(servers, "EastUS")->name == "EastUS");
    CHECK(choose_server(servers, "Gone")->name == "WestEurope");
    CHECK(choose_server({}, "EastUS") == nullptr);
    for (const char* bad : {"", "[]", "{}", "{\"offeringSettings\": 3}",
                            "{\"offeringSettings\": {\"regions\": {}}}"})
        CHECK(parse_servers(bad).empty());

    CHECK(std::string(server_place("WestEurope").place) == "Amsterdam");
    CHECK(std::string(server_place("EASTUS2").country) == "United States");
    CHECK(!*server_place("MarsNorth").place && !*server_place("").country);

    CHECK(parse_queue(R"({"estimatedProvisioningTimeInSeconds": 45,
        "estimatedAllocationTimeInSeconds": 0,
        "estimatedTotalWaitTimeInSeconds": 45})") == 0);
    CHECK(parse_queue(R"({"estimatedAllocationTimeInSeconds": 610.5,
        "estimatedTotalWaitTimeInSeconds": 655})") == 610);
    CHECK(parse_queue(R"({"estimatedTotalWaitTimeInSeconds": 90})") == 90);
    CHECK(parse_queue(R"({"estimatedAllocationTimeInSeconds": -5})") == 0);
    CHECK(parse_queue(R"({"estimatedAllocationTimeInSeconds": 1e300})") == 86400);
    for (const char* bad : {"", "[]", "{}",
                            R"({"estimatedAllocationTimeInSeconds": null})"})
        CHECK(parse_queue(bad) == -1);
    std::puts(failures ? "cloud_servers: FAILED" : "cloud_servers: ok");
    return failures != 0;
}
