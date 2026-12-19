// Is there a newer version of the app published?
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "http.hpp"

namespace gnx {

// Whether `tag` ("v1.10.2", "1.3.0pre1-switch2") is a later version than
// `current` ("1.9.0"). Only the numbers count.
bool is_newer_version(const std::string& tag, const std::string& current);

// The latest release of a GitHub repository ("owner/name"), or "".
std::string latest_release(Http& http, const std::string& repository);

// Asks once, off the UI thread. With no repository it does nothing: that is
// how the app is when it was not built by its repository's release workflow.
class UpdateCheck {
public:
    UpdateCheck(std::string repository, std::string current);
    ~UpdateCheck();

    // The version there is to get, without its "v"; "" while not known or if
    // this is the latest.
    std::string available();

private:
    std::atomic<bool> quit_{false};
    std::mutex mutex_;
    std::string available_;
    std::thread thread_;
};

}  // namespace gnx
