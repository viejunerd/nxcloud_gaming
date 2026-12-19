#pragma once

#include <SDL2/SDL.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gfx.hpp"
#include "styles/ui_views.h"

namespace gnx {

// Game pictures: downloaded on a worker thread to the SD card, decoded there
// too, and handed to the main thread, which only has to upload them (SDL
// textures must be created on the render thread). Textures are kept until
// they add up to too much memory, the ones unseen for longest going first.
class Covers {
public:
    using Image = SwitchFrontend::Ui::Image;

    Covers(gfx::Gfx& gfx, std::string cache_dir);
    ~Covers();

    // The picture if it is ready, nullptr otherwise (and it is fetched).
    // `key` names it in the cache: the same picture at two sizes needs two.
    // Good until the next pump(). `first` puts it ahead of the others; without
    // `keep` it isn't saved on the card.
    const Image* picture(const std::string& key, const std::string& url,
                         bool first = false, bool keep = true);
    SDL_Texture* get(const std::string& title_id, const std::string& url) {
        const Image* image = picture(title_id, url);
        return image ? image->texture : nullptr;
    }
    // ... if it is already here; never fetches.
    const Image* ready(const std::string& key);

    // Main-thread pump, once a frame: upload what was decoded (a few per
    // frame), let go of what has not been drawn for long.
    void pump();

    // Destroy all textures (call before the renderer is torn down for a
    // deko3d stream). They reload lazily from the on-disk cache afterwards.
    void drop_textures();

private:
    struct Entry {
        Image image;  // without a texture: it could not be had
        unsigned used = 0;
    };
    struct Job {
        std::string key, url;
        bool first = false, keep = true;
        unsigned wanted = 0;  // the last frame that asked for it
        bool running = false;
    };
    struct Done {
        std::string key;
        SDL_Surface* surface = nullptr;
        SwitchFrontend::Ui::u32 average = 0;
        unsigned epoch = 0;
    };

    void worker();
    void clear_done();
    std::vector<char> bytes_of(class Http& http, const Job& job);

    gfx::Gfx& gfx_;
    std::string cache_dir_;

    std::unordered_map<std::string, Entry> entries_;
    size_t bytes_ = 0;
    SwitchFrontend::Ui::u64 serial_ = 0;
    std::atomic<unsigned> frame_{0};

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;  // oldest first; stays in until it is done
    std::deque<Done> done_;
    unsigned epoch_ = 0;    // goes up when everything is dropped
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

}  // namespace gnx
