#include "clip.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gnx {

namespace {

using Bytes = std::vector<std::uint8_t>;

enum { kSlice = 1, kKeySlice = 5, kSps = 7, kPps = 8, kDelimiter = 9 };

struct Nal {
    const std::uint8_t* data;
    std::size_t size;
    int type() const { return data[0] & 31; }
};

// The parts of an access unit, without their start codes.
std::vector<Nal> parts_of(const std::uint8_t* data, std::size_t size) {
    std::vector<Nal> parts;
    std::size_t begin = 0;
    bool in = false;
    auto close = [&](std::size_t end) {
        while (end > begin && data[end - 1] == 0) --end;
        if (in && end > begin) parts.push_back({data + begin, end - begin});
    };
    for (std::size_t i = 0; i + 2 < size;) {
        if (data[i + 2] > 1) {
            i += 3;
        } else if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            close(i);
            in = true;
            begin = i + 3;
            i += 3;
        } else {
            ++i;
        }
    }
    close(size);
    return parts;
}

class Bits {
public:
    explicit Bits(const Bytes& sps) {
        // Without the 3 that is put after two zeros.
        for (std::size_t i = 1; i < sps.size(); ++i) {
            if (i + 1 < sps.size() && i > 2 && sps[i] == 3 && !sps[i - 1] &&
                !sps[i - 2])
                continue;
            data_.push_back(sps[i]);
        }
    }
    unsigned take(int count) {
        unsigned value = 0;
        while (count-- > 0) {
            const std::size_t byte = at_ >> 3;
            value <<= 1;
            if (byte < data_.size()) value |= data_[byte] >> (7 - (at_ & 7)) & 1;
            else over_ = true;
            ++at_;
        }
        return value;
    }
    unsigned ue() {
        int zeros = 0;
        while (!take(1) && !over_ && zeros < 31) ++zeros;
        return (1u << zeros) - 1 + (zeros ? take(zeros) : 0);
    }
    int se() {
        const unsigned value = ue();
        return value & 1 ? static_cast<int>(value / 2 + 1)
                         : -static_cast<int>(value / 2);
    }
    bool over() const { return over_; }

private:
    Bytes data_;
    std::size_t at_ = 0;
    bool over_ = false;
};

// ---- the boxes an MP4 is made of ----

class Box {
public:
    Bytes out;
    void u8(unsigned v) { out.push_back(static_cast<std::uint8_t>(v)); }
    void u16(unsigned v) { u8(v >> 8), u8(v); }
    void u32(std::uint32_t v) { u16(v >> 16), u16(v & 0xffff); }
    void u64(std::uint64_t v) {
        u32(static_cast<std::uint32_t>(v >> 32));
        u32(static_cast<std::uint32_t>(v));
    }
    void text(const char* s) { while (*s) u8(static_cast<std::uint8_t>(*s++)); }
    void zeros(int count) { out.insert(out.end(), count, 0); }
    void bytes(const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }
    // open() ... close(): a box with what is written in between.
    std::size_t open(const char* name) {
        const std::size_t at = out.size();
        u32(0);
        text(name);
        return at;
    }
    std::size_t open_full(const char* name, unsigned version, unsigned flags) {
        const std::size_t at = open(name);
        u32(version << 24 | flags);
        return at;
    }
    void close(std::size_t at) {
        const std::uint32_t size = static_cast<std::uint32_t>(out.size() - at);
        for (int i = 0; i < 4; ++i)
            out[at + i] = static_cast<std::uint8_t>(size >> (24 - 8 * i));
    }
    void matrix() {
        for (std::uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u,
                                0x40000000u})
            u32(v);
    }
};

struct Track {
    bool video = false;
    int clock = 0;  // ticks a second
    std::vector<std::uint32_t> sizes, lasts;  // of each sample
    std::vector<std::uint32_t> keys;          // the ones to begin from, from 1
    std::vector<std::uint32_t> in_chunk;      // samples of each chunk
    std::vector<std::uint64_t> at;            // of each chunk, in the file
    std::uint64_t length() const {
        std::uint64_t sum = 0;
        for (std::uint32_t one : lasts) sum += one;
        return sum;
    }
};

// Times of a stream's units in ticks from `start_ms`. The server's clock says
// how far apart they are, and the one that arrived with the least delay, where
// they are.
std::vector<std::int64_t> times_of(const std::deque<const ClipUnit*>& units,
                                   int clock, std::uint64_t start_ms) {
    std::vector<std::int64_t> ticks(units.size());
    std::int64_t now = 0, early = 0;
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (i)
            now += static_cast<std::int32_t>(units[i]->rtp - units[i - 1]->rtp);
        ticks[i] = now;
        const std::int64_t arrived =
            static_cast<std::int64_t>(units[i]->ms - start_ms) * clock / 1000;
        early = i ? std::min(early, arrived - now) : arrived - now;
    }
    for (std::int64_t& one : ticks) one += early;
    return ticks;
}

void write_track(Box& box, const Track& track, int id, int width, int height,
                 const Bytes& sps, const Bytes& pps, std::uint64_t starts_ms) {
    const std::uint64_t ms = track.length() * 1000 / track.clock;
    const std::size_t trak = box.open("trak");
    const std::size_t tkhd = box.open_full("tkhd", 0, 3);
    box.zeros(8);
    box.u32(id);
    box.u32(0);
    box.u32(static_cast<std::uint32_t>(ms + starts_ms));
    box.zeros(12);
    box.u16(track.video ? 0 : 0x0100);
    box.u16(0);
    box.matrix();
    box.u32(track.video ? static_cast<std::uint32_t>(width) << 16 : 0);
    box.u32(track.video ? static_cast<std::uint32_t>(height) << 16 : 0);
    box.close(tkhd);
    if (starts_ms > 0) {  // nothing for that long, and then it
        const std::size_t edts = box.open("edts");
        const std::size_t elst = box.open_full("elst", 0, 0);
        box.u32(2);
        box.u32(static_cast<std::uint32_t>(starts_ms));
        box.u32(0xffffffffu);
        box.u32(0x10000);
        box.u32(static_cast<std::uint32_t>(ms));
        box.u32(0);
        box.u32(0x10000);
        box.close(elst);
        box.close(edts);
    }
    const std::size_t mdia = box.open("mdia");
    const std::size_t mdhd = box.open_full("mdhd", 0, 0);
    box.zeros(8);
    box.u32(track.clock);
    box.u32(static_cast<std::uint32_t>(track.length()));
    box.u16(0x55c4);  // no language
    box.u16(0);
    box.close(mdhd);
    const std::size_t hdlr = box.open_full("hdlr", 0, 0);
    box.u32(0);
    box.text(track.video ? "vide" : "soun");
    box.zeros(12);
    box.text(track.video ? "Video" : "Audio");
    box.u8(0);
    box.close(hdlr);
    const std::size_t minf = box.open("minf");
    if (track.video) {
        const std::size_t vmhd = box.open_full("vmhd", 0, 1);
        box.zeros(8);
        box.close(vmhd);
    } else {
        const std::size_t smhd = box.open_full("smhd", 0, 0);
        box.zeros(4);
        box.close(smhd);
    }
    const std::size_t dinf = box.open("dinf");
    const std::size_t dref = box.open_full("dref", 0, 0);
    box.u32(1);
    box.close(box.open_full("url ", 0, 1));
    box.close(dref);
    box.close(dinf);

    const std::size_t stbl = box.open("stbl");
    const std::size_t stsd = box.open_full("stsd", 0, 0);
    box.u32(1);
    if (track.video) {
        const std::size_t avc1 = box.open("avc1");
        box.zeros(6);
        box.u16(1);
        box.zeros(16);
        box.u16(width);
        box.u16(height);
        box.u32(0x00480000);
        box.u32(0x00480000);
        box.u32(0);
        box.u16(1);
        box.zeros(32);
        box.u16(24);
        box.u16(0xffff);
        const std::size_t avcc = box.open("avcC");
        box.u8(1);
        box.u8(sps[1]), box.u8(sps[2]), box.u8(sps[3]);
        box.u8(0xff);  // sizes of four bytes
        box.u8(0xe1);
        box.u16(static_cast<unsigned>(sps.size()));
        box.bytes(sps);
        box.u8(1);
        box.u16(static_cast<unsigned>(pps.size()));
        box.bytes(pps);
        if (sps[1] == 100 || sps[1] == 110 || sps[1] == 122) {
            box.u8(0xfd);  // 4:2:0, eight bits
            box.u8(0xf8), box.u8(0xf8), box.u8(0);
        }
        box.close(avcc);
        box.close(avc1);
    } else {
        const std::size_t opus = box.open("Opus");
        box.zeros(6);
        box.u16(1);
        box.zeros(8);
        box.u16(2);
        box.u16(16);
        box.u32(0);
        box.u32(48000u << 16);
        const std::size_t dops = box.open("dOps");
        box.u8(0);
        box.u8(2);
        box.u16(0);  // the stream was already going: nothing to leave out
        box.u32(48000);
        box.u16(0);
        box.u8(0);
        box.close(dops);
        box.close(opus);
    }
    box.close(stsd);

    const std::size_t stts = box.open_full("stts", 0, 0);
    const std::size_t stts_count = box.out.size();
    box.u32(0);
    std::uint32_t runs = 0;
    for (std::size_t i = 0; i < track.lasts.size();) {
        std::size_t end = i + 1;
        while (end < track.lasts.size() && track.lasts[end] == track.lasts[i])
            ++end;
        box.u32(static_cast<std::uint32_t>(end - i));
        box.u32(track.lasts[i]);
        ++runs;
        i = end;
    }
    for (int i = 0; i < 4; ++i)
        box.out[stts_count + i] = static_cast<std::uint8_t>(runs >> (24 - 8 * i));
    box.close(stts);
    if (track.video) {
        const std::size_t stss = box.open_full("stss", 0, 0);
        box.u32(static_cast<std::uint32_t>(track.keys.size()));
        for (std::uint32_t key : track.keys) box.u32(key);
        box.close(stss);
    }
    const std::size_t stsc = box.open_full("stsc", 0, 0);
    box.u32(static_cast<std::uint32_t>(track.in_chunk.size()));
    for (std::size_t i = 0; i < track.in_chunk.size(); ++i) {
        box.u32(static_cast<std::uint32_t>(i + 1));
        box.u32(track.in_chunk[i]);
        box.u32(1);
    }
    box.close(stsc);
    const std::size_t stsz = box.open_full("stsz", 0, 0);
    box.u32(0);
    box.u32(static_cast<std::uint32_t>(track.sizes.size()));
    for (std::uint32_t size : track.sizes) box.u32(size);
    box.close(stsz);
    const std::size_t stco = box.open_full("stco", 0, 0);
    box.u32(static_cast<std::uint32_t>(track.at.size()));
    for (std::uint64_t at : track.at) box.u32(static_cast<std::uint32_t>(at));
    box.close(stco);
    box.close(stbl);
    box.close(minf);
    box.close(mdia);
    box.close(trak);
}

}  // namespace

bool sps_size(const Bytes& sps, int& width, int& height) {
    if (sps.size() < 4) return false;
    Bits bits(sps);
    const unsigned profile = bits.take(8);
    bits.take(16);
    bits.ue();
    unsigned chroma = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 ||
        profile == 44 || profile == 83 || profile == 86 || profile == 118 ||
        profile == 128) {
        chroma = bits.ue();
        if (chroma == 3) bits.take(1);
        bits.ue();
        bits.ue();
        bits.take(1);
        if (bits.take(1))
            for (int i = 0; i < (chroma == 3 ? 12 : 8); ++i) {
                if (!bits.take(1)) continue;
                int last = 8, next = 8;
                for (int j = 0; j < (i < 6 ? 16 : 64) && !bits.over(); ++j) {
                    if (next) next = (last + bits.se() + 256) % 256;
                    if (next) last = next;
                }
            }
    }
    bits.ue();
    const unsigned order = bits.ue();
    if (order == 0) {
        bits.ue();
    } else if (order == 1) {
        bits.take(1);
        bits.se();
        bits.se();
        for (unsigned i = bits.ue(); i > 0 && !bits.over(); --i) bits.se();
    }
    bits.ue();
    bits.take(1);
    const int across = static_cast<int>(bits.ue()) + 1;
    const int down = static_cast<int>(bits.ue()) + 1;
    const int fields = bits.take(1) ? 1 : 2;
    if (fields == 2) bits.take(1);
    bits.take(1);
    int cut[4] = {};
    if (bits.take(1))
        for (int& one : cut) one = static_cast<int>(bits.ue());
    const int unit_x = chroma == 1 || chroma == 2 ? 2 : 1;
    const int unit_y = (chroma == 1 ? 2 : 1) * fields;
    width = across * 16 - (cut[0] + cut[1]) * unit_x;
    height = down * 16 * fields - (cut[2] + cut[3]) * unit_y;
    return !bits.over() && width > 0 && height > 0 && width <= 8192 &&
           height <= 8192;
}

double Clip::seconds() const {
    return video.size() < 2
               ? 0
               : static_cast<double>(video.back().ms - video.front().ms) / 1000;
}

void ClipBuffer::start(int seconds, std::size_t most) {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = true;
    seconds_ = seconds;
    most_ = most;
    asked_ = 0;
}

void ClipBuffer::stop() {
    cut();
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
}

bool ClipBuffer::running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

void ClipBuffer::cut() {
    std::lock_guard<std::mutex> lock(mutex_);
    video_.clear();
    audio_.clear();
    sps_.clear();
    bytes_ = 0;
}

// Up to the next place to begin from, with the sound that went with it.
void ClipBuffer::drop_first() {
    do {
        bytes_ -= video_.front().data->size();
        video_.pop_front();
    } while (!video_.empty() && !video_.front().key);
    while (!audio_.empty() &&
           (video_.empty() || audio_.front().ms + 500 < video_.front().ms))
        audio_.pop_front();
}

void ClipBuffer::add_video(const std::uint8_t* unit, std::size_t size,
                           std::uint32_t rtp, std::uint64_t ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || size == 0) return;
    ClipUnit one;
    one.rtp = rtp;
    one.ms = ms;
    // Only the start of it can say what it is: the parameters go first.
    bool has_sps = false;
    for (const Nal& part : parts_of(unit, std::min<std::size_t>(size, 4096))) {
        if (part.type() == kKeySlice) one.key = true;
        if (part.type() != kSps) continue;
        has_sps = true;
        const Bytes now(part.data, part.data + part.size);
        if (!sps_.empty() && now != sps_) {  // another size: not the same video
            video_.clear();
            audio_.clear();
            bytes_ = 0;
        }
        sps_ = now;
    }
    one.key = one.key && has_sps;
    if (video_.empty() && !one.key) return;
    one.data = std::make_shared<const Bytes>(unit, unit + size);
    bytes_ += size;
    video_.push_back(std::move(one));

    auto next = std::find_if(video_.begin() + 1, video_.end(),
                             [](const ClipUnit& u) { return u.key; });
    while (next != video_.end() &&
           (ms - next->ms >= static_cast<std::uint64_t>(seconds_) * 1000 ||
            bytes_ > most_)) {
        drop_first();
        next = std::find_if(video_.begin() + 1, video_.end(),
                            [](const ClipUnit& u) { return u.key; });
    }
    if (bytes_ > most_ + most_ / 4) {  // and no other place to begin from
        video_.clear();
        audio_.clear();
        bytes_ = 0;
    }
}

void ClipBuffer::add_audio(const std::uint8_t* packet, std::size_t size,
                           std::uint32_t rtp, std::uint64_t ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || size == 0 || video_.empty()) return;
    // One that comes late goes where it belongs; a repeated one, nowhere.
    auto at = audio_.end();
    while (at != audio_.begin() &&
           static_cast<std::int32_t>(std::prev(at)->rtp - rtp) >= 0) {
        --at;
        if (at->rtp == rtp) return;
        if (audio_.end() - at > 50) return;
    }
    audio_.insert(at, {std::make_shared<const Bytes>(packet, packet + size), rtp,
                       ms, true});
}

bool ClipBuffer::wants_key(std::uint64_t ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || ms - asked_ < 5000) return false;
    std::uint64_t last = 0;
    for (auto it = video_.rbegin(); it != video_.rend(); ++it)
        if (it->key) {
            last = it->ms;
            break;
        }
    if (last && ms - last < static_cast<std::uint64_t>(seconds_) * 1000 &&
        bytes_ <= most_)
        return false;
    asked_ = ms;
    return true;
}

Clip ClipBuffer::take() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Clip clip;
    clip.video.assign(video_.begin(), video_.end());
    clip.audio.assign(audio_.begin(), audio_.end());
    return clip;
}

bool write_mp4(const std::string& path, const Clip& clip, std::string& error) {
    Bytes sps, pps;
    Track video, audio;
    video.video = true;
    video.clock = 90000;
    audio.clock = 48000;

    // What each sample has in the file: the picture's parts, each one with its
    // size before it, and the parameters, which go once, left out.
    std::deque<const ClipUnit*> frames, sounds;
    for (const ClipUnit& unit : clip.video) {
        std::uint32_t size = 0;
        bool key = false;
        for (const Nal& part : parts_of(unit.data->data(), unit.data->size())) {
            const int type = part.type();
            if (type == kSps && sps.empty())
                sps.assign(part.data, part.data + part.size);
            if (type == kPps && pps.empty())
                pps.assign(part.data, part.data + part.size);
            if (type < kSlice || type > kKeySlice) continue;
            key = key || type == kKeySlice;
            size += 4 + static_cast<std::uint32_t>(part.size);
        }
        if (size == 0 || (frames.empty() && !key)) continue;
        frames.push_back(&unit);
        video.sizes.push_back(size);
        if (key)
            video.keys.push_back(static_cast<std::uint32_t>(frames.size()));
    }
    int width = 0, height = 0;
    if (frames.size() < 2 || pps.empty() || !sps_size(sps, width, height)) {
        error = "no video yet";
        return false;
    }
    for (const ClipUnit& unit : clip.audio) sounds.push_back(&unit);

    const std::uint64_t start = frames.front()->ms;
    const std::vector<std::int64_t> when = times_of(frames, 90000, start);
    std::vector<std::int64_t> heard = times_of(sounds, 48000, start);
    const std::int64_t zero = when.front() * 48000 / 90000;
    while (!sounds.empty() && heard.front() < zero) {
        sounds.pop_front();
        heard.erase(heard.begin());
    }
    const std::uint64_t audio_ms =
        sounds.empty() ? 0
                       : static_cast<std::uint64_t>(heard.front() - zero) / 48;
    auto lasts = [](const std::vector<std::int64_t>& times, std::int64_t usual,
                    std::vector<std::uint32_t>& out) {
        for (std::size_t i = 0; i < times.size(); ++i)
            out.push_back(static_cast<std::uint32_t>(
                i + 1 < times.size()
                    ? std::clamp<std::int64_t>(times[i + 1] - times[i], 1,
                                               usual * 600)
                    : usual));
    };
    lasts(when, 1500, video.lasts);
    lasts(heard, 960, audio.lasts);
    for (const ClipUnit* unit : sounds)
        audio.sizes.push_back(static_cast<std::uint32_t>(unit->data->size()));

    // In the file picture and sound go by turns, a second of each.
    struct Piece {
        bool video;
        std::size_t from, to;
    };
    std::vector<Piece> pieces;
    for (std::size_t v = 0, a = 0; v < when.size() || a < heard.size();) {
        const std::size_t v0 = v, a0 = a;
        const std::int64_t until =
            v < when.size() ? when[v] + 90000 : INT64_MAX / 2;
        while (v < when.size() && when[v] < until) ++v;
        while (a < heard.size() && heard[a] < until / 90000.0 * 48000) ++a;
        if (v == v0 && a == a0) break;
        if (v > v0) pieces.push_back({true, v0, v});
        if (a > a0) pieces.push_back({false, a0, a});
    }

    Box head;
    const std::size_t ftyp = head.open("ftyp");
    head.text("isom");
    head.u32(0x200);
    head.text("isomiso2avc1mp41");
    head.close(ftyp);
    // Twice: the places of the pieces depend on how long this is, which does
    // not depend on them.
    Box moov;
    std::uint64_t total = 0;
    for (int pass = 0; pass < 2; ++pass) {
        std::uint64_t at = head.out.size() + moov.out.size() + 8;
        total = 0;
        for (Track* track : {&video, &audio}) {
            track->at.clear();
            track->in_chunk.clear();
        }
        for (const Piece& piece : pieces) {
            Track& track = piece.video ? video : audio;
            track.at.push_back(at + total);
            track.in_chunk.push_back(
                static_cast<std::uint32_t>(piece.to - piece.from));
            for (std::size_t i = piece.from; i < piece.to; ++i)
                total += track.sizes[i];
        }
        moov.out.clear();
        const std::size_t top = moov.open("moov");
        const std::size_t mvhd = moov.open_full("mvhd", 0, 0);
        moov.zeros(8);
        moov.u32(1000);
        moov.u32(static_cast<std::uint32_t>(
            std::max(video.length() / 90, audio.length() / 48 + audio_ms)));
        moov.u32(0x10000);
        moov.u16(0x0100);
        moov.zeros(10);
        moov.matrix();
        moov.zeros(24);
        moov.u32(3);
        moov.close(mvhd);
        write_track(moov, video, 1, width, height, sps, pps, 0);
        if (!sounds.empty())
            write_track(moov, audio, 2, 0, 0, sps, pps, audio_ms);
        moov.close(top);
    }
    if (total > 0xf0000000u) {
        error = "too long";
        return false;
    }

    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        error = "cannot write there";
        return false;
    }
    std::setvbuf(file, nullptr, _IOFBF, 1 << 20);
    Box mdat;
    mdat.u32(static_cast<std::uint32_t>(total + 8));
    mdat.text("mdat");
    bool ok = true;
    auto write = [&](const void* data, std::size_t size) {
        ok = ok && std::fwrite(data, 1, size, file) == size;
    };
    write(head.out.data(), head.out.size());
    write(moov.out.data(), moov.out.size());
    write(mdat.out.data(), mdat.out.size());
    for (const Piece& piece : pieces)
        for (std::size_t i = piece.from; i < piece.to && ok; ++i) {
            const Bytes& data =
                piece.video ? *frames[i]->data : *sounds[i]->data;
            if (!piece.video) {
                write(data.data(), data.size());
                continue;
            }
            for (const Nal& part : parts_of(data.data(), data.size())) {
                if (part.type() < kSlice || part.type() > kKeySlice) continue;
                Box size;
                size.u32(static_cast<std::uint32_t>(part.size));
                write(size.out.data(), 4);
                write(part.data, part.size);
            }
        }
    ok = std::fclose(file) == 0 && ok;
    if (!ok) {
        std::remove(path.c_str());
        error = "the card is full";
    }
    return ok;
}

}  // namespace gnx
