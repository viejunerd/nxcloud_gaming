// c++ -std=c++17 tests/cpp/update_check_test.cpp src/core/{update_check,http}.cpp -lcurl
//   a.out <empty folder> [owner/name]
// With a repository it also downloads its latest release, stopping on the way.
#include "../../src/core/update_check.hpp"

#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

static void write(const std::string& path, const std::string& bytes) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    std::fwrite(bytes.data(), 1, bytes.size(), file);
    std::fclose(file);
}

static bool exists(const std::string& path) {
    struct stat info;
    return stat(path.c_str(), &info) == 0;
}

static std::string nro(const char* name, const char* version) {
    std::string out(0x1000 + 0x38 + 0x4000, '\0');
    const uint32_t program = 0x1000;
    const uint64_t nacp[2] = {0x38, 0x4000};
    std::memcpy(&out[0x10], "NRO0", 4);
    std::memcpy(&out[0x18], &program, 4);
    std::memcpy(&out[0x1000], "ASET", 4);
    std::memcpy(&out[0x1018], nacp, sizeof(nacp));
    std::strcpy(&out[0x1038], name);
    std::strcpy(&out[0x1038 + 0x200], "viejunerd");
    std::strcpy(&out[0x1038 + 0x3060], version);
    return out;
}

static void from_github(const std::string& folder, const std::string& repository) {
    for (const char* asset : {"nxcloud-gaming-switch2.nro", "nxcloud-gaming.nro"}) {
        const std::string file = folder + "/down-" + asset;
        {
            Updater same(repository, asset, "999.0.0", file);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            CHECK(same.status().state == Updater::State::None);
        }
        Updater updater(repository, asset, "0.0.1", file);
        bool stopped = false;
        Updater::Status now;
        for (int i = 0; i < 1200; ++i) {
            now = updater.status();
            if (now.state == Updater::State::Ready ||
                now.state == Updater::State::Available) break;
            if (!stopped && now.percent >= 20) {
                stopped = true;
                updater.allow(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(700));
                const int at = updater.status().percent;
                std::this_thread::sleep_for(std::chrono::milliseconds(700));
                CHECK(updater.status().percent == at && at < 100);
                std::printf("  stopped at %d %%\n", at);
                updater.allow(true);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        CHECK(stopped);
        CHECK(now.state == Updater::State::Ready);
        const NroInfo info = nro_info(file);
        CHECK(info.version == now.version);
        std::printf("  %s: %s %s, by %s\n", asset, info.name.c_str(),
                    info.version.c_str(), info.author.c_str());
    }
    Http http;
    CHECK(latest_release(http, "nobody-x/no-such-repo-x", "a").version.empty());
    const Release other = latest_release(http, repository, "no-such-file");
    CHECK(!other.version.empty() && other.url.empty());
}

int main(int argc, char** argv) {
    CHECK(is_newer_version("v1.10.0", "1.9.9"));
    CHECK(is_newer_version("2", "1.9.9"));
    CHECK(is_newer_version("v1.3.1pre1-switch2", "1.3.0"));
    CHECK(!is_newer_version("v1.3.0", "1.3.0"));
    CHECK(!is_newer_version("v1.0.31pre1-switch2", "1.3.0"));
    CHECK(!is_newer_version("", "1.3.0"));
    CHECK(!is_newer_version("latest", "1.3.0"));
    if (argc < 2) return std::puts("a folder is needed"), 1;
    const std::string folder = argv[1];
    const std::string self = folder + "/app.nro", update = folder + "/new.nro";

    write(self, "");
    CHECK(file_sha256(self) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    write(self, "abc");
    CHECK(file_sha256(self) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    write(self, std::string(1000000, 'a'));
    CHECK(file_sha256(self) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(file_sha256(folder + "/none").empty());

    CHECK(nro_info(self).name.empty() && nro_info(folder + "/none").name.empty());
    write(self, nro("NXCloud Gaming", "1.4.0"));
    CHECK(nro_info(self).version == "1.4.0" && nro_info(self).author == "viejunerd");
    write(update, nro("NXCloud Gaming", "1.4.0"));
    CHECK(!can_install(update, self));  // the same
    write(update, nro("Another", "9.0.0"));
    CHECK(!can_install(update, self));
    write(update, nro("NXCloud Gaming", "1.5.0").substr(0, 0x2000));  // cut
    CHECK(!can_install(update, self));
    write(update, nro("NXCloud Gaming", "1.5.0"));
    CHECK(can_install(update, self) && !can_install(update, folder + "/none"));
    CHECK(!install_update(folder + "/none", self));  // and it is still there
    CHECK(nro_info(self).version == "1.4.0" && !exists(self + ".old"));
    CHECK(install_update(update, self));
    CHECK(nro_info(self).version == "1.5.0");
    CHECK(!exists(update) && !exists(self + ".old"));

    if (argc > 2) from_github(folder, argv[2]);
    std::printf("%s\n", failures ? "FAILED" : "update check OK");
    return failures != 0;
}
