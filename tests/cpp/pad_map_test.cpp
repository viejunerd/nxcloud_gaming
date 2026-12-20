// c++ -std=c++17 tests/cpp/pad_map_test.cpp src/core/pad_map.cpp
#include "../../src/core/pad_map.hpp"

#include <cmath>
#include <cstdio>

#include "../../src/core/link_watch.hpp"

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

static bool near(float a, float b, float by = 0.01f) {
    return std::fabs(a - b) <= by;
}
enum { A, B, X, Y, L3, R3, L, R, ZL, ZR, Plus, Minus, Left, Up, Right, Down };

static xcloud::GamepadFrame press(const PadShape& shape,
                                  std::initializer_list<int> buttons,
                                  std::uint32_t now = 0) {
    PadView pad;
    for (int b : buttons) pad.buttons |= 1u << b;
    return read_gamepad(pad, 0, shape, now);
}

int main() {
    PadShape shape;
    // By position, as always: the Switch's A is where Xbox has its B.
    CHECK(press(shape, {A}).b && !press(shape, {A}).a);
    CHECK(press(shape, {B}).a && press(shape, {X}).y && press(shape, {Y}).x);
    shape.mapping = 1;
    CHECK(press(shape, {A}).a && press(shape, {Y}).y);
    auto all = press(shape, {L, R, ZL, ZR, Plus, Minus, L3, Left, Up});
    CHECK(all.left_shoulder && all.right_shoulder && all.left_trigger == 1 &&
          all.right_trigger == 1 && all.menu && all.view && all.left_thumb &&
          all.dpad_left && all.dpad_up && !all.dpad_down && !all.right_thumb);

    // Changed ones, over either layout; two can be the same.
    shape.mapping = 0;
    shape.buttons = button_map_from("ZL=LB,L=LT,Y=A,R3=Nothing,BAD=A,X=??,,=");
    CHECK(button_map_text(shape.buttons) == "Y=A,R3=Nothing,L=LT,ZL=LB");
    CHECK(press(shape, {ZL}).left_shoulder && press(shape, {ZL}).left_trigger == 0);
    CHECK(press(shape, {L}).left_trigger == 1 && press(shape, {Y}).a &&
          press(shape, {B}).a && press(shape, {X}).y);
    CHECK(!press(shape, {R3}).right_thumb);
    for (int i = 0; i < kPadButtons; ++i)
        for (int to = 0; to < kXboxButtons; ++to) {
            ButtonMap map = no_button_changes();
            map[i].to = to;
            CHECK(button_map_from(button_map_text(map)) == map);
            map[i].turbo = true;
            CHECK(button_map_from(button_map_text(map)) == map);
            map[i].also = (to + 5) % kXboxButtons;
            CHECK(button_map_from(button_map_text(map)) == map);
            map[i].to = -1;
            CHECK(button_map_from(button_map_text(map)) == map);
        }

    // Turbo: pressed and not, ten times a second, from when it goes down.
    shape.buttons = button_map_from("B=*,L3=LB+RB,ZR=+X,-=Wheel,Y=A+B*");
    int downs = 0;
    bool was = false;
    press(shape, {}, 12340);
    CHECK(press(shape, {B}, 12345).a);
    for (std::uint32_t now = 12345; now < 13345; now += 8) {
        const bool is = press(shape, {B}, now).a;
        downs += is && !was;
        was = is;
    }
    CHECK(downs == 10);
    press(shape, {}, 13400);
    CHECK(press(shape, {B}, 13431).a && !press(shape, {B}, 13490).a);
    press(shape, {}, 13500);
    // Two with one, and a button that is the shortcuts' is not the game's.
    CHECK(press(shape, {L3}).left_shoulder && press(shape, {L3}).right_shoulder &&
          !press(shape, {L3}).left_thumb);
    CHECK(press(shape, {ZR}).right_trigger == 1 && press(shape, {ZR}).x);
    CHECK(press(shape, {Y}, 20000).a && press(shape, {Y}, 20010).b);
    CHECK(!press(shape, {Minus}).view && !press(shape, {Minus}).menu);
    PadView held;
    held.buttons = 1u << Minus;
    CHECK(wheel_held(held, shape));
    held.buttons = 1u << B;
    CHECK(!wheel_held(held, shape));

    // For the left-handed: each stick does what the other did.
    PadView turned;
    turned.axes[0] = 1;
    shape.swap_sticks = true;
    auto swapped = read_gamepad(turned, 0, shape, 0);
    CHECK(swapped.right_x == 1 && swapped.left_x == 0);
    shape.swap_sticks = false;

    // The Xbox button is made with the Switch's own, wherever they went.
    shape.buttons = button_map_from("L3=A,R3=B");
    auto nexus = press(shape, {L3, R3});
    CHECK(nexus.nexus && !nexus.a && !nexus.b);
    shape.buttons = no_button_changes();
    shape.nexus = 1;
    nexus = press(shape, {ZL, ZR, Plus});
    CHECK(nexus.nexus && !nexus.menu && nexus.left_trigger == 1);
    CHECK(press(shape, {L3, R3}).left_thumb);
    shape.nexus = 2;
    CHECK(!press(shape, {Minus}, 1000).view);
    CHECK(press(shape, {}, 1200).view);  // short: it was -
    for (int i = 0; i < 3; ++i) CHECK(press(shape, {}, 1210 + i).view);
    CHECK(!press(shape, {}, 1300).view);
    CHECK(!press(shape, {Minus}, 2000).nexus);
    CHECK(press(shape, {Minus}, 2700).nexus && !press(shape, {}, 2800).view);

    // Sticks.
    PadView pad;
    shape = {};
    pad.axes[0] = 0.5f, pad.axes[1] = -0.5f, pad.axes[2] = 1.0f;
    auto frame = read_gamepad(pad, 2, shape, 0);
    CHECK(frame.index == 2 && near(frame.left_x, .5f) && near(frame.left_y, -.5f) &&
          near(frame.right_x, 1));
    shape.invert_left = 1, shape.invert_right = 2;
    frame = read_gamepad(pad, 0, shape, 0);
    CHECK(near(frame.left_x, .5f) && near(frame.left_y, .5f) && near(frame.right_x, -1));
    shape = {};
    shape.curve = 2;
    pad.axes[0] = 0.5f, pad.axes[1] = 0;
    frame = read_gamepad(pad, 0, shape, 0);
    CHECK(near(frame.left_x, .25f) && near(frame.right_x, 1));
    shape.deadzone = 0.15f;
    pad.axes[0] = 0.1f;
    CHECK(read_gamepad(pad, 0, shape, 0).left_x == 0);
    pad.axes[0] = pad.axes[1] = 1;  // a corner some sticks reach
    frame = read_gamepad(pad, 0, shape, 0);
    CHECK(near(std::hypot(frame.left_x, frame.left_y), 1));

    // Moving the controller. Flat on a table, gravity pulls down its z.
    GyroAim gyro;
    Motion flat{{0, 0, 0.1f}, {0, 0, -1}};  // turned to the left, 36 a second
    auto aim = gyro.update(flat);
    CHECK(near(aim.right, -36, .1f) && near(aim.up, 0));
    // Held upright, the same turn of the hands is around its y.
    GyroAim upright;
    aim = upright.update({{0, 0.1f, 0}, {0, -1, 0}});
    CHECK(near(aim.right, -36, .1f));
    aim = upright.update({{0.1f, 0, 0}, {0, -1, 0}});
    CHECK(near(aim.up, 36, .1f) && near(aim.right, 0, .1f));
    GyroAim none;  // no pull yet, as in free fall
    aim = none.update({{0, 0, 0.1f}, {0, 0, 0}});
    CHECK(near(aim.right, -36, .1f));

    frame = {};
    add_aim(frame, {1, 0}, 160);
    CHECK(frame.right_x == 0);  // a hand that shakes
    add_aim(frame, {20, 0}, 160);
    CHECK(frame.right_x > 0.12f && frame.right_x < 0.35f && frame.right_y == 0);
    frame = {};
    add_aim(frame, {0, 400}, 160);
    CHECK(near(frame.right_y, -1) && frame.right_x == 0);
    frame = {};
    frame.right_x = 1;
    add_aim(frame, {0, 400}, 160);
    CHECK(near(std::hypot(frame.right_x, frame.right_y), 1));
    float last = 0;
    for (float speed = 0; speed < 200; speed += 0.5f) {  // never jumps or falls
        frame = {};
        add_aim(frame, {speed, 0}, 160);
        CHECK(frame.right_x >= last && frame.right_x - last < 0.05f);
        last = frame.right_x;
    }
    CHECK(near(last, 1));

    // The connection: not for one bad second, and not flickering.
    LinkWatch link;
    auto run = [&link](const char* seconds) {
        bool shown = false;
        for (; *seconds; ++seconds) shown = link.second(*seconds == 'x');
        return shown;
    };
    CHECK(!run("..x....x...x...."));
    CHECK(run("x.xx"));
    CHECK(run("...") && !run("."));   // until four good ones
    CHECK(!run("xxxxxxxxxx"));        // it was just told
    CHECK(run("xxxxxxxxxxxxxxxxxxxxxxxxx"));
    link.reset();
    CHECK(!link.second(true));

    std::printf(failures ? "%d failed\n" : "pad_map OK\n", failures);
    return failures != 0;
}
