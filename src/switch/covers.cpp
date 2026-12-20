#include "covers.hpp"

#include <SDL2/SDL_image.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "../core/http.hpp"

namespace gnx {

namespace {

constexpr size_t kTextureBudget = 160u << 20;
// A queued picture nobody has asked for in this many frames has scrolled off
// the screen: it is not fetched, and asked for again if it comes back.
constexpr unsigned kStaleFrames = 20;

SwitchFrontend::Ui::u32 average_of(const SDL_Surface* surface) {
    unsigned long long sum[3] = {};
    unsigned count = 0;
    const int step = std::max(1, std::min(surface->w, surface->h) / 32);
    for (int y = step / 2; y < surface->h; y += step) {
        const auto* row = static_cast<const Uint8*>(surface->pixels) +
                          y * surface->pitch;
        for (int x = step / 2; x < surface->w; x += step, ++count)
            for (int c = 0; c < 3; ++c) sum[c] += row[x * 4 + c];
    }
    if (!count) return 0;
    return SwitchFrontend::Ui::MakeColor(static_cast<Uint8>(sum[0] / count),
                                         static_cast<Uint8>(sum[1] / count),
                                         static_cast<Uint8>(sum[2] / count));
}

}  // namespace

Covers::Covers(gfx::Gfx& gfx, std::string cache_dir)
    : gfx_(gfx), cache_dir_(std::move(cache_dir)) {
    mkdir(cache_dir_.c_str(), 0755);
    thread_ = std::thread(&Covers::worker, this);
}

Covers::~Covers() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    clear_done();
    for (auto& [key, entry] : entries_)
        if (entry.image.texture) SDL_DestroyTexture(entry.image.texture);
}

const Covers::Image* Covers::ready(const std::string& key) {
    auto found = entries_.find(key);
    if (found == entries_.end() || !found->second.image.texture) return nullptr;
    found->second.used = frame_;
    return &found->second.image;
}

const Covers::Image* Covers::picture(const std::string& key,
                                     const std::string& url, bool first,
                                     bool keep) {
    auto found = entries_.find(key);
    if (found != entries_.end()) {
        found->second.used = frame_;
        return found->second.image.texture ? &found->second.image : nullptr;
    }
    if (url.empty()) return nullptr;

    std::lock_guard<std::mutex> lock(mutex_);
    auto job = std::find_if(jobs_.begin(), jobs_.end(),
                            [&key](const Job& j) { return j.key == key; });
    if (job != jobs_.end()) {
        job->wanted = frame_;
        job->first = job->first || first;
        return nullptr;
    }
    for (const Done& done : done_)
        if (done.key == key) return nullptr;  // uploaded by a coming pump()
    jobs_.push_back({key, url, first, keep, frame_, false});
    wake_.notify_one();
    return nullptr;
}

void Covers::pump() {
    for (int budget = 0; budget < 3; ++budget) {
        Done done;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (done_.empty()) break;
            done = std::move(done_.front());
            done_.pop_front();
        }
        Entry entry;
        entry.used = frame_;
        if (done.surface) {
            entry.image.texture =
                SDL_CreateTextureFromSurface(gfx_.renderer(), done.surface);
            entry.image.w = done.surface->w;
            entry.image.h = done.surface->h;
            entry.image.average = done.average;
            entry.image.serial = ++serial_;
            SDL_FreeSurface(done.surface);
            if (entry.image.texture) {
                SDL_SetTextureScaleMode(entry.image.texture,
                                        SDL_ScaleModeLinear);
                SDL_SetTextureBlendMode(entry.image.texture,
                                        SDL_BLENDMODE_BLEND);
                bytes_ += static_cast<size_t>(entry.image.w) * entry.image.h * 4;
            }
        }
        // Failures are kept too, so that we don't retry every frame.
        entries_[done.key] = std::move(entry);
    }

    while (bytes_ > kTextureBudget) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.image.texture &&
                (oldest == entries_.end() ||
                 it->second.used < oldest->second.used))
                oldest = it;
        if (oldest == entries_.end() || oldest->second.used + 2 >= frame_)
            break;  // everything there is, is on screen
        bytes_ -= static_cast<size_t>(oldest->second.image.w) *
                  oldest->second.image.h * 4;
        SDL_DestroyTexture(oldest->second.image.texture);
        entries_.erase(oldest);
    }
    ++frame_;
}

void Covers::clear_done() {
    for (Done& done : done_) SDL_FreeSurface(done.surface);
    done_.clear();
}

void Covers::drop_textures() {
    for (auto& [key, entry] : entries_)
        if (entry.image.texture) SDL_DestroyTexture(entry.image.texture);
    entries_.clear();
    bytes_ = 0;
    std::lock_guard<std::mutex> lock(mutex_);
    ++epoch_;  // what the worker is on now is not wanted any more
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                               [](const Job& job) { return !job.running; }),
                jobs_.end());
    clear_done();
}

std::vector<char> Covers::bytes_of(Http& http, const Job& job) {
    const std::string path = cache_dir_ + "/" + job.key + ".img";
    std::vector<char> bytes;
    if (job.url.compare(0, 7, "file://") == 0) {  // one of the card's own
        std::ifstream own(job.url.substr(7), std::ios::binary);
        if (own) bytes.assign(std::istreambuf_iterator<char>(own), {});
        return bytes;
    }
    std::ifstream cached;
    if (job.keep) cached.open(path, std::ios::binary);
    if (cached.is_open()) {
        bytes.assign(std::istreambuf_iterator<char>(cached), {});
        if (!bytes.empty()) return bytes;
    }
    try {
        HttpResponse response = http.get(job.url);
        if (response.ok() && !response.body.empty()) {
            bytes.assign(response.body.begin(), response.body.end());
            if (job.keep) {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(bytes.data(),
                          static_cast<std::streamsize>(bytes.size()));
            }
        }
    } catch (const std::exception&) {
        // Leave bytes empty; pump() keeps the miss.
    }
    return bytes;
}

void Covers::worker() {
    Http http;
    http.set_abort_flag(&quit_);  // unblock in-flight download on shutdown
    while (true) {
        Job job;
        unsigned epoch = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || !jobs_.empty(); });
            if (quit_) return;
            const unsigned now = frame_;
            jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                                       [now](const Job& j) {
                                           return j.wanted + kStaleFrames < now;
                                       }),
                        jobs_.end());
            if (jobs_.empty()) continue;
            auto next = std::find_if(jobs_.begin(), jobs_.end(),
                                     [](const Job& j) { return j.first; });
            if (next == jobs_.end()) next = jobs_.begin();
            next->running = true;
            job = *next;
            epoch = epoch_;
        }

        std::vector<char> bytes = bytes_of(http, job);
        Done done;
        done.key = job.key;
        done.epoch = epoch;
        if (!bytes.empty()) {
            SDL_Surface* loaded = IMG_Load_RW(
                SDL_RWFromConstMem(bytes.data(), static_cast<int>(bytes.size())),
                1);
            if (loaded) {
                done.surface = SDL_ConvertSurfaceFormat(
                    loaded, SDL_PIXELFORMAT_ABGR8888, 0);
                SDL_FreeSurface(loaded);
            }
            if (done.surface) done.average = average_of(done.surface);
        }

        std::lock_guard<std::mutex> lock(mutex_);
        jobs_.erase(std::remove_if(
                        jobs_.begin(), jobs_.end(),
                        [&job](const Job& j) { return j.key == job.key; }),
                    jobs_.end());
        if (epoch == epoch_)
            done_.push_back(done);
        else
            SDL_FreeSurface(done.surface);
    }
}

}  // namespace gnx
