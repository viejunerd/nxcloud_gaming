// c++ -std=c++17 tests/cpp/picture_look_test.cpp src/core/picture_look.cpp
#include "../../src/core/picture_look.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace gnx;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

struct Rgb { float r, g, b; };

static Rgb shown(const PictureLook& look, float y, float u, float v,
                 bool full = false) {
    float m[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f,    -0.2132f,
                  2.1124f, 1.7927f, -0.5329f, 0.0f};
    if (full) {
        const float f[9] = {1, 1, 1, 0, -0.1873f, 1.8556f, 1.5748f, -0.4681f, 0};
        for (int i = 0; i < 9; ++i) m[i] = f[i];
    }
    float offset[3] = {full ? 0.0f : 16 / 255.0f, 128 / 255.0f, 128 / 255.0f};
    apply_look(look, m, offset);
    const float in[3] = {y - offset[0], u - offset[1], v - offset[2]};
    float out[3] = {};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            out[row] += m[column * 3 + row] * in[column];
    return {out[0], out[1], out[2]};
}
static bool near(float a, float b) { return std::fabs(a - b) < 0.004f; }

int main() {
    const float half = 128 / 255.0f;
    auto luma = [](float grey) { return (16 + 219 * grey) / 255.0f; };
    const PictureLook plain;
    for (float grey : {0.0f, 0.25f, 0.5f, 1.0f}) {
        const Rgb c = shown(plain, luma(grey), half, half);
        CHECK(near(c.r, grey) && near(c.g, grey) && near(c.b, grey));
    }
    // Greys stay grey whatever is chosen; brightness adds, contrast turns
    // around the middle.
    for (int full = 0; full < 2; ++full)
        for (int brightness = -2; brightness <= 2; ++brightness)
            for (int contrast = -2; contrast <= 2; ++contrast)
                for (int saturation = -2; saturation <= 2; ++saturation)
                    for (int vision = 0; vision <= 3; ++vision) {
                        const PictureLook look{brightness, contrast, saturation,
                                               vision};
                        const Rgb c = shown(look, full ? 0.5f : luma(0.5f),
                                            half, half, full);
                        const float want = 0.5f + 0.05f * brightness;
                        CHECK(near(c.r, want) && near(c.g, want) &&
                              near(c.b, want));
                    }
    CHECK(shown({0, 2, 0, 0}, luma(0.9f), half, half).g > 0.95f &&
          shown({0, 2, 0, 0}, luma(0.1f), half, half).g < 0.05f);
    // Saturation: further from grey, as bright as before.
    const Rgb red = shown(plain, 0.4f, 0.4f, 0.7f);
    const Rgb more = shown({0, 0, 2, 0}, 0.4f, 0.4f, 0.7f);
    const Rgb less = shown({0, 0, -2, 0}, 0.4f, 0.4f, 0.7f);
    auto bright = [](Rgb c) { return .2126f * c.r + .7152f * c.g + .0722f * c.b; };
    CHECK(more.r - more.g > red.r - red.g && less.r - less.g < red.r - red.g);
    CHECK(near(bright(more), bright(red)) && near(bright(less), bright(red)));
    // For colour blindness, a red and a green that look the same get to be
    // apart in blue too.
    const Rgb red2 = shown({0, 0, 0, 1}, 0.4f, half, 0.65f);
    const Rgb green2 = shown({0, 0, 0, 1}, 0.4f, half, 0.35f);
    const Rgb red1 = shown(plain, 0.4f, half, 0.65f);
    const Rgb green1 = shown(plain, 0.4f, half, 0.35f);
    CHECK(std::fabs(red2.b - green2.b) > std::fabs(red1.b - green1.b) + 0.1f);
    // Out of range is as far as it goes.
    CHECK(near(shown({9, 9, 9, 9}, 0.4f, half, half).g,
               shown({2, 2, 2, 0}, 0.4f, half, half).g));
    std::printf(failures ? "%d failed\n" : "ok\n", failures);
    return failures != 0;
}
