#include "engine.hpp"

#include <chrono>
#include <cstdlib>

#include <winsock2.h>
#include <windows.h>

#include "bind_tracker.hpp"
#include "hsv.hpp"
#include "makcu.hpp"
#include "video.hpp"
#include "valorant.hpp"

namespace {

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

// BitBlt capture of the primary monitor, used for local testing without PC1.
class ScreenSource {
public:
    ScreenSource() = default;
    ~ScreenSource() { Release(); }

    FramePtr Capture() {
        const int width = GetSystemMetrics(SM_CXSCREEN);
        const int height = GetSystemMetrics(SM_CYSCREEN);
        if (width <= 0 || height <= 0) return nullptr;

        if (width != width_ || height != height_) {
            Release();
            screen_dc_ = GetDC(nullptr);
            if (!screen_dc_) return nullptr;
            mem_dc_ = CreateCompatibleDC(screen_dc_);
            bitmap_ = CreateCompatibleBitmap(screen_dc_, width, height);
            if (!mem_dc_ || !bitmap_) { Release(); return nullptr; }
            old_bitmap_ = SelectObject(mem_dc_, bitmap_);
            width_ = width;
            height_ = height;

            info_ = {};
            info_.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info_.bmiHeader.biWidth = width;
            info_.bmiHeader.biHeight = -height;   // top-down rows
            info_.bmiHeader.biPlanes = 1;
            info_.bmiHeader.biBitCount = 32;
            info_.bmiHeader.biCompression = BI_RGB;
        }

        if (!BitBlt(mem_dc_, 0, 0, width, height, screen_dc_, 0, 0, SRCCOPY | CAPTUREBLT))
            return nullptr;

        auto frame = std::make_shared<Frame>();
        frame->width = width;
        frame->height = height;
        frame->stride = width * 4;
        frame->bgra.resize(static_cast<size_t>(width) * height * 4);
        if (!GetDIBits(mem_dc_, bitmap_, 0, static_cast<UINT>(height), frame->bgra.data(),
                       &info_, DIB_RGB_COLORS))
            return nullptr;

        // GDI leaves alpha at 0; the detector ignores it but keep frames sane.
        for (size_t i = 3; i < frame->bgra.size(); i += 4) frame->bgra[i] = 255;

        frame->seq = ++seq_;
        frame->timestamp_ms = NowMs();
        return frame;
    }

private:
    void Release() {
        if (mem_dc_ && old_bitmap_) SelectObject(mem_dc_, old_bitmap_);
        if (bitmap_) DeleteObject(bitmap_);
        if (mem_dc_) DeleteDC(mem_dc_);
        if (screen_dc_) ReleaseDC(nullptr, screen_dc_);
        mem_dc_ = nullptr;
        bitmap_ = nullptr;
        screen_dc_ = nullptr;
        old_bitmap_ = nullptr;
        width_ = height_ = 0;
    }

    HDC screen_dc_ = nullptr;
    HDC mem_dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    BITMAPINFO info_{};
    int width_ = 0;
    int height_ = 0;
    uint64_t seq_ = 0;
};

Engine::Engine()
    : binds_(std::make_unique<BindTracker>()),
      screen_(std::make_unique<ScreenSource>()) {
    std::srand(static_cast<unsigned>(GetTickCount64()));
}

Engine::~Engine() {
    Stop();
}

void Engine::Bind(VideoReceiver* video, cb::MakcuDevice* makcu, cb::ConfigStore* cfg) {
    video_ = video;
    makcu_ = makcu;
    cfg_store_ = cfg;
}

void Engine::Start() {
    if (running_.load()) return;
    stop_.store(false);
    running_.store(true);
    fps_window_start_ms_ = NowMs();
    loop_window_ = 0;
    detect_us_window_ = 0.0;
    bind_us_window_ = 0.0;
    thread_ = std::thread(&Engine::Loop, this);
}

void Engine::Stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
    running_.store(false);
}

EngineStats Engine::Stats() const {
    std::lock_guard<std::mutex> lock(stats_mu_);
    EngineStats out = stats_;
    out.fps = fps_;
    out.loop_hz = loop_hz_;
    out.detect_ms = detect_ms_;
    out.bind_ms = bind_ms_;
    return out;
}

void Engine::Loop() {
    const int64_t start_ms = NowMs();
    int64_t prev_ms = start_ms;
    int64_t last_capture_ms = 0;
    uint64_t last_seq = 0;
    bool have_frame = false;

    while (!stop_.load()) {
        const int64_t now = NowMs();
        const int delta = static_cast<int>(now - prev_ms);
        prev_ms = now;
        ++loop_window_;

        // Release a held injected click on schedule; never sleep in the loop.
        if (holding_ && now >= release_at_ms_) {
            if (makcu_) makcu_->Send(cb::makcu::CmdButton(1, 0));
            holding_ = false;
        }

        if (!cfg_store_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        cb::Config cfg = cfg_store_->Snapshot();

        BindState binds;
        if (binds_) {
            const auto bind_start = std::chrono::steady_clock::now();
            bool master_held = false;
            bool master_edge = false;
            binds_->Update(cfg, makcu_, now, &binds.aim_held, &binds.trigger_held,
                           &master_held, &master_edge);

            if (cfg.toggle_bind.kind != 0) {
                if (cfg.toggle_bind.mode == 1) {
                    if (master_edge) {
                        cfg_store_->Edit([](cb::Config& c) { c.enabled = !c.enabled; });
                        cfg = cfg_store_->Snapshot();
                    }
                } else if (cfg.enabled != master_held) {
                    const bool want = master_held;
                    cfg_store_->Edit([want](cb::Config& c) { c.enabled = want; });
                    cfg = cfg_store_->Snapshot();
                }
            }
            bind_us_window_ += std::chrono::duration<double, std::micro>(
                                   std::chrono::steady_clock::now() - bind_start).count();
        }

        FramePtr frame;
        bool new_frame = false;

        if (cfg.source == 0) {
            if (now - last_capture_ms >= 12) {       // ~80 Hz cap for BitBlt
                last_capture_ms = now;
                frame = screen_ ? screen_->Capture() : nullptr;
                new_frame = frame != nullptr;
            }
        } else if (video_) {
            FramePtr latest = video_->Latest();
            if (latest && (!have_frame || latest->seq != last_seq)) {
                frame = latest;
                last_seq = latest->seq;
                have_frame = true;
                new_frame = true;
            }
        }

        Detection aim_det;
        Detection trigger_det;
        if (frame && frame->width > 0 && frame->height > 0) {
            cb::HsvRange ranges[3];
            int range_count = 0;
            for (const cb::ColorPreset& color : cfg.colors) {
                if (color.enabled && range_count < 3)
                    ranges[range_count++] = cb::ExpandSv(color.range, cfg.tolerance);
            }
            if (range_count > 0) {
                const auto detect_start = std::chrono::steady_clock::now();
                if (cfg.mode != 0) {   // aim allowed
                    const RectI aim_roi = FovRect(frame->width, frame->height, cfg.fov_w, cfg.fov_h,
                                                  cfg.fov_off_x, cfg.fov_off_y);
                    aim_det = Detect(*frame, aim_roi, ranges, range_count, cfg.min_pixels,
                                     cfg.fov_shape == 1, cfg.detect_gap);
                }
                if (cfg.mode != 1) {   // trigger allowed: small crosshair box
                    const RectI trig_roi = FovRect(frame->width, frame->height,
                                                   cfg.trigger_fov_w, cfg.trigger_fov_h, 0, 0);
                    trigger_det = Detect(*frame, trig_roi, ranges, range_count, cfg.min_pixels,
                                         false, cfg.detect_gap);
                }
                detect_us_window_ += std::chrono::duration<double, std::micro>(
                                         std::chrono::steady_clock::now() - detect_start).count();
            }
        }

        const int frame_w = frame ? frame->width : 0;
        const int frame_h = frame ? frame->height : 0;
        const EngineOut out = Decide(cfg, aim_det, trigger_det, binds, frame_w, frame_h, state_, delta);

        const bool link = makcu_ && makcu_->Connected();
        if (link && (out.fire || out.has_move)) {
            if (out.fire && !holding_) HandleFire(cfg, now);
            if (out.has_move) {
                makcu_->Send(cb::makcu::CmdMove(out.move_dx, out.move_dy, cfg.aim_segments));
            }
            std::lock_guard<std::mutex> lock(stats_mu_);
            stats_.last_cmd_ms = NowMs();
        }

        // In trigger-only mode the crosshair detection is the useful target to
        // show on the monitor; otherwise the aim detection is the main one.
        const Detection& shown = (cfg.mode == 0) ? trigger_det : aim_det;
        UpdateStats(now, new_frame, shown, trigger_det, binds, cfg.enabled);

        if (!new_frame) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // Never leave the injected button held if the thread stops mid-click.
    if (holding_) {
        if (makcu_) makcu_->Send(cb::makcu::CmdButton(1, 0));
        holding_ = false;
    }
}

void Engine::HandleFire(const cb::Config& cfg, int64_t now_ms) {
    if (!makcu_) return;

    if (cfg.click_count > 1) {
        makcu_->Send(cb::makcu::CmdClick(1, cfg.click_count, cfg.hold_ms));
        return;
    }

    int hold = cfg.hold_ms;
    if (cfg.hold_rand_ms > 0) {
        const int span = cfg.hold_rand_ms;
        hold += (std::rand() % (span + 1)) - span / 2;
    }
    if (hold < 1) hold = 1;

    if (!makcu_->Send(cb::makcu::CmdButton(1, 1))) return;
    holding_ = true;
    release_at_ms_ = now_ms + hold;
}

void Engine::UpdateStats(int64_t now_ms, bool frame_seen, const Detection& det,
                         const Detection& trig, const BindState& binds, bool enabled) {
    std::lock_guard<std::mutex> lock(stats_mu_);
    if (frame_seen) {
        ++stats_.frames;
        ++fps_window_frames_;
        if (det.found) ++stats_.detections;
        // Keep the newest decision for the monitor. Do not overwrite it on
        // iterations without a new frame, or the readout would flicker.
        stats_.det_found = det.found;
        stats_.det_cx = det.cx;
        stats_.det_cy = det.cy;
        stats_.det_pixels = det.pixels;
        stats_.trig_found = trig.found;
        stats_.trig_cx = trig.cx;
        stats_.trig_cy = trig.cy;
        stats_.trig_pixels = trig.pixels;
    }
    stats_.aim_held = binds.aim_held;
    stats_.trigger_held = binds.trigger_held;
    stats_.bot_enabled = enabled;

    if (now_ms - fps_window_start_ms_ >= 1000) {
        fps_ = static_cast<int>(fps_window_frames_);
        loop_hz_ = static_cast<int>(loop_window_);
        detect_ms_ = static_cast<int>(detect_us_window_ / 1000.0);
        bind_ms_ = static_cast<int>(bind_us_window_ / 1000.0);
        fps_window_frames_ = 0;
        loop_window_ = 0;
        detect_us_window_ = 0.0;
        bind_us_window_ = 0.0;
        fps_window_start_ms_ = now_ms;
    }
}
