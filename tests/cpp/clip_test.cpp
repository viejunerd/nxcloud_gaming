// c++ -std=c++17 tests/cpp/clip_test.cpp src/core/clip.cpp
#include "../../src/core/clip.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

using namespace gnx;
using Bytes = std::vector<std::uint8_t>;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

// 1920x1080, High, cropped from 1088; and 1280x720, Constrained Baseline.
static const Bytes kFullHd = {0x67, 0x64, 0x00, 0x2a, 0xac, 0xb2, 0x00, 0xf0,
                              0x04, 0x4f, 0xcb, 0x35, 0x01, 0x01, 0x01, 0x40,
                              0x00, 0x00, 0xfa, 0x00, 0x00, 0x3a, 0x98, 0x23,
                              0xc7, 0x0c, 0xa0};

static Bytes unit(bool key, std::size_t size, bool other = false) {
    Bytes out;
    auto part = [&](const Bytes& nal) {
        out.insert(out.end(), {0, 0, 0, 1});
        out.insert(out.end(), nal.begin(), nal.end());
    };
    if (key) {
        Bytes sps = kFullHd;
        if (other) sps.back() = 0x80;
        part(sps);
        part({0x68, 0xeb, 0xe3, 0xcb, 0x22, 0xc0});
    }
    Bytes slice(size, 0x55);
    slice[0] = key ? 0x65 : 0x41;
    part(slice);
    return out;
}

static std::size_t find(const Bytes& file, const char* name) {
    for (std::size_t i = 4; i + 4 <= file.size(); ++i)
        if (!std::memcmp(file.data() + i, name, 4)) return i;
    return 0;
}
static std::uint32_t u32(const Bytes& file, std::size_t at) {
    return static_cast<std::uint32_t>(file[at]) << 24 | file[at + 1] << 16 |
           file[at + 2] << 8 | file[at + 3];
}

int main() {
    int w = 0, h = 0;
    CHECK(sps_size(kFullHd, w, h) && w == 1920 && h == 1080);
    for (std::size_t cut = 0; cut < kFullHd.size(); ++cut)  // never out of it
        sps_size(Bytes(kFullHd.begin(), kFullHd.begin() + cut), w, h);

    ClipBuffer buffer;
    const Bytes key = unit(true, 400), other = unit(false, 100);
    auto feed = [&](int from, int to, int every) {
        for (int i = from; i < to; ++i) {
            const Bytes& one = i % every == 0 ? key : other;
            buffer.add_video(one.data(), one.size(), 1500u * i,
                             1000 + i * 1000 / 60);
            const std::uint8_t sound[3] = {0xfc, 1, static_cast<std::uint8_t>(i)};
            if (i % 6 == 0)  // five packets every six frames
                for (int k = 0; k < 5; ++k)
                    buffer.add_audio(sound, 3, 960u * (i / 6 * 5 + k),
                                     1000 + (i / 6 * 5 + k) * 20);
        }
    };
    feed(0, 100, 60);
    CHECK(buffer.take().video.empty() && !buffer.wants_key(50000));

    buffer.start(10, 1 << 20);
    CHECK(buffer.wants_key(60000) && !buffer.wants_key(61000));
    buffer.add_video(other.data(), other.size(), 0, 0);
    CHECK(buffer.take().video.empty());  // it cannot begin there
    feed(0, 60 * 60, 120);               // a minute, a key every two seconds
    Clip clip = buffer.take();
    CHECK(clip.seconds() >= 10 && clip.seconds() < 12.1 && clip.video[0].key);
    CHECK(!clip.audio.empty() &&
          clip.audio[0].ms + 500 >= clip.video[0].ms);

    // To a file, and what it says of itself.
    std::string error;
    CHECK(write_mp4("/tmp/clip_test.mp4", clip, error) && error.empty());
    std::ifstream in("/tmp/clip_test.mp4", std::ios::binary);
    const Bytes file(std::istreambuf_iterator<char>(in), {});
    std::size_t at = 0, boxes = 0;
    while (at + 8 <= file.size()) at += std::max(8u, u32(file, at)), ++boxes;
    CHECK(at == file.size() && boxes == 3);  // ftyp, moov, mdat
    const std::size_t sizes = find(file, "stsz");
    CHECK(sizes && u32(file, sizes + 12) == clip.video.size());
    const std::size_t places = find(file, "stco");
    CHECK(places && u32(file, u32(file, places + 12) + 4) == 0x65555555u);
    CHECK(find(file, "avcC") && find(file, "dOps") && find(file, "stss"));
    CHECK(!write_mp4("/nowhere/clip.mp4", clip, error) && !error.empty());
    CHECK(!write_mp4("/tmp/clip_none.mp4", Clip{}, error));

    // Never more than it was told, with or without keys to cut at.
    buffer.start(1000, 60000);
    buffer.cut();
    feed(0, 6000, 120);
    std::size_t bytes = 0;
    for (const ClipUnit& one : buffer.take().video) bytes += one.data->size();
    CHECK(bytes > 20000 && bytes <= 60000 + 20000);
    buffer.cut();
    feed(0, 6000, 100000);
    bytes = 0;
    for (const ClipUnit& one : buffer.take().video) bytes += one.data->size();
    CHECK(bytes <= 75000 + 500);

    // Another picture size is another video.
    buffer.start(1000, 1 << 20);
    buffer.cut();
    feed(0, 60, 30);
    const Bytes changed = unit(true, 400, true);
    buffer.add_video(changed.data(), changed.size(), 1500 * 60, 3000);
    CHECK(buffer.take().video.size() == 1);

    // Packets out of order go to their place; repeated ones, nowhere.
    buffer.cut();
    buffer.add_video(key.data(), key.size(), 0, 0);
    const std::uint8_t sound[1] = {1};
    for (std::uint32_t rtp : {0xfffffc40u, 960u, 0u, 1920u, 960u})
        buffer.add_audio(sound, 1, rtp, 0);
    clip = buffer.take();
    CHECK(clip.audio.size() == 4 && clip.audio[1].rtp == 0 &&
          clip.audio[2].rtp == 960);
    buffer.stop();
    CHECK(!buffer.running() && buffer.take().video.empty());

    std::printf(failures ? "%d failed\n" : "ok\n", failures);
    return failures != 0;
}
