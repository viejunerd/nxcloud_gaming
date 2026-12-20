#include "cloud_servers.hpp"

#include <algorithm>
#include <cctype>

#include "../../vendor/json.hpp"
#include "http.hpp"

using nlohmann::json;

namespace gnx {

std::vector<CloudServer> parse_servers(const std::string& body) {
    std::vector<CloudServer> servers;
    const json data = json::parse(body, nullptr, false);
    if (!data.is_object()) return servers;
    auto settings = data.find("offeringSettings");
    if (settings == data.end() || !settings->is_object()) return servers;
    auto regions = settings->find("regions");
    if (regions == settings->end() || !regions->is_array()) return servers;
    auto text = [](const json& from, const char* key) {
        auto value = from.find(key);
        return value != from.end() && value->is_string()
                   ? value->get<std::string>()
                   : std::string();
    };
    for (const json& region : *regions) {
        if (!region.is_object()) continue;
        CloudServer one;
        one.name = text(region, "name");
        one.host = text(region, "baseUri");
        while (!one.host.empty() && one.host.back() == '/') one.host.pop_back();
        auto chosen = region.find("isDefault");
        one.automatic = chosen != region.end() && chosen->is_boolean() &&
                        chosen->get<bool>();
        // The sign-in goes with every request: only where it is meant to.
        if (one.host.rfind("https://", 0) == 0) servers.push_back(one);
    }
    return servers;
}

const CloudServer* choose_server(const std::vector<CloudServer>& servers,
                                 const std::string& wanted) {
    const CloudServer* automatic = nullptr;
    for (const CloudServer& one : servers) {
        if (!wanted.empty() && one.name == wanted) return &one;
        if (one.automatic && !automatic) automatic = &one;
    }
    return automatic;
}

ServerPlace server_place(const std::string& name) {
    std::string key;
    for (char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)))
            key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const struct {
        const char* name;
        ServerPlace place;
    } kPlaces[] = {
        {"eastus", {"Virginia", "United States"}},
        {"eastus2", {"Virginia 2", "United States"}},
        {"northcentralus", {"Illinois", "United States"}},
        {"southcentralus", {"Texas", "United States"}},
        {"westus", {"California", "United States"}},
        {"westus2", {"Washington", "United States"}},
        {"westus3", {"Arizona", "United States"}},
        {"mexicocentral", {"Querétaro", "Mexico"}},
        {"brazilsouth", {"São Paulo", "Brazil"}},
        {"chilecentral", {"Santiago", "Chile"}},
        {"uksouth", {"London", "United Kingdom"}},
        {"westeurope", {"Amsterdam", "Netherlands"}},
        {"swedencentral", {"Gävle", "Sweden"}},
        {"japaneast", {"Tokyo", "Japan"}},
        {"koreacentral", {"Seoul", "Korea"}},
        {"centralindia", {"Pune", "India"}},
        {"southindia", {"Chennai", "India"}},
        {"australiaeast", {"Sydney", "Australia"}},
        {"australiasoutheast", {"Melbourne", "Australia"}}};
    for (const auto& one : kPlaces)
        if (key == one.name) return one.place;
    return {};
}

int parse_queue(const std::string& body) {
    const json data = json::parse(body, nullptr, false);
    if (!data.is_object()) return -1;
    // The allocation is the queue; the total also has the minute that getting a
    // console ready takes, with nobody in front too.
    for (const char* key : {"estimatedAllocationTimeInSeconds",
                            "estimatedTotalWaitTimeInSeconds"}) {
        auto value = data.find(key);
        if (value != data.end() && value->is_number())
            return static_cast<int>(
                std::clamp(value->get<double>(), 0.0, 24 * 3600.0));
    }
    return -1;
}

int fetch_queue(Http& http, const std::string& host, const std::string& token,
                const std::string& title_id) {
    const HttpResponse response =
        http.get(host + "/v1/waittime/" + Http::urlencode(title_id),
                 {"Authorization: Bearer " + token});
    return response.ok() ? parse_queue(response.body) : -1;
}

}  // namespace gnx
