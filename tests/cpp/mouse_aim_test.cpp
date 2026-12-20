// c++ -std=c++17 tests/cpp/mouse_aim_test.cpp src/core/mouse_aim.cpp
#include "../../src/core/mouse_aim.hpp"

#include <cmath>
#include <cstdio>

using gnx::MouseAim;
using gnx::xcloud::GamepadFrame;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

constexpr float kFull = 2000, kStep = 8;

int main() {
    {  // still: the stick is the player's
        MouseAim aim;
        GamepadFrame pad;
        pad.right_x = 0.3f;
        aim.aim(pad, kStep, kFull);
        CHECK(pad.right_x == 0.3f && pad.right_y == 0);
    }
    {  // which way, as the sticks come: down is positive
        MouseAim aim;
        GamepadFrame pad;
        aim.move(10, 0);
        aim.aim(pad, kStep, kFull);
        CHECK(pad.right_x > 0.14f && pad.right_x < 0.5f && pad.right_y == 0);
        aim.reset();
        pad = {};
        aim.move(0, -10);
        aim.aim(pad, kStep, kFull);
        CHECK(pad.right_x == 0 && pad.right_y < -0.14f);
    }
    {  // a movement is all given out, and then it stops
        MouseAim aim;
        aim.move(30, 40);
        float turned = 0;
        int steps = 0;
        for (; steps < 100; ++steps) {
            GamepadFrame pad;
            aim.aim(pad, kStep, kFull);
            const float out = std::hypot(pad.right_x, pad.right_y);
            if (out == 0) break;
            CHECK(std::fabs(pad.right_y / pad.right_x - 40.0f / 30) < 0.01f);
            const float part = out > 0.18f ? (out - 0.14f) / 0.86f : 0;
            turned += part * kFull * kStep / 1000;
        }
        CHECK(steps > 3 && steps < 25);
        CHECK(turned > 40 && turned < 52);
    }
    {  // at an even speed, an even stick
        MouseAim aim;
        float low = 1, high = 0;
        for (int i = 0; i < 60; ++i) {
            aim.move(i % 2 ? 10 : 6, 0);  // 1000 a second, half of it all
            GamepadFrame pad;
            aim.aim(pad, kStep, kFull);
            if (i < 30) continue;
            low = std::fmin(low, pad.right_x);
            high = std::fmax(high, pad.right_x);
        }
        CHECK(low > 0.5f && high < 0.65f);
    }
    {  // faster than the stick can: it does not go on for long afterwards
        MouseAim aim;
        for (int i = 0; i < 30; ++i) {
            aim.move(500, 0);
            GamepadFrame pad;
            aim.aim(pad, kStep, kFull);
            CHECK(pad.right_x > 0.99f && pad.right_x <= 1);
        }
        int steps = 0;
        for (GamepadFrame pad; steps < 100; ++steps, pad = {}) {
            aim.aim(pad, kStep, kFull);
            if (pad.right_x == 0) break;
        }
        CHECK(steps < 30);
    }
    {  // with the stick too: never past the edge
        MouseAim aim;
        aim.move(400, 0);
        GamepadFrame pad;
        pad.right_y = 0.9f;
        aim.aim(pad, kStep, kFull);
        CHECK(std::hypot(pad.right_x, pad.right_y) <= 1.0001f);
        CHECK(pad.right_x > 0 && pad.right_y > 0);
    }
    std::puts(failures ? "mouse_aim: FAILED" : "mouse_aim: ok");
    return failures != 0;
}
