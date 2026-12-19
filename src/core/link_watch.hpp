// When to tell the player that the connection is poor: not for a lone hiccup,
// nor over and over.
#pragma once

#include <cstdint>

namespace gnx {

class LinkWatch {
public:
    // Once a second while a game is on: `bad` if that second lost enough to be
    // noticed. True while the warning is to be shown.
    bool second(bool bad) {
        past_ = (past_ << 1 | (bad ? 1u : 0u)) & 0x3Fu;  // the last six
        if (rest_ > 0) --rest_;
        if (shown_ > 0) {
            ++shown_;
            if ((past_ & 0xFu) == 0 && shown_ > 4) {  // four good ones
                shown_ = 0;
                rest_ = 30;
            }
        } else if (rest_ == 0 && count(past_) >= 3) {
            shown_ = 1;
        }
        return shown_ > 0;
    }
    void reset() { *this = LinkWatch(); }

private:
    static int count(std::uint32_t bits) {
        int n = 0;
        for (; bits; bits &= bits - 1) ++n;
        return n;
    }
    std::uint32_t past_ = 0;
    int shown_ = 0;  // seconds on screen; 0 = not shown
    int rest_ = 0;   // seconds before it can be shown again
};

}  // namespace gnx
