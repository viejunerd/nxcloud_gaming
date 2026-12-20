// The last half minute of a game, kept as it arrives (H.264 and Opus) and
// written to an MP4 when the player asks: nothing is encoded again.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gnx {

struct ClipUnit {
    std::shared_ptr<const std::vector<std::uint8_t>> data;
    std::uint32_t rtp = 0;   // its time in the stream's own clock
    std::uint64_t ms = 0;    // when it arrived
    bool key = false;        // a video can begin here
};

struct Clip {
    std::vector<ClipUnit> video;  // Annex-B access units; the first is a key
    std::vector<ClipUnit> audio;  // Opus packets, stereo at 48 kHz
    double seconds() const;
};

class ClipBuffer {
public:
    // `seconds`: what it has at least once it has gone on for that long.
    // `most`: bytes of video to keep at the most.
    void start(int seconds, std::size_t most);
    void stop();  // and forgets what it has
    bool running() const;

    void add_video(const std::uint8_t* unit, std::size_t size,
                   std::uint32_t rtp, std::uint64_t ms);
    void add_audio(const std::uint8_t* packet, std::size_t size,
                   std::uint32_t rtp, std::uint64_t ms);
    // The stream began again: what there is does not go on.
    void cut();

    // It needs a place to begin from: the server has to be asked for one. At
    // most every few seconds.
    bool wants_key(std::uint64_t ms);

    Clip take() const;

private:
    void drop_first();

    mutable std::mutex mutex_;
    bool running_ = false;
    int seconds_ = 30;
    std::size_t most_ = 0, bytes_ = 0;
    std::deque<ClipUnit> video_, audio_;
    std::vector<std::uint8_t> sps_;  // the size of the picture is in it
    std::uint64_t asked_ = 0;
};

// False, with the reason in `error`, if there is nothing to write or it could
// not be: then there is no file left.
bool write_mp4(const std::string& path, const Clip& clip, std::string& error);

// The picture's size, from a sequence parameter set with no start code.
bool sps_size(const std::vector<std::uint8_t>& sps, int& width, int& height);

}  // namespace gnx
