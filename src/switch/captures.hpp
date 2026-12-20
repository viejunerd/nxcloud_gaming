// Pictures and clips of the games, kept on the card:
//   <data>/captures/<game>/2026-12-20_21-40-05.jpg   or .mp4
//   <data>/captures/<game>/small/2026-12-20_21-40-05.jpg
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/clip.hpp"
#include "stream/decoded_frame.hpp"

namespace gnx {

struct CaptureFile {
    std::string name;   // "2026-12-20_21-40-05"
    std::string path;   // the picture, or the clip
    std::string small;  // a small picture of it; may not be there
    bool clip = false;
};

// Where those of a game are, "" for one with no name.
std::string captures_dir(const std::string& title_id);
// Newest first.
std::vector<CaptureFile> list_captures(const std::string& title_id);
bool remove_capture(const CaptureFile& file);
// "20/12/2026  21:40", from its name.
std::string capture_date(const CaptureFile& file);

// Saves them on a thread of its own: the game must not notice.
class Capturer {
public:
    using Frame = std::function<
        std::shared_ptr<const stream::Switch2Frame>()>;

    Capturer();
    ~Capturer();  // what is being saved is finished
    Capturer(const Capturer&) = delete;
    Capturer& operator=(const Capturer&) = delete;

    void save_picture(const std::string& title_id, Frame frame);
    // `frame`, for its small picture, may be empty.
    void save_clip(const std::string& title_id, Clip clip, Frame frame);

    struct Done {
        bool ok = false, clip = false;
        double seconds = 0;
        std::string error;
        CaptureFile file;
    };
    // False: nothing has ended since the last time.
    bool take_done(Done& done);
    bool busy() const { return pending_ > 0; }

private:
    struct Job {
        std::string title_id;
        Frame frame;
        Clip clip;
        bool is_clip = false;
    };
    void add(Job job);
    void work();
    static Done save(const Job& job);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Done> done_;
    std::atomic<int> pending_{0};
    bool quit_ = false;
    std::thread thread_;
};

// RGB, three bytes a pixel, `width` x `height` of the frame or `step` times
// smaller.
std::vector<std::uint8_t> frame_to_rgb(const stream::Switch2Frame& frame,
                                       int step);

}  // namespace gnx
