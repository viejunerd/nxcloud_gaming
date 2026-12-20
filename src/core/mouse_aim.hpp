// Aiming with a mouse in a game that only knows a controller: the movement
// comes out of the right stick.
#pragma once

#include "xcloud_protocol.hpp"

namespace gnx {

class MouseAim {
public:
    // What the mouse moved: to the right, and down.
    void move(int dx, int dy);
    // Puts in `frame` what is left to turn, for the next `ms`. `full`: the
    // movement in a second that is the stick all the way.
    void aim(xcloud::GamepadFrame& frame, float ms, float full);
    void reset() { x_ = y_ = 0; }

private:
    float x_ = 0, y_ = 0;  // moved, and not turned yet
};

}  // namespace gnx
