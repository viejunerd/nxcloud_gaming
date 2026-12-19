#include "update_check.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "../../vendor/json.hpp"

namespace gnx {

namespace {

constexpr const char* kAppName = "NXCloud Gaming";  // APP_TITLE
constexpr int kTries = 5;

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

struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;

long long file_size(const std::string& path) {
    struct stat info;
    return stat(path.c_str(), &info) == 0 ? static_cast<long long>(info.st_size)
                                          : -1;
}

class Sha256 {
public:
    void add(const uint8_t* data, size_t size) {
        length_ += size;
        while (size > 0) {
            const size_t part = std::min(size, sizeof(block_) - used_);
            std::memcpy(block_ + used_, data, part);
            used_ += part;
            data += part;
            size -= part;
            if (used_ == sizeof(block_)) turn();
        }
    }

    std::string hex() {
        const uint64_t bits = length_ * 8;
        const uint8_t one = 0x80, zero = 0;
        add(&one, 1);
        while (used_ != 56) add(&zero, 1);
        uint8_t tail[8];
        for (int i = 0; i < 8; ++i)
            tail[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        add(tail, 8);
        std::string out;
        char word[9];
        for (uint32_t h : state_) {
            std::snprintf(word, sizeof(word), "%08x", static_cast<unsigned>(h));
            out += word;
        }
        return out;
    }

private:
    static uint32_t turned(uint32_t x, int n) { return x >> n | x << (32 - n); }

    void turn() {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b,
            0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
            0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7,
            0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
            0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152,
            0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
            0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
            0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
            0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
            0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
            0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
            0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = static_cast<uint32_t>(block_[4 * i]) << 24 |
                   static_cast<uint32_t>(block_[4 * i + 1]) << 16 |
                   static_cast<uint32_t>(block_[4 * i + 2]) << 8 |
                   block_[4 * i + 3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + w[i - 7] +
                   (turned(w[i - 15], 7) ^ turned(w[i - 15], 18) ^
                    w[i - 15] >> 3) +
                   (turned(w[i - 2], 17) ^ turned(w[i - 2], 19) ^
                    w[i - 2] >> 10);
        uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3],
                 e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 =
                h + (turned(e, 6) ^ turned(e, 11) ^ turned(e, 25)) +
                ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 =
                (turned(a, 2) ^ turned(a, 13) ^ turned(a, 22)) +
                ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        const uint32_t add[8] = {a, b, c, d, e, f, g, h};
        for (int i = 0; i < 8; ++i) state_[i] += add[i];
        used_ = 0;
    }

    std::array<uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                   0xa54ff53a, 0x510e527f, 0x9b05688c,
                                   0x1f83d9ab, 0x5be0cd19};
    uint8_t block_[64];
    size_t used_ = 0;
    uint64_t length_ = 0;
};

}  // namespace

bool is_newer_version(const std::string& tag, const std::string& current) {
    return version_of(tag) > version_of(current);
}

std::string file_sha256(const std::string& path) {
    File file(std::fopen(path.c_str(), "rb"));
    if (!file) return "";
    std::vector<uint8_t> buffer(256 * 1024);
    Sha256 hash;
    while (size_t got = std::fread(buffer.data(), 1, buffer.size(), file.get()))
        hash.add(buffer.data(), got);
    return std::ferror(file.get()) ? "" : hash.hex();
}

NroInfo nro_info(const std::string& path) {
    File file(std::fopen(path.c_str(), "rb"));
    if (!file) return {};
    auto read = [&file](uint64_t at, void* out, size_t size) {
        return at < 0x40000000 &&
               std::fseek(file.get(), static_cast<long>(at), SEEK_SET) == 0 &&
               std::fread(out, 1, size, file.get()) == size;
    };
    char magic[4];
    uint32_t size = 0;  // of the program; what the loader does not read follows
    uint64_t nacp[2] = {};  // where it is from there, and its size
    if (!read(0x10, magic, 4) || std::memcmp(magic, "NRO0", 4) != 0 ||
        !read(0x18, &size, 4) || !read(size, magic, 4) ||
        std::memcmp(magic, "ASET", 4) != 0 ||
        !read(size + uint64_t{0x18}, nacp, sizeof(nacp)) || nacp[1] < 0x4000 ||
        nacp[0] > 0x40000000)
        return {};
    char name[0x201] = {}, author[0x101] = {}, version[0x11] = {};
    const uint64_t at = size + nacp[0];
    if (!read(at, name, 0x200) || !read(at + 0x200, author, 0x100) ||
        !read(at + 0x3060, version, 0x10))
        return {};
    return {name, author, version};
}

Release latest_release(Http& http, const std::string& repository,
                       const std::string& asset) {
    HttpResponse response =
        http.get("https://api.github.com/repos/" + repository +
                     "/releases/latest",
                 {"Accept: application/vnd.github+json",
                  "User-Agent: nxcloud-gaming"});
    Release release;
    if (!response.ok()) return release;
    using nlohmann::json;
    const json data = json::parse(response.body, nullptr, false);
    auto text = [](const json& from, const char* key) {
        auto found = from.find(key);
        return found != from.end() && found->is_string()
                   ? found->get<std::string>()
                   : std::string();
    };
    if (!data.is_object()) return release;
    release.version = text(data, "tag_name");
    if (!release.version.empty() && release.version[0] == 'v')
        release.version.erase(0, 1);
    auto assets = data.find("assets");
    if (assets == data.end() || !assets->is_array()) return release;
    const std::string place =
        "https://github.com/" + repository + "/releases/download/";
    const std::string kind = "sha256:";
    for (const json& one : *assets) {
        if (!one.is_object() || text(one, "name") != asset) continue;
        const std::string url = text(one, "browser_download_url");
        const std::string digest = text(one, "digest");
        auto size = one.find("size");
        // Without its sum it could not be told whether it came whole.
        if (url.compare(0, place.size(), place) != 0 ||
            digest.compare(0, kind.size(), kind) != 0 || size == one.end() ||
            !size->is_number_integer())
            continue;
        release.url = url;
        release.sha256 = digest.substr(kind.size());
        release.size = size->get<long long>();
    }
    return release;
}

bool can_install(const std::string& update, const std::string& self) {
    const NroInfo next = nro_info(update), now = nro_info(self);
    return next.name == kAppName && now.name == kAppName &&
           is_newer_version(next.version, now.version);
}

bool install_update(const std::string& update, const std::string& self) {
    // The card's file system does not rename over a file that exists.
    const std::string before = self + ".old";
    std::remove(before.c_str());
    if (std::rename(self.c_str(), before.c_str()) != 0) return false;
    if (std::rename(update.c_str(), self.c_str()) != 0) {
        std::rename(before.c_str(), self.c_str());
        return false;
    }
    std::remove(before.c_str());
    return true;
}

Updater::Updater(std::string repository, std::string asset, std::string current,
                 std::string file)
    : repository_(std::move(repository)),
      asset_(std::move(asset)),
      current_(std::move(current)),
      file_(std::move(file)) {
    if (!repository_.empty()) thread_ = std::thread(&Updater::run, this);
}

Updater::~Updater() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Updater::allow(bool allowed) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (allowed_ == allowed) return;
    allowed_ = allowed;
    stop_ = quit_ || !allowed;
    wake_.notify_all();
}

Updater::Status Updater::status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void Updater::set(State state, int percent) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.percent = percent;
}

bool Updater::wait_allowed(int seconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (seconds > 0)
        wake_.wait_for(lock, std::chrono::seconds(seconds),
                       [this] { return quit_; });
    wake_.wait(lock, [this] { return quit_ || allowed_; });
    return !quit_;
}

// Once, from what there is of the file on. True: it is whole and right.
bool Updater::download(Http& http, const Release& release) {
    const std::string part = file_ + ".part";
    long long have = std::max(0LL, file_size(part));
    if (have > release.size) {
        std::remove(part.c_str());
        have = 0;
    }
    if (have < release.size) {
        File out(std::fopen(part.c_str(), have > 0 ? "ab" : "wb"));
        if (!out) return false;
        http.download(release.url, out.get(), have,
                      [this, &release](long long got) {
                          set(State::Downloading,
                              static_cast<int>(got * 100 / release.size));
                      });
        if (std::fclose(out.release()) != 0) return false;
    }
    // What was left there can be of another version: the sum tells.
    if (file_size(part) != release.size ||
        file_sha256(part) != release.sha256 ||
        nro_info(part).name != kAppName) {
        std::remove(part.c_str());
        return false;
    }
    std::remove(file_.c_str());
    return std::rename(part.c_str(), file_.c_str()) == 0;
}

void Updater::run() {
    // No exception leaves the thread: with no connection, or a full card, the
    // app goes on as it was.
    try {
        Http http;
        http.set_abort_flag(&stop_);
        Release release;
        for (int tries = 0; tries < kTries;) {
            if (!wait_allowed(tries > 0 ? 5 : 0)) return;
            try {
                release = latest_release(http, repository_, asset_);
                break;
            } catch (const std::exception&) {
                if (!stop_) ++tries;
            }
        }
        if (!is_newer_version(release.version, current_)) return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.version = release.version;
        }
        if (file_.empty() || release.url.empty() || release.size <= 0)
            return set(State::Available);
        if (file_size(file_) == release.size &&
            file_sha256(file_) == release.sha256)
            return set(State::Ready, 100);  // of another time, not installed
        set(State::Downloading);
        for (int tries = 0; tries < kTries;) {
            if (!wait_allowed(tries > 0 ? 5 : 0)) return;
            try {
                if (download(http, release)) return set(State::Ready, 100);
                ++tries;
            } catch (const std::exception&) {
                if (!stop_) ++tries;
            }
        }
        set(State::Available);
    } catch (const std::exception&) {
    }
}

}  // namespace gnx
