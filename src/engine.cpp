#include "engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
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

std::string ExeDir() {
    char module[MAX_PATH] = {};
    if (!GetModuleFileNameA(nullptr, module, MAX_PATH)) return {};
    std::string path(module);
    const size_t slash = path.find_last_of("\\/");
    if (slash == std::string::npos) return {};
    path.resize(slash + 1);
    return path;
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

    // A stale lock from a previous session must never survive a restart.
    lock_x_ = false;
    lock_y_ = false;
    last_link_ = false;
    lock_policy_.Reset();
    last_sent_count_ = 0;
    last_motion_ms_ = 0;
    last_unlock_ms_ = 0;
    ForceMouseUnlock();

    // Diagnostic trace: one line per second with the full aim pipeline state.
    // This separates "no target", "bind not held", "planner rejected the
    // observation", "planner produced nothing" and "MAKCU write failed".
    const std::string diag_path = ExeDir() + "CB-diag.log";
    diag_file_ = std::fopen(diag_path.c_str(), "w");
    diag_lines_ = 0;
    last_diag_ms_ = NowMs();
    if (diag_file_) {
        const std::string exe_dir = ExeDir();
        std::fprintf(diag_file_,
                     "# CB diagnostics: one line per second; time is the engine "
                     "steady clock in ms\n");
        std::fprintf(diag_file_, "# exe=%s ini=%sCB.ini\n", exe_dir.c_str(),
                     exe_dir.c_str());
        std::fflush(diag_file_);
    }

    // ABCurves DLL sits beside the exe. A missing DLL is reported in the UI
    // instead of preventing the detector/trigger from starting.
    cb::Config start_cfg = cfg_store_ ? cfg_store_->Snapshot() : cb::DefaultConfig();
    const std::string profile_path = ExeDir() + "CB.profile";
    const std::string dll_path = ExeDir() + "abcurves.dll";
    std::string aim_error;
    const bool aim_ready =
        aim_assist_.Init(dll_path, profile_path, start_cfg.aim_model_ms, &aim_error);
    {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_.aim_status = aim_assist_.Status();
        stats_.aim_version = aim_assist_.Version();
        stats_.profile_status = aim_assist_.ProfileStatus();
        stats_.profile_embedded = aim_assist_.ProfileIsEmbedded();
        stats_.aim_model_ms = aim_assist_.ModelMs();
        stats_.aim_reports = 0;
        if (!aim_ready) stats_.last_error = aim_error;
    }
    was_aim_engaged_ = false;

    have_last_frame_ = false;
    last_frame_ms_ = 0;
    last_frame_w_ = 0;
    last_frame_h_ = 0;
    last_aim_det_ = Detection{};
    last_trigger_det_ = Detection{};

    aim_stream_.Clear();
    aim_stream_.Start([this](int dx, int dy) {
        if (!makcu_ || !makcu_->Connected()) return false;
        return makcu_->Send(cb::makcu::CmdMove(dx, dy));
    });
    // Start() opens a new send generation with zeroed cumulative totals.
    ResetAimTrail();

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

    // Halt injected traffic first, then write an unconditional release even if
    // the engine thread is still blocked inside a planner call. Send() is
    // serialised by the device writer mutex, so this is safe from the UI thread.
    aim_stream_.Stop();
    if (makcu_ && makcu_->Connected()) {
        makcu_->Send(cb::makcu::CmdLockX(0));
        makcu_->Send(cb::makcu::CmdLockY(0));
    }
    if (thread_.joinable()) thread_.join();
    aim_stream_.Stop();

    // The cached flags can be wrong if a setter was dropped; release again
    // after the loop has stopped touching them.
    lock_policy_.Reset();
    ForceMouseUnlock();
    aim_assist_.End(NowMs());
    aim_assist_.Shutdown();
    was_aim_engaged_ = false;
    aim_stream_.Clear();

    if (holding_) {
        if (makcu_) makcu_->Send(cb::makcu::CmdButton(1, 0));
        holding_ = false;
    }
    if (diag_file_) {
        std::fclose(diag_file_);
        diag_file_ = nullptr;
    }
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

void Engine::SetMouseLock(bool on) {
    // A shutdown that starts mid-iteration must never re-acquire the lock
    // after Stop() has already sent its unconditional release.
    if (stop_.load()) on = false;
    if (!makcu_ || !makcu_->Connected()) {
        lock_x_ = false;
        lock_y_ = false;
        return;
    }

    if (on) {
        if (!lock_x_ && makcu_->Send(cb::makcu::CmdLockX(1))) lock_x_ = true;
        if (!lock_y_ && makcu_->Send(cb::makcu::CmdLockY(1))) lock_y_ = true;
        return;
    }

    // A cached "off" does not prove the firmware is unlocked: a setter can be
    // written to the port and still be ignored. Resend the release pair
    // whenever one axis is marked locked, and once per second as a heartbeat.
    const std::int64_t now = NowMs();
    const bool retry = lock_x_ || lock_y_;
    if (!retry && now - last_unlock_ms_ < 1000) return;
    ForceMouseUnlock();
}

void Engine::ForceMouseUnlock() {
    if (!makcu_ || !makcu_->Connected()) {
        lock_x_ = false;
        lock_y_ = false;
        return;
    }
    // Send both even if the cached state already says unlocked.
    if (makcu_->Send(cb::makcu::CmdLockX(0))) lock_x_ = false;
    if (makcu_->Send(cb::makcu::CmdLockY(0))) lock_y_ = false;
    last_unlock_ms_ = NowMs();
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

        const bool link = makcu_ && makcu_->Connected();
        if (link != last_link_) {
            if (link) {
                // A fresh link may preserve the device-side lock state.
                lock_x_ = false;
                lock_y_ = false;
                ForceMouseUnlock();
            } else {
                lock_x_ = false;
                lock_y_ = false;
                lock_policy_.Reset();
                last_motion_ms_ = 0;
                aim_assist_.End(now);
                aim_stream_.Clear();
                was_aim_engaged_ = false;
            }
            last_link_ = link;
        }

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

        bool fresh_detection = false;
        if (frame && frame->width > 0 && frame->height > 0) {
            fresh_detection = true;
            last_frame_w_ = frame->width;
            last_frame_h_ = frame->height;
            last_frame_ts_ms_ = frame->timestamp_ms > 0 ? frame->timestamp_ms : now;
            last_frame_ms_ = now;
            have_last_frame_ = true;

            Detection fresh_aim;
            Detection fresh_trigger;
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
                    fresh_aim = Detect(*frame, aim_roi, ranges, range_count, cfg.min_pixels,
                                       cfg.fov_shape == 1, AimDetectGap(cfg.detect_gap),
                                       true);
                }
                if (cfg.mode != 1) {   // trigger allowed: small crosshair box
                    const RectI trig_roi = FovRect(frame->width, frame->height,
                                                   cfg.trigger_fov_w, cfg.trigger_fov_h, 0, 0);
                    fresh_trigger = Detect(*frame, trig_roi, ranges, range_count, cfg.min_pixels,
                                           false, cfg.detect_gap);
                }
                detect_us_window_ += std::chrono::duration<double, std::micro>(
                                         std::chrono::steady_clock::now() - detect_start).count();
            }

            last_aim_det_ = fresh_aim;
            last_trigger_det_ = fresh_trigger;
        }

        // The video clock and the engine clock are different. Reuse the last
        // detection between frames, but do not turn a stalled stream into an
        // invisible target forever.
        const int64_t frame_age = have_last_frame_ ? (now - last_frame_ms_) : 1000000;
        Detection aim_det = (frame_age <= 150) ? last_aim_det_ : Detection{};
        Detection trigger_det = (frame_age <= 50) ? last_trigger_det_ : Detection{};
        const int frame_w = have_last_frame_ ? last_frame_w_ : 0;
        const int frame_h = have_last_frame_ ? last_frame_h_ : 0;

        const EngineOut out = Decide(cfg, aim_det, trigger_det, binds, frame_w, frame_h,
                                     state_, delta, false);

        const bool aim_held = binds.aim_held && cfg.enabled && cfg.mode != 0;
        cb::AimAssistTuning tuning;
        tuning.model_ms = cfg.aim_model_ms;
        tuning.humanize_ms = cfg.aim_humanize_ms;
        tuning.assist_pct = cfg.aim_assist_pct;
        tuning.hold_ms = cfg.aim_hold_ms;
        tuning.latency_ms = cfg.aim_latency_ms;
        tuning.deadband_px = cfg.aim_deadband_px;
        tuning.hysteresis_px = cfg.aim_hysteresis_px;
        tuning.max_step = cfg.aim_max_step;
        tuning.sens = cfg.sens;
        tuning.lock_mouse = cfg.aim_lock_mouse;

        if (aim_assist_.Ready() && !aim_assist_.Engaged() &&
            aim_assist_.ModelMs() != cfg.aim_model_ms) {
            std::string model_error;
            aim_assist_.EnsureModel(cfg.aim_model_ms, &model_error);
        }

        if (fresh_detection) {
            cb::AimObservation observation;
            observation.found = out.aim_found;
            observation.error_x_px = out.aim_error_px_x;
            observation.error_y_px = out.aim_error_px_y;
            observation.frame_w = frame_w;
            observation.frame_h = frame_h;
            observation.game_width = out.aim_game_width;
            observation.cover_width_game_px = out.aim_cover_width_game_px;
            observation.game_hfov_deg = out.aim_game_hfov_deg;
            observation.video_hfov_deg = out.aim_video_hfov_deg;
            // The image is latency_ms old even though the receiver stamps it
            // after decode. Use the same age the host compensates for.
            observation.capture_ms =
                AimCaptureMs(now, cfg.aim_latency_ms, last_frame_ts_ms_);
            observation.receipt_ms = now;
            if (observation.capture_ms > observation.receipt_ms)
                observation.capture_ms = observation.receipt_ms;
            observation.sent_dx_counts = aim_stream_.SentDx();
            observation.sent_dy_counts = aim_stream_.SentDy();
            aim_assist_.Observe(observation, now, aim_held, tuning);
        }
        aim_assist_.Tick(now, aim_held, tuning);

        if (aim_assist_.Engaged() && !was_aim_engaged_) ResetAimTrail();

        // The lock follows reports that were actually written, not the mere
        // existence of an engagement. A planner that stalls outside the
        // deadband therefore releases the physical mouse after the short tail.
        const std::uint64_t sent_count = aim_stream_.Sent();
        if (sent_count != last_sent_count_) {
            last_sent_count_ = sent_count;
            last_motion_ms_ = now;
        }
        const bool lock_now = lock_policy_.Update(now, aim_assist_.LockWanted(),
                                                  last_motion_ms_);
        SetMouseLock(lock_now);

        // Anti-stall trim only (old/stale backlog). Keep enough queued reports
        // for smooth 1ms output; NEVER reset ABCurves planner state.
        aim_stream_.Trim(now, 64, 120);

        // Backpressure: pause generation when queue is saturated, resume when drained.
        int pending_now = aim_stream_.Pending();
        if (aim_backpressure_) {
            if (pending_now <= 16) aim_backpressure_ = false;
        } else if (pending_now > 32) {
            aim_backpressure_ = true;
        }
        if (!aim_backpressure_) {
            // Pump while there is room; no fixed 2-cycle cap when queue is healthy.
            for (int pump_i = 0; pump_i < 8 && aim_stream_.Pending() <= 24; ++pump_i) {
                const std::uint64_t before_gen = aim_assist_.Reports();
                const int before_pending = aim_stream_.Pending();
                aim_assist_.Pump(now, before_pending, tuning,
                                 [this](std::int64_t due_ms, int dx, int dy) {
                                     aim_stream_.PushAt(due_ms, dx, dy);
                                 });
                const bool made_progress =
                    (aim_assist_.Reports() != before_gen) ||
                    (aim_stream_.Pending() != before_pending);
                if (!made_progress) break;
            }
        }

        const bool aim_engaged = aim_assist_.Engaged();
        if (was_aim_engaged_ && !aim_engaged) {
            aim_stream_.Clear();
            aim_backpressure_ = false;
            last_motion_ms_ = 0;
            lock_policy_.Reset();
            SetMouseLock(false);
        }
        was_aim_engaged_ = aim_engaged;
        UpdateAimTrail(now);
        WriteDiagnostics(cfg, now, fresh_detection, out, binds);

        if (link && out.fire && !holding_) HandleFire(cfg, now);

        // In trigger-only mode the crosshair detection is the useful target to
        // show on the monitor; otherwise the aim detection is the main one.
        const Detection& shown = (cfg.mode == 0) ? trigger_det : aim_det;
        UpdateStats(now, new_frame, shown, trigger_det, binds, cfg.enabled,
                    aim_assist_.Engaged(), aim_assist_.AssistActive(),
                    aim_assist_.DeadbandActive(), aim_assist_.Weight(),
                    lock_x_ || lock_y_, aim_stream_.Sent());

        if (!new_frame) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    aim_stream_.Clear();
    lock_policy_.Reset();
    ForceMouseUnlock();
    aim_assist_.End(NowMs());
    aim_assist_.Shutdown();
    was_aim_engaged_ = false;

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
                         const Detection& trig, const BindState& binds, bool enabled,
                         bool aim_engaged, bool aim_assisted, bool aim_deadband,
                         float aim_weight, bool mouse_locked, uint64_t aim_reports) {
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
    stats_.aim_engaged = aim_engaged;
    stats_.aim_assisted = aim_assisted;
    stats_.aim_deadband = aim_deadband;
    stats_.aim_weight = aim_weight;
    stats_.mouse_locked = mouse_locked;
    stats_.aim_reports = aim_reports;
    stats_.aim_generated = aim_assist_.Reports();
    stats_.aim_pending = aim_stream_.Pending();
    stats_.aim_dropped = aim_stream_.Dropped();
    const cb::AbcurvesSession::Diagnostics diag = aim_assist_.Diagnostics();
    stats_.aim_accepted = diag.accepted;
    stats_.aim_rejected = diag.rejected;
    stats_.aim_stale = diag.stale;
    stats_.aim_order = diag.out_of_order;
    stats_.aim_duplicate = diag.duplicates;
    stats_.aim_last_rejection = diag.last_rejection;
    stats_.aim_last_age_us = diag.last_age_us;
    stats_.aim_model_ms = aim_assist_.ModelMs();

    const std::string& aim_status = aim_assist_.Status();
    if (stats_.aim_status != aim_status) stats_.aim_status = aim_status;
    const std::string& aim_version = aim_assist_.Version();
    if (stats_.aim_version != aim_version) stats_.aim_version = aim_version;
    const std::string& profile_status = aim_assist_.ProfileStatus();
    if (stats_.profile_status != profile_status) stats_.profile_status = profile_status;
    stats_.profile_embedded = aim_assist_.ProfileIsEmbedded();

    stats_.aim_trail_count = aim_trail_.Count();
    const cb::AimTrailPoint* trail = aim_trail_.Points();
    for (int i = 0; i < stats_.aim_trail_count; ++i) stats_.aim_trail[i] = trail[i];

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

void Engine::WriteDiagnostics(const cb::Config& cfg, int64_t now_ms, bool frame_seen,
                              const EngineOut& out, const BindState& binds) {
    if (!diag_file_) return;
    if (diag_lines_ > 0 && now_ms - last_diag_ms_ < 1000) return;
    if (diag_lines_ >= 1800) {
        std::fclose(diag_file_);
        diag_file_ = nullptr;
        return;
    }
    last_diag_ms_ = now_ms;

    const cb::AbcurvesSession::Diagnostics diag = aim_assist_.Diagnostics();
    const cb::AimAssist::DiagCounters dc = aim_assist_.TakeDiagCounters();
    const std::uint64_t coalesced_total = aim_stream_.Coalesced();
    // Delta since previous 1s diag line (counter resets on AimStream::Start()).
    const std::uint64_t coalesced_delta =
        (coalesced_total >= diag_last_coalesced_) ? (coalesced_total - diag_last_coalesced_)
                                                  : coalesced_total;
    diag_last_coalesced_ = coalesced_total;
    std::fprintf(
        diag_file_,
        "t=%lld enabled=%d mode=%d source=%d makcu=%d baud=%d frame=%d aim_held=%d found=%d "
        "err=%.2f,%.2f engaged=%d pursuing=%d handover=%d deadband=%d weight=%.2f "
        "gen=%llu sent=%llu cmds=%llu failed=%llu pending=%d dropped=%llu coalesced=%llu "
        "acc=%llu rej=%llu stale=%llu order=%llu dup=%llu obs_pending=%u "
        "last_rej=%u age_us=%lld planner_us=%lld jumps=%d max_dy=%.1f max_dy_clamped=%.1f replan=%d status=\"%.160s\"\n",
        static_cast<long long>(now_ms), cfg.enabled ? 1 : 0, cfg.mode, cfg.source,
        (makcu_ && makcu_->Connected()) ? 1 : 0, makcu_ ? makcu_->Baud() : 0,
        frame_seen ? 1 : 0,
        binds.aim_held ? 1 : 0, out.aim_found ? 1 : 0,
        static_cast<double>(out.aim_error_px_x), static_cast<double>(out.aim_error_px_y),
        aim_assist_.Engaged() ? 1 : 0, aim_assist_.Pursuing() ? 1 : 0,
        aim_assist_.Handover() ? 1 : 0, aim_assist_.DeadbandActive() ? 1 : 0,
        static_cast<double>(aim_assist_.Weight()),
        static_cast<unsigned long long>(aim_assist_.Reports()),
        static_cast<unsigned long long>(aim_stream_.Sent()),
        static_cast<unsigned long long>(aim_stream_.Commands()),
        static_cast<unsigned long long>(aim_stream_.Failed()),
        aim_stream_.Pending(),
        static_cast<unsigned long long>(aim_stream_.Dropped()),
        static_cast<unsigned long long>(coalesced_delta),
        static_cast<unsigned long long>(diag.accepted),
        static_cast<unsigned long long>(diag.rejected),
        static_cast<unsigned long long>(diag.stale),
        static_cast<unsigned long long>(diag.out_of_order),
        static_cast<unsigned long long>(diag.duplicates), diag.pending,
        diag.last_rejection, static_cast<long long>(diag.last_age_us),
        static_cast<long long>(aim_assist_.PlannerTimeUs()),
        dc.jumps, static_cast<double>(dc.max_dy), static_cast<double>(dc.max_dy_clamped), dc.replans,
        aim_assist_.Status().c_str());
    std::fflush(diag_file_);
    ++diag_lines_;
}

void Engine::ResetAimTrail() {
    aim_trail_.Reset();
    // Discard movement from a previous engagement instead of replaying it as
    // one giant segment on the new one, and do not let an old send timestamp
    // acquire the lock before this engagement's first report.
    trail_cursor_.Reset(aim_stream_.Generation(), aim_stream_.SentDx(),
                        aim_stream_.SentDy());
    last_sent_count_ = aim_stream_.Sent();
    last_motion_ms_ = 0;
}

void Engine::UpdateAimTrail(int64_t now_ms) {
    const float pixels_per_count = aim_assist_.LastPixelsPerCount();
    if (pixels_per_count <= 0.0f) {
        // No calibration yet. Keep the cursor pinned so the first calibrated
        // frame cannot replay the whole engagement as one jump.
        trail_cursor_.Reset(aim_stream_.Generation(), aim_stream_.SentDx(),
                            aim_stream_.SentDy());
        aim_trail_.Prune(now_ms);
        return;
    }

    const cb::AimTrailCursor::Delta delta =
        trail_cursor_.Consume(aim_stream_.Generation(), aim_stream_.SentDx(),
                              aim_stream_.SentDy());
    if (delta.dx != 0 || delta.dy != 0) {
        aim_trail_.AddCounts(delta.dx, delta.dy, pixels_per_count, now_ms);
    }
    aim_trail_.Prune(now_ms);
}
