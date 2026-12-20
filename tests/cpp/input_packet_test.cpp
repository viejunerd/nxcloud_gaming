// c++ -std=c++17 tests/cpp/input_packet_test.cpp src/core/xcloud_protocol.cpp
// The bytes expected are the ones src/channel/input/packet.ts makes, from
// github.com/unknownskl/xbox-xcloud-player at 530f053, for the same input:
// a 1920x1080 video and performance.now() = 1234.5.
#include "../../src/core/xcloud_protocol.hpp"

#include <cstdio>
#include <string>

using namespace gnx::xcloud;

static int failures = 0;
#define CHECK(c) \
    do { if (!(c)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

static std::string hex(const std::vector<uint8_t>& bytes) {
    std::string out;
    char two[3];
    for (uint8_t byte : bytes) {
        std::snprintf(two, sizeof(two), "%02x", byte);
        out += two;
    }
    return out;
}

static void same(const char* what, const std::vector<uint8_t>& packet,
                 const std::string& expected) {
    if (hex(packet) == expected) return;
    ++failures;
    std::printf("FAIL %s\n  %s\n  %s expected\n", what, hex(packet).c_str(),
                expected.c_str());
}

static uint32_t number(const std::vector<uint8_t>& packet, size_t at) {
    return packet[at] | packet[at + 1] << 8 | packet[at + 2] << 16 |
           static_cast<uint32_t>(packet[at + 3]) << 24;
}

int main() {
    constexpr int kWidth = 1920, kHeight = 1080;
    constexpr double kNow = 1234.5;
    InputSerializer input;

    same("down",
         input.touch_packet({TouchEvent::Down, 0.25f, 0.5f}, kWidth, kHeight, kNow),
         "04000100000000000000004a9340010101000100ff000000000000"
         "e00100001c02000001");
    same("move",
         input.touch_packet({TouchEvent::Move, 0.75f, 0.125f}, kWidth, kHeight, kNow),
         "04000200000000000000004a9340010101000100ff000000000000"
         "a00500008700000003");
    same("up",
         input.touch_packet({TouchEvent::Up, 0.75f, 0.125f}, kWidth, kHeight, kNow),
         "04000300000000000000004a934001010000000000000000000000"
         "000000000000000002");

    GamepadFrame pad;
    pad.index = 2;
    pad.menu = pad.a = pad.y = pad.dpad_down = true;
    pad.left_shoulder = pad.right_thumb = true;
    pad.left_x = 0.5f;
    pad.left_y = 1;
    pad.right_x = -0.25f;
    pad.right_y = -1;
    pad.left_trigger = 0.5f;
    pad.right_trigger = 1;
    same("third player", input.gamepad_packet(pad, kNow),
         "02000400000000000000004a934001029492ff3f018001e0ff7fff7fffff"
         "0100000000000001");

    // Out of the picture: the nearest pixel of it. The reference does not say.
    const auto before = input.touch_packet({TouchEvent::Move, -0.5f, -2},
                                           kWidth, kHeight, kNow);
    CHECK(number(before, 27) == 0 && number(before, 31) == 0);
    const auto past = input.touch_packet({TouchEvent::Move, 1, 3}, kWidth,
                                         kHeight, kNow);
    CHECK(number(past, 27) == 1919 && number(past, 31) == 1079);

    // A packet that was not sent gives its number back.
    CHECK(input.sequence() == 6);
    input.rollback_sequence();
    CHECK(number(input.gamepad_packet(pad, kNow), 2) == 6);

    same("mouse",
         input.mouse_packet({-12, 34, MouseEvent::Left | MouseEvent::Right}, kNow),
         "20000700000000000000004a934001f4ffffff22000000"
         "00000000000000000300");

    std::printf("%s\n", failures ? "FAILED" : "input packets OK");
    return failures != 0;
}
