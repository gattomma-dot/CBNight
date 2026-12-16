#include "engine.hpp"

#include <algorithm>
#include <cmath>

#include "valorant.hpp"

namespace {

// The detected component is the enemy highlight silhouette. Its centroid sits
// at chest/waist height, and the lower-body outline can break away from the
// torso component (the detector bridges only a few pixels), which moves that
// centroid up and down between frames. The top of the component is the head in
// both cases. Head height is roughly 16% of a standing silhouette; anchoring
// there aims at the head and is immune to the leg fragment detaching.
constexpr float kAimHeadFraction = 0.16f;

float AimAnchorY(const Detection& det) {
    if (det.bottom_y <= det.top_y) return det.cy;
    const float top = static_cast<float>(det.top_y);
    const float bottom = static_cast<float>(det.bottom_y);
    return std::clamp(top + (bottom - top) * kAimHeadFraction, top, bottom);
}

} // namespace

int AimDetectGap(int configured_gap) {
    return (std::max)(configured_gap, 4);
}

std::int64_t AimCaptureMs(std::int64_t now_ms, int latency_ms, std::int64_t frame_ts_ms) {
    const std::int64_t estimated = now_ms - (latency_ms > 0 ? latency_ms : 0);
    std::int64_t capture = estimated;
    // A frame timestamp older than the estimate means the frame really sat in
    // a queue; keep the older time instead of pretending it is fresh.
    if (frame_ts_ms > 0 && frame_ts_ms < capture) capture = frame_ts_ms;
    if (capture > now_ms) capture = now_ms;
    return capture;
}

EngineOut Decide(const cb::Config& cfg, const Detection& aim_det, const Detection& trigger_det,
                 const BindState& binds, int frame_w, int frame_h, EngineState& st, int delta_ms,
                 bool compute_move) {
    EngineOut out;

    // Cooldown ticks down even while no target is visible.
    if (st.cooldown_left_ms > 0) {
        st.cooldown_left_ms -= delta_ms;
        if (st.cooldown_left_ms < 0) st.cooldown_left_ms = 0;
    }

    if (!cfg.enabled) return out;

    // Trigger: mode 1 is aim-only. Uses its own small detection at the
    // crosshair, so a target anywhere in the wide aim FOV cannot fire the bot.
    // The cooldown gets the same bounded jitter as the hold so the cadence is
    // not perfectly periodic.
    if (cfg.mode != 1 && binds.trigger_held && trigger_det.found &&
        st.cooldown_left_ms <= 0) {
        out.fire = true;
        int cooldown = cfg.trigger_cooldown_ms;
        if (cfg.hold_rand_ms > 0) {
            st.rng = st.rng * 1664525u + 1013904223u;
            const int span = cfg.hold_rand_ms;
            cooldown += static_cast<int>(st.rng % static_cast<uint32_t>(span + 1)) - span / 2;
            if (cooldown < 1) cooldown = 1;
        }
        st.cooldown_left_ms = cooldown;
    }

    // Aim: mode 0 is trigger-only.
    if (cfg.mode != 0 && binds.aim_held && aim_det.found && frame_w > 0 && frame_h > 0) {
        // If OBS already sends a crop, the video covers only part of the game
        // width. Scaling the crop's angular span (instead of pretending it is
        // the whole screen) keeps counts per video pixel correct.
        float video_hfov = cfg.hfov;
        if (cfg.source_game_width > 0 && cfg.game_width > 0)
            video_hfov *= static_cast<float>(cfg.source_game_width) /
                          static_cast<float>(cfg.game_width);
        const float center_dx = aim_det.cx - static_cast<float>(frame_w) * 0.5f;
        const float center_dy = AimAnchorY(aim_det) - static_cast<float>(frame_h) * 0.5f;

        out.aim_found = true;
        out.aim_error_x = cb::CountsForPixels(center_dx, cfg.sens, video_hfov, frame_w);
        out.aim_error_y = cb::CountsForPixels(center_dy, cfg.sens, video_hfov, frame_w);
        out.aim_error_px_x = center_dx;
        out.aim_error_px_y = center_dy;
        out.aim_game_width = cfg.game_width;
        out.aim_cover_width_game_px =
            cfg.source_game_width > 0 ? cfg.source_game_width : cfg.game_width;
        out.aim_game_hfov_deg = cfg.hfov;
        out.aim_video_hfov_deg = video_hfov;

        // The smooth per-frame path is kept for tests and as a fallback. The
        // engine hands the raw error above to the 1 kHz humanizer instead.
        if (!compute_move) return out;

        const float smoothing = 1.0f + static_cast<float>((std::max)(0, cfg.aim_smoothing)) / 100.0f;
        const float dx_px = center_dx / smoothing;
        const float dy_px = center_dy / smoothing;

        const float raw_dx = cb::CountsForPixels(dx_px, cfg.sens, video_hfov, frame_w);
        const float raw_dy = cb::CountsForPixels(dy_px, cfg.sens, video_hfov, frame_w);

        // Accumulate fractional counts so slow aim is not rounded to zero.
        const float acc_x = raw_dx + st.residual_x;
        const float acc_y = raw_dy + st.residual_y;
        int dx = static_cast<int>(std::lround(acc_x));
        int dy = static_cast<int>(std::lround(acc_y));
        st.residual_x = acc_x - static_cast<float>(dx);
        st.residual_y = acc_y - static_cast<float>(dy);

        // Clamp after conversion: aim_max_step is in mouse counts. This is the
        // legacy non-ABCurves fallback; production aim (compute_move=false)
        // executes ABCurves reports 1:1 and never reaches this path.
        if (cfg.aim_max_step > 0) {
            const int limit = cfg.aim_max_step;
            if (dx > limit) { dx = limit; st.residual_x = 0.0f; }
            else if (dx < -limit) { dx = -limit; st.residual_x = 0.0f; }
            if (dy > limit) { dy = limit; st.residual_y = 0.0f; }
            else if (dy < -limit) { dy = -limit; st.residual_y = 0.0f; }
        }

        out.move_dx = dx;
        out.move_dy = dy;
        out.has_move = (dx != 0 || dy != 0);
    }

    return out;
}
