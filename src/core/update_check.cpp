#include "update_check.hpp"

#include <array>
#include <cstdlib>

#include "../../vendor/json.hpp"

namespace gnx {

namespace {

std::array<long, 3> version_of(const std::string& text) {
    std::array<long, 3> numbers{};
    const size_t start = text.find_first_of("0123456789");
    if (start == std::string::npos) return numbers;
    const char* at = text.c_str() + start;
    for (long& number : numbers) {
        char* end = nullptr;
        number = std::strtol(at, &end, 10);
        if (end == at || *end != '.') break;
        at = end + 1;
    }
    return numbers;
}

}  // namespace

bool is_newer_version(const std::string& tag, const std::string& current) {
    return version_of(tag) > version_of(current);
}

std::string latest_release(Http& http, const std::string& repository) {
    HttpResponse response =
        http.get("https://api.github.com/repos/" + repository +
                     "/releases/latest",
                 {"Accept: application/vnd.github+json",
                  "User-Agent: nxcloud-gaming"});
    if (!response.ok()) return "";
    const nlohmann::json data =
        nlohmann::json::parse(response.body, nullptr, false);
    if (!data.is_object()) return "";
    auto tag = data.find("tag_name");
    return tag != data.end() && tag->is_string() ? tag->get<std::string>() : "";
}

UpdateCheck::UpdateCheck(std::string repository, std::string current) {
    if (repository.empty()) return;
    thread_ = std::thread([this, repository, current] {
        try {
            Http http;
            http.set_abort_flag(&quit_);
            std::string tag = latest_release(http, repository);
            if (!is_newer_version(tag, current)) return;
            if (tag[0] == 'v') tag.erase(0, 1);
            std::lock_guard<std::mutex> lock(mutex_);
            available_ = tag;
        } catch (const std::exception&) {
            // No connection: it is asked again the next time the app starts.
        }
    });
}

UpdateCheck::~UpdateCheck() {
    quit_ = true;
    if (thread_.joinable()) thread_.join();
}

std::string UpdateCheck::available() {
    std::lock_guard<std::mutex> lock(mutex_);
    return available_;
}

}  // namespace gnx
