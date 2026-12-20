#include "pointer.hpp"

#include <algorithm>
#include <cstdlib>

#ifdef __SWITCH2__
#include <switch.h>
#endif

namespace gnx {

namespace {
// A Joy-Con carried in the hand also sees something move now and then: only
// this much movement in this time brings the pointer out.
constexpr int kTravel = 60;
constexpr Uint32 kTravelTime = 400;
constexpr Uint32 kHideAfter = 5000;
// The same to begin to aim, less: the first movement is already meant. Still
// for a while, it is over.
constexpr int kSlideTravel = 24;
constexpr Uint32 kSlideTime = 200, kSlideOver = 1500;

#ifdef __SWITCH2__
PadState g_pad;
PadPointer g_pointer;
#endif
}  // namespace

void Pointer::shutdown() {
#ifdef __SWITCH2__
    if (ready_) padPointerExit(&g_pointer);
#endif
    ready_ = shown_ = false;
    tried_ = true;
}

void Pointer::hide() {
    shown_ = false;
    travel_ = 0;
}

void Pointer::move(int dx, int dy, int x, int y, Uint32 now) {
    x_ = std::clamp(x, 0, 1919);
    y_ = std::clamp(y, 0, 1079);
    frame_.moved = true;
    used_ = now;
    if (shown_) return;
    if (now - travel_from_ > kTravelTime) {
        travel_from_ = now;
        travel_ = 0;
    }
    travel_ += std::abs(dx) + std::abs(dy);
    if (travel_ >= kTravel) shown_ = true;
}

void Pointer::event(const SDL_Event& event) {
#ifndef __SWITCH__
    const Uint32 now = SDL_GetTicks();
    if (event.type == SDL_MOUSEMOTION &&
        event.motion.which != SDL_TOUCH_MOUSEID) {
        slid_x_ += event.motion.xrel;
        slid_y_ += event.motion.yrel;
        move(event.motion.xrel, event.motion.yrel, event.motion.x,
             event.motion.y, now);
    }
    if (event.type == SDL_MOUSEBUTTONDOWN &&
        event.button.which != SDL_TOUCH_MOUSEID && shown_)
        frame_.click = true;
    if (event.type == SDL_MOUSEWHEEL && event.wheel.y != 0) {
        frame_.wheel = event.wheel.y < 0 ? 1 : -1;
        wheel_last_ = now;
    }
#else
    (void)event;
#endif
}

bool Pointer::read() {
#ifdef __SWITCH2__
    if (!tried_) {
        tried_ = true;
        padInitializeDefault(&g_pad);
        ready_ = R_SUCCEEDED(padPointerInitialize(&g_pointer, 1920, 1080));
    }
    if (!ready_) return false;
    padUpdate(&g_pad);
    padPointerUpdate(&g_pointer, &g_pad);
    return g_pointer.active;
#else
    return false;
#endif
}

bool Pointer::left_hand() const {
#ifdef __SWITCH2__
    return ready_ && g_pointer.side == PadPointerSide_Left;
#else
    return false;
#endif
}

bool Pointer::slide(int& dx, int& dy, bool busy, Uint32 now) {
    dx = slid_x_;
    dy = slid_y_;
    slid_x_ = slid_y_ = 0;
#ifdef __SWITCH2__
    if (read()) {
        dx = g_pointer.delta_x;
        dy = g_pointer.delta_y;
    }
#endif
    const int moved = std::abs(dx) + std::abs(dy);
    if (moved || busy) slide_last_ = now;
    if (sliding_) {
        if (now - slide_last_ <= kSlideOver) return true;
        sliding_ = false;
        slide_travel_ = 0;
    }
    if (now - slide_from_ > kSlideTime) {
        slide_from_ = now;
        slide_travel_ = 0;
    }
    slide_travel_ += moved;
    sliding_ = slide_travel_ >= kSlideTravel;
    return sliding_;
}

Pointer::Frame Pointer::update(Uint32 now) {
    slid_x_ = slid_y_ = 0;
    sliding_ = false;
#ifdef __SWITCH2__
    if (read()) {
        if (g_pointer.delta_x || g_pointer.delta_y)
            move(g_pointer.delta_x, g_pointer.delta_y, g_pointer.x, g_pointer.y,
                 now);
        if (padPointerGetButtonsDown(&g_pointer) & HidMouseButton_Left)
            frame_.click = true;
        // The stick gives some on every sample while it is pushed: a step at
        // once, and then at the pace of a held button.
        if (g_pointer.wheel_delta_y != 0) {
            if (!wheeling(now) || static_cast<Sint32>(now - wheel_next_) >= 0) {
                wheel_next_ = now + (wheeling(now) ? 90 : 300);
                frame_.wheel = g_pointer.wheel_delta_y < 0 ? 1 : -1;
            }
            wheel_last_ = now;
        }
    }
#endif
    Frame frame = frame_;
    frame_ = {};
    if (!shown_) return {};
    if (frame.click || frame.wheel || wheeling(now)) used_ = now;
    if (now - used_ > kHideAfter) hide();
    return frame;
}

}  // namespace gnx
