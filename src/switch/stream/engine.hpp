#pragma once

#include <SDL2/SDL.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../core/auth.hpp"
#include "../../core/clip.hpp"
#include "../../core/link_watch.hpp"
#include "../../core/session.hpp"
#include "../../core/xcloud_protocol.hpp"
#include "../layer.hpp"
#include "../play_overlay.hpp"
#include "audio_player.hpp"
#include "decoded_frame.hpp"
#include "video_decoder.hpp"
#include "video_jitter.hpp"
#ifdef __SWITCH2__
#include "gl_video_renderer.hpp"
#elif defined(__SWITCH__)
#include "dk_video_renderer.hpp"
#endif

extern "C" {
#include <peer_connection.h>
}

namespace gnx::stream {

enum class EngineState {
    Idle,
    StartingSession,   // REST: create session, wait for provisioning
    Negotiating,       // SDP/ICE exchange + DTLS
    WaitingForVideo,   // connected, waiting for the first frame
    Streaming,
    Failed,
    Stopped,
};

// How decoded frames reach the display (Switch deko3d path).
//   Steady: present the NEWEST decoded frame on the ~60 Hz software clock --
//           lowest latency, but uneven arrival timing shows as motion hitches.
//   Smooth: keep one decoded frame in reserve and present in source order on
//           a detected 30/60 Hz cadence -- steadier motion at the cost of
//           about one source frame (~33 ms at 30 fps) of extra latency.
enum class VideoPacing { Steady = 0, Smooth = 1 };

// Native xCloud streaming session: GSSV signaling + libpeer WebRTC +
// NVDEC/SDL video + Opus audio + gamepad input channel.
class Engine {
public:
    Engine(XboxAuth& auth, SDL_Renderer* renderer,
           SDL_Window* window = nullptr);
    ~Engine();

    // Releases the process-wide WebRTC state (libsrtp, usrsctp and its two
    // service threads) that the first Engine brings up. Call once at app
    // exit, after every Engine is gone; no Engine may be created afterwards.
    static void global_shutdown();

    // ad_supported picks the xgpuwebf2p offering instead of the regular
    // cloud one: that is how a title streams without a Game Pass plan (with
    // ads, and with the server-side session cap that comes with it).
    void start(const std::string& title_id, QualityTier tier,
               const std::string& locale = "en-US",
               bool ad_supported = false);
    // Remote play from your own console (xhome offering): the target is the
    // console's serverId; the game is whatever the console runs.
    void start_home(const std::string& server_id, QualityTier tier,
                    const std::string& locale = "en-US");
    void stop();

    // Output gain applied to decoded audio (forwarded to the AudioPlayer). Set
    // from the "volume" setting before each stream start; 1.0 = unchanged.
    void set_audio_gain(float gain) { audio_gain_ = gain; }

    // Video pacing mode (see VideoPacing). Set from the "smooth" setting
    // before each stream start; default Steady.
    void set_pacing(VideoPacing pacing) { pacing_ = pacing; }

    // Luma sharpening level (0=Off..3=High), forwarded to the deko3d
    // renderer. Set from the "sharpness" setting before each stream start.
    void set_sharpness(int level) { sharpness_ = level; }

    // The same two while a stream is on. Render thread.
    void change_audio_gain(float gain) {
        audio_gain_ = gain;
        audio_.set_gain(gain);
    }
    void change_sharpness(int level) {
        sharpness_ = level;
#ifdef __SWITCH2__
        gl_video_.set_sharpness(level);
#elif defined(__SWITCH__)
        dk_video_.set_sharpness(level);
#endif
    }

    // Lines to upscale the video to (0 = no), on Switch 2. Before start() or
    // while a stream is on; render thread.
    // `textures`: kinder to fine textures than to the edges of things.
    void set_upscale(int lines, bool textures) {
#ifdef __SWITCH2__
        gl_video_.set_upscale(lines, textures);
#else
        (void)lines;
        (void)textures;
#endif
    }

    // Where to draw a pointer over the video, from 0 to 1 (Switch 2); off
    // the screen, none. Render thread.
    void set_pointer(float x, float y) {
#ifdef __SWITCH2__
        gl_video_.set_pointer(x, y);
#else
        (void)x;
        (void)y;
#endif
    }

    // Whether send_touch() will be used. Set before start(): the server is
    // told when the stream begins.
    void set_touch(bool enabled) { touch_ = enabled; }

    // What the app draws over the video, where the video goes, and its colours.
    // The layer has to outlive the stream. Render thread.
    void set_layer(layer::Layer* layer) {
#ifdef __SWITCH2__
        gl_video_.set_layer(layer);
#elif defined(__SWITCH__)
        dk_video_.set_layer(layer);
#else
        (void)layer;
#endif
    }
    void set_place(const VideoPlace& place) {
#ifdef __SWITCH2__
        gl_video_.set_place(place);
#elif defined(__SWITCH__)
        dk_video_.set_place(place);
#else
        (void)place;
#endif
    }
    void set_look(const PictureLook& look) {
#ifdef __SWITCH2__
        gl_video_.set_look(look);
#elif defined(__SWITCH__)
        dk_video_.set_look(look);
#else
        (void)look;
#endif
    }

    // The live figures (size, frames, bitrate, loss), in a few lines. Render
    // thread.
    std::string stats_text() const {
#ifdef __SWITCH2__
        return gl_video_.stats_text();
#elif defined(__SWITCH__)
        return dk_video_.stats_text();
#else
        return "";
#endif
    }
    float fps() const {
#ifdef __SWITCH2__
        return gl_video_.fps();
#elif defined(__SWITCH__)
        return dk_video_.fps();
#else
        return 0;
#endif
    }
    // What is being done to get the stream back, or "". The frame on screen is
    // frozen meanwhile.
    std::string recovering() const { return resuming_ ? status() : ""; }

    // The frame on screen, for another thread to ask for its pixels: that can
    // take a while. Empty: there is none. Render thread.
    using FrameSource = std::function<std::shared_ptr<const Switch2Frame>()>;
    FrameSource grab_frame();

    // Keeping the last `seconds` of what arrives, to save them (clip.hpp). It
    // goes on from one stream to the next; `most` is in bytes.
    void keep_clips(int seconds, size_t most) { clips_.start(seconds, most); }
    void drop_clips() { clips_.stop(); }
    bool keeps_clips() const { return clips_.running(); }
    Clip take_clip() const { return clips_.take(); }

    EngineState state() const { return state_; }
    std::string status() const;
    std::string error() const;
    // While it waits in Xbox's queue: the seconds left that Xbox estimates, 0
    // when they have gone by. -1: there is no queue, or no estimate.
    int wait_seconds() const;
    // The connection is losing enough for the player to notice.
    bool weak_link() const { return weak_link_ && !resuming_; }
    // The figures of the connection, as of the last second.
    struct Figures {
        int ping_ms = 0;           // 0: not known yet
        float mbps = 0, loss = 0;  // loss: percent of the packets
        uint32_t lost_frames = 0;  // in all, as `bytes`
        uint64_t bytes = 0;
        float decode_ms = 0;
        int buffer_ms = 0;         // sound waiting to be played
        int seconds = 0;           // since the video began
    };
    Figures figures() const {
        std::lock_guard<std::mutex> lock(figures_mutex_);
        return figures_;
    }
    // The name of Xbox's server; "" for one's own console.
    std::string server() const {
        std::lock_guard<std::mutex> lock(figures_mutex_);
        return server_;
    }
    // How good it is, from 0 to 3, in the last second.
    int link_level() const {
        return resuming_ ? 0 : weak_link_ ? std::min(1, link_level_.load())
                                          : link_level_.load();
    }

    // Render-thread pump: decodes queued video. On Switch it presents each
    // frame through the deko3d renderer (returns nullptr); on PC it returns the
    // SDL texture (nullptr until the first frame).
    SDL_Texture* pump_video();
    int video_width() const { return video_.width(); }
    int video_height() const { return video_.height(); }

    // Switch: take over the display with deko3d for zero-copy video (call after
    // Gfx::suspend). end_deko_output releases it before Gfx::resume. On PC
    // begin returns false and end is a no-op.
    bool begin_deko_output();
    void end_deko_output();

    // frame.index: the player, 0 to kMaxPads - 1. Players after the first are
    // announced to the server the first time they send something.
    static constexpr int kMaxPads = 4;
    void send_gamepad(const xcloud::GamepadFrame& frame);
    // The controller of a player after the first is gone.
    void remove_gamepad(int index);
    // False: it could not be sent now, try again with the next frame.
    bool send_touch(const xcloud::TouchEvent& touch);
    // The same with a mouse: its movement since the last one that was sent.
    bool send_mouse(const xcloud::MouseEvent& mouse);
    void request_keyframe();

    // Player-triggered controller recovery (#61). The player is the only
    // reliable detector of a wedged controller: some wedges leave no trace in
    // any counter we keep. First press re-announces the pad in-band (cheap,
    // no interruption); a second press within 10 s escalates to the
    // same-session reconnect. Safe from the UI thread; the work happens on
    // the worker thread.
    void request_input_recovery() {
        manual_recovery_requests_.fetch_add(1, std::memory_order_relaxed);
    }

    // Writes one line into the active stream log. For UI-side events worth
    // seeing in a bug report (a reopened joystick handle); no-op when no
    // stream is running.
    void log_note(const std::string& line) { log(line); }

    // Controller rumble decoded from the server's "input" channel. The main
    // thread (which owns the SDL joystick) drains the latest command once per
    // frame and actuates it via SDL_JoystickRumble -- keeping every SDL joystick
    // call on one thread avoids racing SDL's own joystick bookkeeping.
    struct RumbleCommand {
        uint16_t low = 0;          // large (low-frequency) motor, 0..0xFFFF
        uint16_t high = 0;         // small (high-frequency) motor, 0..0xFFFF
        uint32_t duration_ms = 0;  // self-terminating, per the server report
    };
    bool take_rumble(RumbleCommand& out);  // true if a fresh command was pending

private:
    bool peer_connected() const;
    void start_common(const std::string& title_id, QualityTier tier,
                      const std::string& locale);
    void worker();
    void decode_loop();  // Switch: dedicated H.264 decode thread (see engine.cpp)
    // Runs the WebRTC session to completion. Returns false only when ICE
    // connected but DTLS/SCTP never came up (dead media path) -- worker()
    // then retries once with a fresh session. Every other outcome, including
    // ordinary failures, returns true.
    bool run_peer(GssvSession& session);
    // Mid-stream reconnect (#61): tears down the dead attempt's peer and
    // re-arms every piece of stream-side state that only start_common
    // normally resets, so the replacement transport negotiates against a
    // clean slate while state_ stays pinned to Streaming. Worker thread.
    void rearm_for_resume();
    // Re-announces the gamepad to the server: ClientMetadata on the input
    // channel plus a remove/add pair on control, i.e. the hotplug path the
    // server already knows how to handle. Cheap and in-band, so it is the
    // first rung of every controller recovery. Worker thread; takes
    // peer_mutex_ itself.
    void revive_input(const char* reason);
    void set_status(const std::string& status);
    void end_session();  // server closed the session: stop, not fail
    void fail(const std::string& error);
    void handle_channel_message(uint16_t sid, const char* data, size_t size);
    void handle_input_report(const uint8_t* data, size_t size);  // rumble, etc.
    void open_data_channels();
    void request_keyframe_locked();  // caller holds peer_mutex_
    void send_on_channel(const char* label, const std::string& payload);
    // *_locked: caller already holds peer_mutex_ (callbacks run under it).
    void send_on_channel_locked(const char* label, const std::string& payload);
    // Returns false when the channel is missing or SCTP rejected the payload
    // (send buffer full during an outage) -- send_gamepad rolls the input
    // sequence number back on failure to keep the numbering contiguous.
    bool send_binary_on_channel_locked(const char* label,
                                       const std::vector<uint8_t>& payload);

    static void on_video(uint8_t* data, size_t size, void* user);
    static void on_audio(uint8_t* data, size_t size, void* user);
    static void on_channel_message(char* data, size_t size, void* user,
                                   uint16_t sid);
    static void on_channel_open(void* user);
    static void on_state_change(PeerConnectionState state, void* user);

    XboxAuth& auth_;
    SDL_Renderer* renderer_;
    SDL_Window* window_ = nullptr;
    Http http_;  // worker-thread HTTP client

    std::atomic<EngineState> state_{EngineState::Idle};
    mutable std::mutex status_mutex_;
    std::string status_;
    std::string error_;

    mutable std::mutex figures_mutex_;
    Figures figures_;
    std::string server_;
    uint64_t bytes_before_ = 0;  // what the transports before this one brought
    uint32_t lost_seen_ = 0;     // of the assembler's count, which starts over
    std::atomic<uint64_t> audio_bytes_{0};
    std::atomic<uint32_t> decode_us_{0};  // smoothed

    EndpointCredentials cloud_;
    std::string title_id_;
    std::string home_server_id_;  // non-empty selects the home (xhome) path
    bool ad_supported_ = false;   // selects the xgpuwebf2p offering
    QualityTier tier_ = QualityTier::P1080HQ;
    std::string locale_ = "en-US";  // streamed console's system language
    float audio_gain_ = 1.0f;       // forwarded to AudioPlayer::set_gain
    VideoPacing pacing_ = VideoPacing::Steady;  // set before start()
    bool touch_ = false;
    int sharpness_ = 0;  // 0=Off..3=High, forwarded to DkVideoRenderer
public:
    void log(const std::string& line);  // also used by the libpeer log sink

private:
    FILE* log_file_ = nullptr;
    std::mutex log_mutex_;

    PeerConnection* peer_ = nullptr;
    // timed_mutex: the render/input thread takes it with a bounded wait
    // (send_gamepad) so a wedged worker can never freeze presentation and
    // input polling behind it (#45).
    std::timed_mutex peer_mutex_;
    std::atomic<PeerConnectionState> peer_state_{PEER_CONNECTION_NEW};
    std::atomic<bool> channels_open_{false};
    std::atomic<bool> handshake_done_{false};
    std::atomic<bool> quit_{false};
    // Set when the server sends serverInitiatedDisconnect (stream stopped on
    // the console, console powering off, another client took over).
    std::atomic<bool> server_ended_{false};
    // run_peer -> worker: the datachannel died mid-stream (#61), retry with
    // a fresh session on the reconnect budget instead of the dead-path one.
    std::atomic<bool> reconnect_requested_{false};
    // True while a mid-stream reconnect is replacing the session. state_ must
    // stay Streaming for its whole duration: the moment it leaves, the main
    // loop's deko hand-off quiesces the engine (stop(), the #33 guard) and
    // aborts the very session request the reconnect depends on. Cleared when
    // the replacement session decodes its first frame.
    std::atomic<bool> resuming_{false};
    std::atomic<Uint64> queue_end_{0};  // tick; 0 = not in a queue
    std::atomic<bool> weak_link_{false};
    std::atomic<int> link_level_{3};
    // The console could not decode the 1440p it was sent: ask for less.
    std::atomic<bool> qhd_failed_{false};
    // Bumped by rearm_for_resume() under video_mutex_. An AU popped from the
    // queue carries the generation it was popped under; a decode that
    // finishes with a stale generation belongs to the dead stream and must
    // not publish a frame or set got_frame_ -- doing so would clear resuming_
    // early, unpin state_, and let the main loop quiesce the engine in the
    // middle of the reconnect.
    std::atomic<uint32_t> stream_gen_{0};
    // Last RTP arrival, video or audio (peer thread). run_peer's stall
    // watchdog uses it to end a stream whose media path died silently.
    std::atomic<Uint64> last_media_ticks_{0};
    // Heartbeat of run_peer's pump loop, stored every iteration. The
    // keepalive thread watches it: the in-loop watchdogs can't see the loop
    // itself wedging inside libpeer (#45), an outside thread can.
    std::atomic<Uint64> worker_tick_{0};
    // Input-path telemetry, logged once per second (input| line): frames
    // sent, dropped waiting for peer_mutex_, rejected by SCTP. The
    // dead-controller reports in #45 were undebuggable without this.
    std::atomic<uint32_t> input_sent_{0};
    std::atomic<uint32_t> input_drop_lock_{0};
    std::atomic<uint32_t> input_send_fail_{0};
    // Server -> client reports on the "input" channel (vibration etc.). The
    // server accepting our packets while its own input side goes silent is
    // the only client-visible trace of the server-side input wedge (#61,
    // second kind) -- sends succeed, so the failure counters above are blind.
    std::atomic<uint32_t> input_rx_{0};
    std::atomic<Uint64> input_rx_last_{0};  // tick of the newest such report
    // Send-buffer backpressure. A refused input send means usrsctp's send
    // buffer is full (EAGAIN): the association stopped draining. Hammering it
    // 125 times a second only adds pressure and holds peer_mutex_ away from
    // the media pump, so back off briefly instead.
    std::atomic<Uint64> input_backoff_until_{0};
    std::atomic<uint32_t> input_backoff_skips_{0};
    std::atomic<uint32_t> input_idle_skips_{0};
    // Idle suppression state (input thread only). Every frame we send on the
    // reliable input channel must be delivered in order, so repeating an
    // unchanged pad state 125 times a second is pure buffer pressure -- it is
    // what fills the send buffer during a lag spike and then makes the server
    // work through stale frames before a current one. The official client
    // suppresses idle pads the same way.
    struct PadSnapshot {
        uint32_t buttons = 0;  // packed digital state
        int16_t lx = 0, ly = 0, rx = 0, ry = 0;
        uint16_t lt = 0, rt = 0;
        bool operator==(const PadSnapshot& o) const {
            return buttons == o.buttons && lx == o.lx && ly == o.ly &&
                   rx == o.rx && ry == o.ry && lt == o.lt && rt == o.rt;
        }
    };
    PadSnapshot last_pad_[kMaxPads];
    Uint64 last_pad_send_[kMaxPads] = {};  // tick of the last frame sent
    // Set by the worker thread on a reconnect, read on the input thread:
    // the replacement transport needs the full pad state once, unsuppressed.
    std::atomic<bool> pad_dirty_[kMaxPads] = {};
    bool pad_announced_[kMaxPads] = {};  // players 2 to 4; under peer_mutex_
    // request_input_recovery() -> worker thread, and the tick of the last
    // manual attempt so a second press can escalate.
    std::atomic<uint32_t> manual_recovery_requests_{0};
    std::atomic<Uint64> last_manual_recovery_{0};

    VideoDecoder video_;  // width()/height() are render-thread reads only
#ifdef __SWITCH2__
    GlesVideoRenderer gl_video_;  // render-thread: OunceVK GLES3 -> display
#elif defined(__SWITCH__)
    DkVideoRenderer dk_video_;  // render-thread: zero-copy NVTEGRA -> display
#endif
    VideoJitterBuffer jitter_;  // worker-thread only (RTP -> access units)
    ClipBuffer clips_;
    AudioPlayer audio_;
    std::mutex video_mutex_;
    std::condition_variable video_cv_;  // wakes decode_loop when an AU arrives
    std::deque<std::vector<uint8_t>> video_queue_;
    std::atomic<bool> got_frame_{false};
    std::atomic<uint64_t> video_bytes_{0};  // RTP video bytes rx (HUD bitrate)

    // Decoded-frame handoff (Switch): decode_thread_ decodes into shared_frame_;
    // the render thread (pump_video) takes its own ref into present_frame_ so it
    // can present while the decode thread keeps producing.
    std::thread decode_thread_;
    std::mutex frame_mutex_;
#ifdef __SWITCH2__
    std::shared_ptr<const Switch2Frame> shared_frame_;
    std::shared_ptr<const Switch2Frame> present_frame_;
#else
    AVFrame* shared_frame_ = nullptr;   // latest decoded (decode thread writes)
    AVFrame* present_frame_ = nullptr;  // render thread's stable ref
#endif
    bool shared_frame_valid_ = false;
    uint64_t shared_frame_seq_ = 0;     // protected by frame_mutex_

    // Smooth pacing (VideoPacing::Smooth): decoded frames queue in source
    // order instead of newest-wins; pump_video presents them on a detected
    // 30/60 Hz cadence with one frame held in reserve to absorb arrival
    // jitter.
    struct SmoothFrame {
#ifdef __SWITCH2__
        std::shared_ptr<const Switch2Frame> frame;
#else
        AVFrame* frame = nullptr;
#endif
        uint64_t seq = 0;
    };
    std::deque<SmoothFrame> smooth_frames_;  // protected by frame_mutex_
    bool smooth_have_present_ = false;       // render thread only
    uint32_t smooth_refresh_phase_ = 0;      // render thread only
    std::atomic<uint32_t> source_refresh_period_{1};  // 1=60fps, 2=30fps
    uint32_t source_fast_streak_ = 0;  // decode thread only
    uint32_t source_slow_streak_ = 0;  // decode thread only
    // Written by the decode thread on every decoded frame; also read by the
    // worker's video-stall watchdog (and reset by it after a suspension).
    std::atomic<Uint64> last_decode_ticks_{0};

    // Pacing telemetry, logged once per second from run_peer (pace| line):
    // new/repeated presents, how many refreshes each frame stayed up, and
    // frames skipped (newest-wins jumps or smooth-queue overflow drops).
    uint64_t last_present_seq_ = 0;        // render thread only
    uint32_t present_hold_refreshes_ = 0;  // render thread only
    std::atomic<uint32_t> pace_new_{0}, pace_repeat_{0};
    std::atomic<uint32_t> pace_hold1_{0}, pace_hold2_{0};
    std::atomic<uint32_t> pace_hold3_{0}, pace_hold4p_{0};
    std::atomic<uint32_t> pace_skip_{0};

    xcloud::InputSerializer input_;
    std::mutex input_mutex_;

    // Server->client rumble. Written by the peer thread (handle_input_report),
    // drained by the main thread (take_rumble). Latest command wins.
    std::mutex rumble_mutex_;
    RumbleCommand rumble_cmd_;
    bool rumble_pending_ = false;
    bool rumble_logged_ = false;  // peer thread only: log the first report once
    Uint64 stream_epoch_ = 0;
    // Render-thread software vsync pacer for the deko3d present (see
    // pump_video), in SDL performance-counter ticks: millisecond deadlines
    // quantized to an uneven 16/17 ms grid; the counter keeps the fraction.
    double next_present_counter_ = 0;
    std::atomic<Uint64> last_keyframe_req_{0};
    std::atomic<uint32_t> pli_sent_{0};  // RTCP PLI keyframe requests

    std::thread thread_;
};

}  // namespace gnx::stream
