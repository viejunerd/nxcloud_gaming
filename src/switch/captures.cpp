#include "captures.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

#include "../core/data_dir.hpp"

namespace gnx {

namespace {

bool exists(const std::string& path) {
    struct stat info;
    return stat(path.c_str(), &info) == 0;
}

bool save_jpeg(const std::string& path, std::vector<std::uint8_t>& rgb, int w,
               int h, int quality) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(
        rgb.data(), w, h, 24, w * 3, SDL_PIXELFORMAT_RGB24);
    if (!surface) return false;
    const bool ok = IMG_SaveJPG(surface, path.c_str(), quality) == 0;
    SDL_FreeSurface(surface);
    if (!ok) std::remove(path.c_str());
    return ok;
}

}  // namespace

std::vector<std::uint8_t> frame_to_rgb(const stream::Switch2Frame& frame,
                                       int step) {
    const int w = frame.width / step, h = frame.height / step;
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 3);
    // Of red for v, green for u and v, blue for u; in 65536ths.
    int rv = 103206, gu = -12276, gv = -30679, bu = 121609;       // BT.709
    if (frame.colorspace == 5 || frame.colorspace == 6)           // BT.601
        rv = 91881, gu = -22554, gv = -46802, bu = 116130;
    else if (frame.colorspace == 9 || frame.colorspace == 10)     // BT.2020
        rv = 96639, gu = -10784, gv = -37444, bu = 123299;
    int luma = 65536, black = 0;
    if (!frame.color_full) {
        luma = 76309;
        black = 16;
        for (int* one : {&rv, &gu, &gv, &bu})
            *one = static_cast<int>(*one * (255.0 / 224.0));
    }
    auto byte = [](int v) {
        return static_cast<std::uint8_t>(std::clamp(v >> 16, 0, 255));
    };
    const int chroma_w = (frame.width + 1) / 2, chroma_h = (frame.height + 1) / 2;
    for (int y = 0; y < h; ++y) {
        std::uint8_t* out = rgb.data() + static_cast<std::size_t>(y) * w * 3;
        const int sy = y * step;
        const std::uint8_t* ys =
            frame.y.data() + static_cast<std::size_t>(sy) * frame.y_pitch;
        // The colours come at half the size: each one between its neighbours.
        const int above = std::clamp((sy - 1) >> 1, 0, chroma_h - 1);
        const int below = std::min(above + 1, chroma_h - 1);
        const int down = sy == 0 ? 0 : (sy & 1 ? 1 : 3);
        const std::uint8_t* c0 =
            frame.uv.data() + static_cast<std::size_t>(above) * frame.uv_pitch;
        const std::uint8_t* c1 =
            frame.uv.data() + static_cast<std::size_t>(below) * frame.uv_pitch;
        for (int x = 0; x < w; ++x) {
            const int sx = x * step;
            int tone;
            if (step == 1) {
                tone = ys[sx];
            } else {  // as many of them as go into one
                int sum = 0;
                for (int j = 0; j < step; ++j)
                    for (int i = 0; i < step; ++i)
                        sum += ys[static_cast<std::size_t>(j) * frame.y_pitch +
                                  sx + i];
                tone = sum / (step * step);
            }
            const int cx = std::min(sx >> 1, chroma_w - 1);
            const int next = std::min(cx + (sx & 1), chroma_w - 1);
            auto chroma = [&](int which) {
                const int a = c0[cx * 2 + which] + c0[next * 2 + which];
                const int b = c1[cx * 2 + which] + c1[next * 2 + which];
                return (a * (4 - down) + b * down) * 256 / 8 - 128 * 256;
            };
            const int u = chroma(0), v = chroma(1);
            const int grey = (tone - black) * luma + 32768;
            *out++ = byte(grey + static_cast<int>(
                                     static_cast<std::int64_t>(rv) * v >> 8));
            *out++ = byte(grey + static_cast<int>(
                                     (static_cast<std::int64_t>(gu) * u +
                                      static_cast<std::int64_t>(gv) * v) >> 8));
            *out++ = byte(grey + static_cast<int>(
                                     static_cast<std::int64_t>(bu) * u >> 8));
        }
    }
    return rgb;
}

std::string captures_dir(const std::string& title_id) {
    std::string name;
    for (char c : title_id)
        name += std::isalnum(static_cast<unsigned char>(c)) || c == '-' ||
                        c == '_'
                    ? c
                    : '_';
    return name.empty() ? "" : data_dir() + "/captures/" + name;
}

std::vector<CaptureFile> list_captures(const std::string& title_id) {
    std::vector<CaptureFile> files;
    const std::string folder = captures_dir(title_id);
    DIR* open = folder.empty() ? nullptr : opendir(folder.c_str());
    if (!open) return files;
    while (const dirent* entry = readdir(open)) {
        const std::string leaf = entry->d_name;
        const std::size_t dot = leaf.rfind('.');
        if (dot == std::string::npos || dot == 0) continue;
        const std::string kind = leaf.substr(dot);
        if (kind != ".jpg" && kind != ".mp4") continue;
        CaptureFile file;
        file.name = leaf.substr(0, dot);
        file.path = folder + "/" + leaf;
        file.small = folder + "/small/" + file.name + ".jpg";
        file.clip = kind == ".mp4";
        files.push_back(std::move(file));
    }
    closedir(open);
    std::sort(files.begin(), files.end(),
              [](const CaptureFile& a, const CaptureFile& b) {
                  return a.name > b.name;
              });
    return files;
}

bool remove_capture(const CaptureFile& file) {
    std::remove(file.small.c_str());
    return std::remove(file.path.c_str()) == 0;
}

std::string capture_date(const CaptureFile& file) {
    int year, month, day, hour, minute;
    if (std::sscanf(file.name.c_str(), "%d-%d-%d_%d-%d", &year, &month, &day,
                    &hour, &minute) != 5)
        return file.name;
    char text[64];
    std::snprintf(text, sizeof(text), "%02d/%02d/%d  %02d:%02d", day, month, year,
                  hour, minute);
    return text;
}

Capturer::Capturer() : thread_(&Capturer::work, this) {}

Capturer::~Capturer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Capturer::add(Job job) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (jobs_.size() >= 4) return;  // a button held by turbo
    ++pending_;
    jobs_.push_back(std::move(job));
    wake_.notify_one();
}

void Capturer::save_picture(const std::string& title_id, Frame frame) {
    Job job;
    job.title_id = title_id;
    job.frame = std::move(frame);
    add(std::move(job));
}

void Capturer::save_clip(const std::string& title_id, Clip clip, Frame frame) {
    Job job;
    job.title_id = title_id;
    job.clip = std::move(clip);
    job.frame = std::move(frame);
    job.is_clip = true;
    add(std::move(job));
}

bool Capturer::take_done(Done& done) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (done_.empty()) return false;
    done = std::move(done_.front());
    done_.pop_front();
    return true;
}

Capturer::Done Capturer::save(const Job& job) {
    Done done;
    done.clip = job.is_clip;
    done.seconds = job.clip.seconds();
    std::shared_ptr<const stream::Switch2Frame> frame;
    if (job.frame) frame = job.frame();
    const std::string folder = captures_dir(job.title_id);
    if (folder.empty() || (!frame && !job.is_clip)) {
        done.error = "no picture yet";
        return done;
    }
    mkdir((data_dir() + "/captures").c_str(), 0755);
    mkdir(folder.c_str(), 0755);
    mkdir((folder + "/small").c_str(), 0755);

    const std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
    CaptureFile& file = done.file;
    file.clip = job.is_clip;
    file.name = stamp;
    for (int again = 2; exists(folder + "/" + file.name + ".jpg") ||
                        exists(folder + "/" + file.name + ".mp4");
         ++again)
        file.name = std::string(stamp) + "-" + std::to_string(again);
    file.path = folder + "/" + file.name + (job.is_clip ? ".mp4" : ".jpg");
    file.small = folder + "/small/" + file.name + ".jpg";

    if (job.is_clip) {
        done.ok = write_mp4(file.path, job.clip, done.error);
    } else {
        std::vector<std::uint8_t> rgb = frame_to_rgb(*frame, 1);
        done.ok = save_jpeg(file.path, rgb, frame->width, frame->height, 93);
        if (!done.ok) done.error = "cannot write there";
    }
    if (done.ok && frame) {
        const int step = std::max(1, frame->width / 640);
        std::vector<std::uint8_t> rgb = frame_to_rgb(*frame, step);
        save_jpeg(file.small, rgb, frame->width / step, frame->height / step, 85);
    }
    return done;
}

void Capturer::work() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return quit_ || !jobs_.empty(); });
            if (jobs_.empty()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Done done = save(job);
        job = Job();  // a clip's memory goes before it is told
        std::lock_guard<std::mutex> lock(mutex_);
        done_.push_back(std::move(done));
        --pending_;
    }
}

}  // namespace gnx
