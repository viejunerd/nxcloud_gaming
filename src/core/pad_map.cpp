#include "pad_map.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace gnx {

const char* const kPadButtonNames[kPadButtons] = {
    "A", "B", "X", "Y", "L3", "R3", "L", "R", "ZL", "ZR", "+", "-",
    "Left", "Up", "Right", "Down"};

const char* const kXboxButtonNames[kXboxButtons] = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Menu", "View", "LS", "RS",
    "Up", "Down", "Left", "Right", "Nothing", "Wheel"};

namespace {

enum { kA, kB, kX, kY, kL3, kR3, kL, kR, kZL, kZR, kPlus, kMinus,
       kLeft, kUp, kRight, kDown };

// Where each button goes when the player has not changed it.
constexpr XboxButton kByName[kPadButtons] = {
    XboxButton::A,  XboxButton::B,  XboxButton::X,    XboxButton::Y,
    XboxButton::LS, XboxButton::RS, XboxButton::LB,   XboxButton::RB,
    XboxButton::LT, XboxButton::RT, XboxButton::Menu, XboxButton::View,
    XboxButton::Left, XboxButton::Up, XboxButton::Right, XboxButton::Down};

XboxButton standard(int mapping, int button) {
    if (mapping == 0) {
        if (button == kA) return XboxButton::B;  // both on the right
        if (button == kB) return XboxButton::A;
        if (button == kX) return XboxButton::Y;
        if (button == kY) return XboxButton::X;
    }
    return kByName[button];
}

int index_of(const char* const* names, int count, const std::string& name) {
    for (int i = 0; i < count; ++i)
        if (name == names[i]) return i;
    return -1;
}

void press(xcloud::GamepadFrame& frame, XboxButton button) {
    switch (button) {
        case XboxButton::A: frame.a = true; break;
        case XboxButton::B: frame.b = true; break;
        case XboxButton::X: frame.x = true; break;
        case XboxButton::Y: frame.y = true; break;
        case XboxButton::LB: frame.left_shoulder = true; break;
        case XboxButton::RB: frame.right_shoulder = true; break;
        case XboxButton::LT: frame.left_trigger = 1.0f; break;
        case XboxButton::RT: frame.right_trigger = 1.0f; break;
        case XboxButton::Menu: frame.menu = true; break;
        case XboxButton::View: frame.view = true; break;
        case XboxButton::LS: frame.left_thumb = true; break;
        case XboxButton::RS: frame.right_thumb = true; break;
        case XboxButton::Up: frame.dpad_up = true; break;
        case XboxButton::Down: frame.dpad_down = true; break;
        case XboxButton::Left: frame.dpad_left = true; break;
        case XboxButton::Right: frame.dpad_right = true; break;
        case XboxButton::Nothing:
        case XboxButton::Wheel: break;
    }
}

// Takes the Xbox button's combination out of what is pressed. It is always
// made with the Switch's own buttons, whatever they are in the game.
bool take_nexus(std::uint32_t& buttons, int player, int mode,
                std::uint32_t now) {
    auto held = [&buttons](int button) { return buttons >> button & 1; };
    if (mode == 0 && held(kL3) && held(kR3)) {
        buttons &= ~(1u << kL3 | 1u << kR3);
        return true;
    }
    if (mode == 1 && held(kZL) && held(kZR) && held(kPlus)) {
        buttons &= ~(1u << kPlus);
        return true;
    }
    if (mode != 2) return false;
    // Held for 0.7 s it is the Xbox button. A shorter press is still -, but
    // only told on release, once it is known to be short, and for a few frames
    // so that the server cannot miss it.
    static bool down[4] = {};
    static std::uint32_t since[4] = {};
    static int tap_frames[4] = {};
    const int p = player & 3;
    const bool pressed = held(kMinus);
    buttons &= ~(1u << kMinus);
    if (pressed && !down[p]) since[p] = now;
    if (!pressed && down[p] && now - since[p] < 700) tap_frames[p] = 4;
    down[p] = pressed;
    if (tap_frames[p] > 0) {
        --tap_frames[p];
        buttons |= 1u << kMinus;
    }
    return pressed && now - since[p] >= 700;
}

// Turbo: ten presses a second, from the moment the button goes down. Half of
// each is long enough for a game at 30 frames a second to see it.
bool turbo_pressed(int player, int button, bool held, std::uint32_t now) {
    static std::uint32_t since[4][kPadButtons] = {};
    static bool down[4][kPadButtons] = {};
    const int p = player & 3;
    if (held && !down[p][button]) since[p][button] = now;
    down[p][button] = held;
    return held && (now - since[p][button]) / 50 % 2 == 0;
}

// Nothing near the center, where a stick drifts, and the rest stretched so
// that it still goes from 0 to 1.
std::pair<float, float> shaped(float x, float y, const PadShape& shape,
                               int invert) {
    const float length = std::sqrt(x * x + y * y);
    if (length < shape.deadzone || length < 0.0001f) return {0.0f, 0.0f};
    float out =
        std::min(1.0f, (length - shape.deadzone) / (1.0f - shape.deadzone));
    if (shape.curve != 1.0f) out = std::pow(out, shape.curve);
    const float scale = out / length;
    return {x * scale * (invert & 2 ? -1.0f : 1.0f),
            y * scale * (invert & 1 ? -1.0f : 1.0f)};
}

}  // namespace

ButtonMap no_button_changes() {
    return ButtonMap{};
}

std::string button_map_text(const ButtonMap& map) {
    std::string text;
    for (int i = 0; i < kPadButtons; ++i) {
        if (!map[i].changed()) continue;
        text += (text.empty() ? "" : ",") + std::string(kPadButtonNames[i]) +
                "=";
        if (map[i].to >= 0 && map[i].to < kXboxButtons)
            text += kXboxButtonNames[map[i].to];
        if (map[i].also >= 0 && map[i].also < kXboxButtons)
            text += std::string("+") + kXboxButtonNames[map[i].also];
        if (map[i].turbo) text += "*";
    }
    return text;
}

ButtonMap button_map_from(const std::string& text) {
    ButtonMap map = no_button_changes();
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = std::min(text.find(',', at), text.size());
        const std::string one = text.substr(at, end - at);
        at = end + 1;
        const size_t equals = one.find('=');
        if (equals == std::string::npos) continue;
        const int button =
            index_of(kPadButtonNames, kPadButtons, one.substr(0, equals));
        if (button < 0) continue;
        std::string use = one.substr(equals + 1);
        ButtonUse& out = map[button];
        if (!use.empty() && use.back() == '*') {
            out.turbo = true;
            use.pop_back();
        }
        const size_t plus = use.find('+');
        if (plus != std::string::npos)
            out.also = index_of(kXboxButtonNames, kXboxButtons,
                                use.substr(plus + 1));
        out.to = index_of(kXboxButtonNames, kXboxButtons, use.substr(0, plus));
    }
    return map;
}

XboxButton xbox_button(const PadShape& shape, int button) {
    const int changed = shape.buttons[button].to;
    return changed >= 0 && changed < kXboxButtons
               ? static_cast<XboxButton>(changed)
               : standard(shape.mapping, button);
}

xcloud::GamepadFrame read_gamepad(const PadView& pad, int player,
                                  const PadShape& shape, std::uint32_t now_ms) {
    xcloud::GamepadFrame frame;
    frame.index = static_cast<std::uint8_t>(player);
    std::uint32_t buttons = pad.buttons;
    frame.nexus = take_nexus(buttons, player, shape.nexus, now_ms);
    for (int i = 0; i < kPadButtons; ++i) {
        const ButtonUse& use = shape.buttons[i];
        const bool held = buttons >> i & 1;
        if (!(use.turbo ? turbo_pressed(player, i, held, now_ms) : held))
            continue;
        press(frame, xbox_button(shape, i));
        if (use.also >= 0 && use.also < kXboxButtons)
            press(frame, static_cast<XboxButton>(use.also));
    }
    const int left = shape.swap_sticks ? 2 : 0, right = 2 - left;
    std::tie(frame.left_x, frame.left_y) =
        shaped(pad.axes[left], pad.axes[left + 1], shape, shape.invert_left);
    std::tie(frame.right_x, frame.right_y) =
        shaped(pad.axes[right], pad.axes[right + 1], shape, shape.invert_right);
    return frame;
}

bool wheel_held(const PadView& pad, const PadShape& shape) {
    for (int i = 0; i < kPadButtons; ++i)
        if (pad.buttons >> i & 1 && xbox_button(shape, i) == XboxButton::Wheel)
            return true;
    return false;
}

GyroAim::Aim GyroAim::update(const Motion& motion) {
    // At rest the pull is straight down. While the controller is moved it is
    // not quite, so it is followed slowly, and not at all when it is far from
    // its usual strength.
    const float* pull = motion.pull;
    const float strength = std::sqrt(pull[0] * pull[0] + pull[1] * pull[1] +
                                     pull[2] * pull[2]);
    if (strength > 0.5f && strength < 1.5f) {
        const float share = known_ ? 0.05f : 1.0f;
        float length = 0;
        for (int i = 0; i < 3; ++i) {
            up_[i] += (-pull[i] / strength - up_[i]) * share;
            length += up_[i] * up_[i];
        }
        length = std::sqrt(length);
        if (length > 0.01f)
            for (float& part : up_) part /= length;
        known_ = true;
    }
    const float left = motion.turn[0] * up_[0] + motion.turn[1] * up_[1] +
                       motion.turn[2] * up_[2];
    return {-left * 360.0f, motion.turn[0] * 360.0f};
}

void add_aim(xcloud::GamepadFrame& frame, const GyroAim::Aim& aim, float full) {
    const float speed = std::sqrt(aim.right * aim.right + aim.up * aim.up);
    constexpr float kStill = 1.5f;  // a hand is never quite still
    if (speed <= kStill || full <= kStill) return;
    // Games leave a hole around the stick's center: the slightest turn already
    // starts past it, with a ramp so that it does not jump.
    constexpr float kHole = 0.12f;
    const float far = std::min(1.0f, (speed - kStill) / (full - kStill));
    const float out = kHole * std::min(1.0f, (speed - kStill) / 4.0f) +
                      (1.0f - kHole) * far;
    float x = frame.right_x + aim.right / speed * out;
    float y = frame.right_y - aim.up / speed * out;  // up is negative
    const float length = std::sqrt(x * x + y * y);
    if (length > 1.0f) x /= length, y /= length;
    frame.right_x = x;
    frame.right_y = y;
}

}  // namespace gnx
