#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "config.hpp"
#include "detector.hpp"

class VideoReceiver;
namespace cb { class MakcuDevice; }
class BindTracker;
class ScreenSource;

struct BindState {
    bool aim_held = false;
    bool trigger_held = false;
};

struct EngineOut {
    bool fire = false;
    int move_dx = 0;
    int move_dy = 0;
    bool has_move = false;
};

struct EngineState {
    int cooldown_left_ms = 0;
    float residual_x = 0.0f;
    float residual_y = 0.0f;
    uint32_t rng = 0x2545F491u;   // deterministic per-run cooldown jitter
};

// Pure decision core (engine_core.cpp): no Windows, sockets or serial, so the
// test build can exercise it directly. Aim and trigger receive separate
// detections: the aim FOV is wide, the trigger FOV is a small crosshair box.
EngineOut Decide(const cb::Config& cfg, const Detection& aim_det, const Detection& trigger_det,
                 const BindState& binds, int frame_w, int frame_h, EngineState& st, int delta_ms);

struct EngineStats {
    int fps = 0;
    int loop_hz = 0;      // loop iterations per second (fps only counts new frames)
    int detect_ms = 0;    // ms per second spent in detection
    int bind_ms = 0;      // ms per second spent reading binds (serial polling)
    uint64_t frames = 0;
    uint64_t detections = 0;
    int64_t last_cmd_ms = 0;
    std::string last_error;
    // Newest decision, for the live monitor.
    bool det_found = false;
    float det_cx = 0.0f;
    float det_cy = 0.0f;
    int det_pixels = 0;
    bool trig_found = false;
    float trig_cx = 0.0f;
    float trig_cy = 0.0f;
    int trig_pixels = 0;
    bool aim_held = false;
    bool trigger_held = false;
    bool bot_enabled = false;
};

// Threaded runtime: pulls frames, detects, turns decisions into MAKCU commands.
class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void Start();
    void Stop();
    void Bind(VideoReceiver* video, cb::MakcuDevice* makcu, cb::ConfigStore* cfg);
    EngineStats Stats() const;

private:
    void Loop();
    void HandleFire(const cb::Config& cfg, int64_t now_ms);
    void UpdateStats(int64_t now_ms, bool frame_seen, const Detection& det,
                     const Detection& trig, const BindState& binds, bool enabled);

    VideoReceiver* video_ = nullptr;
    cb::MakcuDevice* makcu_ = nullptr;
    cb::ConfigStore* cfg_store_ = nullptr;

    std::unique_ptr<BindTracker> binds_;
    std::unique_ptr<ScreenSource> screen_;

    std::thread thread_;
    std::atomic<bool> running_{ false };
    std::atomic<bool> stop_{ false };

    EngineState state_;

    // Injected left button: released from the loop, never by sleeping, so aim
    // and detection keep running while a click is held.
    bool holding_ = false;
    int64_t release_at_ms_ = 0;

    mutable std::mutex stats_mu_;
    EngineStats stats_;
    uint64_t fps_window_frames_ = 0;
    uint64_t loop_window_ = 0;
    double detect_us_window_ = 0.0;
    double bind_us_window_ = 0.0;
    int64_t fps_window_start_ms_ = 0;
    int fps_ = 0;
    int loop_hz_ = 0;
    int detect_ms_ = 0;
    int bind_ms_ = 0;
};
