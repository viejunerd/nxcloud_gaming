// What the player does with a Switch controller, as an Xbox one: which button
// is which, the sticks' shape, and aiming by moving the controller.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "xcloud_protocol.hpp"

namespace gnx {

// The Switch's buttons, numbered as the console does: A, B, X, Y, the sticks,
// L, R, ZL, ZR, +, -, and the d-pad: left, up, right, down.
constexpr int kPadButtons = 16;
extern const char* const kPadButtonNames[kPadButtons];

// What each of them can be in the game. Wheel is this app's own: the shortcuts.
enum class XboxButton {
    A, B, X, Y, LB, RB, LT, RT, Menu, View, LS, RS, Up, Down, Left, Right,
    Nothing, Wheel
};
constexpr int kXboxButtons = 18;
extern const char* const kXboxButtonNames[kXboxButtons];

// What the player made of one of them.
struct ButtonUse {
    int to = -1;         // an XboxButton; -1: the one it would be
    int also = -1;       // another one pressed with it; -1: none
    bool turbo = false;  // pressed again and again while it is held
    bool changed() const { return to >= 0 || also >= 0 || turbo; }
    bool operator==(const ButtonUse& o) const {
        return to == o.to && also == o.also && turbo == o.turbo;
    }
};
using ButtonMap = std::array<ButtonUse, kPadButtons>;
ButtonMap no_button_changes();
// As text to keep, "ZL=LB,A=*,L3=LB+RB": * is turbo, + the one that goes with
// it. What isn't understood is left out.
std::string button_map_text(const ButtonMap& map);
ButtonMap button_map_from(const std::string& text);

// What a controller has pressed: a bit per button, and its sticks (left x,
// left y, right x, right y, -1 to 1; down is positive).
struct PadView {
    std::uint32_t buttons = 0;
    float axes[4] = {};
};

struct PadShape {
    int mapping = 0;  // 0: by position (Switch A = Xbox B); 1: by name
    ButtonMap buttons = no_button_changes();
    float deadzone = 0;    // of the stick's travel
    float curve = 1;       // over 1: finer near the center; under 1: quicker
    int invert_left = 0;   // bit 0: up and down; bit 1: left and right
    int invert_right = 0;
    bool swap_sticks = false;
    int nexus = 0;  // the Xbox button: 0 L3+R3, 1 ZL+ZR+Plus, 2 hold -, 3 no
};

// What `button` is in the game with that shape.
XboxButton xbox_button(const PadShape& shape, int button);
// Whether a button that is the shortcuts' is down.
bool wheel_held(const PadView& pad, const PadShape& shape);

// `now_ms`: any clock in milliseconds. One player must always come with the
// same number: a short press of - is told from a long one over several calls.
xcloud::GamepadFrame read_gamepad(const PadView& pad, int player,
                                  const PadShape& shape, std::uint32_t now_ms);

// Aiming by moving the controller. Axes as the console gives them: x to the
// right of the controller, y away from the player, z up; rotation in turns a
// second, acceleration in g.
struct Motion {
    float turn[3] = {};
    float pull[3] = {};
};

class GyroAim {
public:
    struct Aim {
        float right = 0, up = 0;  // degrees a second
    };
    // Turning is measured around the vertical of the room, however the
    // controller is held.
    Aim update(const Motion& motion);
    void reset() { known_ = false; }

private:
    bool known_ = false;
    float up_[3] = {0, 0, 1};
};

// Adds the aim to the right stick. `full`: the speed, in degrees a second,
// that is the stick all the way.
void add_aim(xcloud::GamepadFrame& frame, const GyroAim::Aim& aim, float full);

}  // namespace gnx
