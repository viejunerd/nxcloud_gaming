// Newer versions of the app: whether there is one, its download, and putting it
// in the place of the one that runs.
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "http.hpp"

namespace gnx {

// Whether `tag` ("v1.10.2", "1.3.0pre1-switch2") is a later version than
// `current` ("1.9.0"). Only the numbers count.
bool is_newer_version(const std::string& tag, const std::string& current);

// A file's SHA-256 in hexadecimal, or "" if it cannot be read.
std::string file_sha256(const std::string& path);

// What an .nro says of itself; empty if the file is not one.
struct NroInfo {
    std::string name, author, version;
};
NroInfo nro_info(const std::string& path);

struct Release {
    std::string version;  // without its "v"; "" = there is none
    std::string url;      // of the file asked for, "" if it is not in it
    std::string sha256;
    long long size = 0;
};

// The latest release of a GitHub repository ("owner/name"), with its file
// called `asset`.
Release latest_release(Http& http, const std::string& repository,
                       const std::string& asset);

// Whether the app at `self` can be replaced by the .nro at `update`: both are
// this app, and the second one is newer.
bool can_install(const std::string& update, const std::string& self);

// Puts `update` where `self` is. If it cannot, `self` stays as it was.
bool install_update(const std::string& update, const std::string& self);

// Asks once, off the UI thread, and downloads what there is. With no repository
// it does nothing.
class Updater {
public:
    enum class State {
        None,         // not known yet, or this is the latest
        Available,    // there is one, not to be downloaded: no place for it
        Downloading,
        Ready,        // at `file`, checked
    };
    struct Status {
        State state = State::None;
        std::string version;
        int percent = 0;
    };

    // `file` is where the download goes; "" only tells there is a version.
    Updater(std::string repository, std::string asset, std::string current,
            std::string file);
    ~Updater();

    // The network is for something else while not allowed: the download stops,
    // and goes on from there later. It starts allowed.
    void allow(bool allowed);

    Status status();

private:
    void run();
    bool download(Http& http, const Release& release);
    bool wait_allowed(int seconds);  // false: the app is closing
    void set(State state, int percent = 0);

    const std::string repository_, asset_, current_, file_;
    std::atomic<bool> stop_{false};  // ends the transfer in course
    std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;      // with mutex_, as the rest
    bool allowed_ = true;
    Status status_;
    std::thread thread_;
};

}  // namespace gnx
