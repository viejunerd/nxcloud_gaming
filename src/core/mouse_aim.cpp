#include "mouse_aim.hpp"

#include <algorithm>
#include <cmath>

namespace gnx {

namespace {
// A stick says how fast to turn and a mouse how far. What it moved is given out
// over this long, which also makes its steps even.
constexpr float kSpread = 24;  // ms
// Faster than the stick can turn, the rest is kept only this long: the view must
// stop when the hand does.
constexpr float kCarry = 70;  // ms of the stick all the way
// The hole that games leave around the stick's centre.
constexpr float kHole = 0.14f;
}  // namespace

void MouseAim::move(int dx, int dy) {
    x_ += static_cast<float>(dx);
    y_ += static_cast<float>(dy);
}

void MouseAim::aim(xcloud::GamepadFrame& frame, float ms, float full) {
    float far = std::sqrt(x_ * x_ + y_ * y_);
    if (far < 0.25f || full <= 0 || ms <= 0) return reset();
    const float most = full * kCarry / 1000;
    if (far > most) {
        x_ *= most / far;
        y_ *= most / far;
        far = most;
    }
    const float part = std::min(1.0f, far / (full * kSpread / 1000));
    const float right = x_ / far, down = y_ / far;
    const float turned = std::min(far, part * full * ms / 1000);
    x_ -= right * turned;
    y_ -= down * turned;
    // The slightest movement already starts past the hole, with a ramp so that
    // it does not jump.
    const float out = kHole * std::min(1.0f, part / 0.04f) + (1 - kHole) * part;
    float x = frame.right_x + right * out, y = frame.right_y + down * out;
    const float length = std::sqrt(x * x + y * y);
    if (length > 1) x /= length, y /= length;
    frame.right_x = x;
    frame.right_y = y;
}

}  // namespace gnx
