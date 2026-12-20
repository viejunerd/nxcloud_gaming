#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gnx::xcloud {

// Application-layer protocol on top of the WebRTC data channels
// ("input" binary packets + "control"/"message" JSON), as spoken by
// xbox.com/play. Reference: greenlight, green-vita.

// ---- data channel configs (label / protocol / reliability) ----------------
struct ChannelConfig {
    const char* label;
    const char* protocol;
    bool ordered;
    int max_retransmits;  // -1 = reliable
};

constexpr ChannelConfig kControlChannel{"control", "controlV1", true, -1};
// Reliable and ordered, which is what both the official client
// (setupLegacyInputDataChannel: ordered, no maxRetransmits) and greenlight
// use for protocol "1.0". It has to be: a v1 report is absolute pad state
// numbered by a running sequence, and the server stops applying input once it
// sees a gap in that numbering (#45). An unreliable channel turns ordinary
// packet loss into exactly such a gap. Loss tolerance on this channel is a
// protocol-level feature instead: the "2.0" model (unreliableinput +
// reliableinput, frame deltas with acks) is built for it.
constexpr ChannelConfig kInputChannel{"input", "1.0", true, -1};
constexpr ChannelConfig kMessageChannel{"message", "messageV1", true, -1};
constexpr ChannelConfig kChatChannel{"chat", "chatV1", true, -1};

// ---- gamepad state --------------------------------------------------------
struct GamepadFrame {
    uint8_t index = 0;
    bool nexus = false, menu = false, view = false;
    bool a = false, b = false, x = false, y = false;
    bool dpad_up = false, dpad_down = false, dpad_left = false,
         dpad_right = false;
    bool left_shoulder = false, right_shoulder = false;
    bool left_thumb = false, right_thumb = false;
    float left_x = 0, left_y = 0, right_x = 0, right_y = 0;  // -1..1
    float left_trigger = 0, right_trigger = 0;               // 0..1
};

// One finger on the picture. x and y go from 0 to 1 across it.
struct TouchEvent {
    enum Type : uint8_t { Down = 1, Up = 2, Move = 3 };
    Type type = Down;
    float x = 0, y = 0;
};

// What a mouse did since the last one: how far it went, and what it has down.
struct MouseEvent {
    enum Button : uint8_t { Left = 1, Right = 2, Middle = 4 };
    int32_t x = 0, y = 0;  // to the right, and down
    uint8_t buttons = 0;
    bool operator==(const MouseEvent& o) const {
        return x == o.x && y == o.y && buttons == o.buttons;
    }
};

// Serializes gamepad reports for the "input" channel with a running sequence.
class InputSerializer {
public:
    // First packet after the channel opens.
    std::vector<uint8_t> client_metadata(uint8_t max_touchpoints = 0);
    std::vector<uint8_t> gamepad_packet(const GamepadFrame& frame,
                                        double elapsed_ms);

    // For a video of width x height. Laid out as the reference client's
    // pointer report (xbox-xcloud-player, channel/input/packet.ts).
    std::vector<uint8_t> touch_packet(const TouchEvent& touch, int width,
                                      int height, double elapsed_ms);

    // Relative movement, as the reference client's mouse report.
    std::vector<uint8_t> mouse_packet(const MouseEvent& mouse,
                                      double elapsed_ms);

    // The server must see contiguous sequence numbers (the reference client
    // assigns them at actual send time, so it can never skip one). A packet
    // that was built but never handed to SCTP must give its number back.
    void rollback_sequence() { --sequence_; }
    uint32_t sequence() const { return sequence_; }

private:
    uint32_t sequence_ = 0;
};

// ---- control / message channel JSON ---------------------------------------
std::string authorization_request();
std::string gamepad_changed(uint8_t index, bool was_added);
std::string user_requested_resolution(const char* alias);
std::string video_keyframe_requested();
std::string message_handshake();
bool is_handshake_ack(const std::string& payload);

// Sent on the "message" channel after HandshakeAck. Declares client
// capabilities incl. resolution and max bitrate — this is our quality lever.
std::vector<std::string> startup_messages(int width, int height,
                                          int max_bitrate_kbps, int fps,
                                          bool touch = false);

}  // namespace gnx::xcloud
