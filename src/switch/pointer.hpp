// The pointer of the menus: a Joy-Con 2 slid on its side over a table, as the
// console's own mouse mode has it. On a computer, its mouse, for testing.
#pragma once

#include <SDL2/SDL.h>

namespace gnx {

class Pointer {
public:
    ~Pointer() { shutdown(); }
    void shutdown();

    struct Frame {
        bool moved = false;
        bool click = false;  // pressed since the last frame
        int wheel = 0;       // 1: a step down; -1: up
    };
    // Once a frame. On a computer, `event` before it with each of SDL's.
    Frame update(Uint32 now);
    void event(const SDL_Event& event);

    bool shown() const { return shown_; }
    int x() const { return x_; }  // in 1920x1080
    int y() const { return y_; }
    // Its buttons are the controller's again, until it is moved once more.
    void hide();
    // A stick is being used as the wheel: it is not choosing anything.
    bool wheeling(Uint32 now) const {
        return wheel_last_ && now - wheel_last_ < 300;
    }

private:
    void move(int dx, int dy, int x, int y, Uint32 now);

    bool tried_ = false, ready_ = false, shown_ = false;
    int x_ = 960, y_ = 540;
    int travel_ = 0;  // since travel_from_, while hidden
    Uint32 travel_from_ = 0;
    Uint32 used_ = 0;  // last moved, pressed or turned
    Uint32 wheel_last_ = 0, wheel_next_ = 0;
    Frame frame_;  // what SDL's events add up to
};

}  // namespace gnx
