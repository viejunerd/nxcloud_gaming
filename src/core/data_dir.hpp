// Where everything the app keeps is: its folder on the SD card.
#pragma once

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace gnx {

// Until 1.1.0 the app was called green-nx, and so was its folder. The first
// time the new name runs it takes the old folder over whole: sign-in,
// favorites, settings and styles stay. If that fails, the old one stays in use.
inline const std::string& data_dir() {
    static const std::string dir = [] {
#ifdef __SWITCH__
        const std::string now = "sdmc:/switch/nxcloud-gaming";
        const std::string before = "sdmc:/switch/green-nx";
#else
        const char* home = std::getenv("HOME");
        const std::string base = home ? home : ".";
        const std::string now = base + "/.nxcloud-gaming";
        const std::string before = base + "/.green-nx";
#endif
        struct stat info;
        if (stat(now.c_str(), &info) != 0 && stat(before.c_str(), &info) == 0 &&
            std::rename(before.c_str(), now.c_str()) != 0)
            return before;
        mkdir(now.c_str(), 0755);
        return now;
    }();
    return dir;
}

}  // namespace gnx
