#include "../assist_presets.hpp"
#include "../config.hpp"
#include "test_util.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>

static const char* kPath = "test_cb.ini";

void RunConfigTests() {
    cb::Config d = cb::DefaultConfig();
    CHECK(d.bind_ip == "0.0.0.0" && d.port == 1234 && d.baud == 4000000);
    CHECK(d.decode_scale == 2);                     // documented 1/2 decode
    CHECK(d.source_game_width == 0);                // full game width by default
    CHECK(d.trigger_fov_w == 32 && d.trigger_fov_h == 32);
    CHECK(d.detect_gap == 2);                       // bridge small JPEG outline gaps
    CHECK(d.aim_humanize_ms == 25);                 // Strong preset settle
    CHECK(d.aim_assist_pct == 60);                  // Strong preset assistance
    CHECK(d.aim_hold_ms == 120);                    // survive a short target loss
    CHECK(!d.aim_lock_mouse);                       // opt-in: never freeze the mouse by default
    CHECK(d.aim_model_ms == 16);                    // default embedded ABCurves model
    CHECK(d.aim_latency_ms == 100);                 // dual-PC pipeline estimate
    CHECK(d.aim_max_step == 90);
    CHECK(d.aim_deadband_px > 1.4f && d.aim_deadband_px < 1.6f);
    CHECK(d.aim_hysteresis_px > 3.9f && d.aim_hysteresis_px < 4.1f);
    CHECK(cb::AssistPresetMatches(d, cb::kAssistPresets[2]));   // Strong is the new default
    CHECK(cb::kAssistPresetCount == 4);
    for (int i = 0; i < cb::kAssistPresetCount; ++i) {
        const cb::AssistPreset& p = cb::kAssistPresets[i];
        CHECK(p.model_ms == 8 || p.model_ms == 16 || p.model_ms == 32);
        CHECK(p.assist_pct >= 0 && p.assist_pct <= 100);
        CHECK(p.humanize_ms >= 10 && p.humanize_ms <= 250);
        CHECK(p.deadband_px <= p.hysteresis_px);
        CHECK(!p.lock_mouse);   // axis lock stays opt-in on every preset
    }
    for (int i = 0; i < cb::kAssistPresetCount; ++i) {
        cb::Config preset_cfg = cb::DefaultConfig();
        cb::ApplyAssistPreset(preset_cfg, cb::kAssistPresets[i]);
        CHECK(cb::AssistPresetMatches(preset_cfg, cb::kAssistPresets[i]));
        cb::SanitizeConfig(preset_cfg);
        CHECK(cb::AssistPresetMatches(preset_cfg, cb::kAssistPresets[i]));
    }
    CHECK(d.colors[0].enabled && d.colors[1].enabled && d.colors[2].enabled);
    CHECK(d.aim_bind.kind == 1 && d.aim_bind.key == 2);
    CHECK(d.toggle_bind.mode == 1);

    std::remove(kPath);
    cb::Config untouched = cb::DefaultConfig();
    CHECK(!cb::ConfigLoad(kPath, untouched));        // missing file
    CHECK(untouched.port == 1234);

    cb::Config in = cb::DefaultConfig();
    in.port = 4321; in.bind_ip = "192.168.1.50"; in.sens = 0.317f;
    in.colors[1].enabled = false; in.tolerance = 21.5f;
    in.com_port = "COM7"; in.aim_bind = cb::Bind{2, 'Q', 1};
    in.source_game_width = 128;
    in.trigger_fov_w = 24; in.trigger_fov_h = 40;
    in.detect_gap = 5;
    in.aim_humanize_ms = 120;
    in.aim_assist_pct = 22;
    in.aim_hold_ms = 150;
    in.aim_lock_mouse = false;
    in.aim_model_ms = 32;
    in.aim_latency_ms = 85;
    in.aim_deadband_px = 2.5f;
    in.aim_hysteresis_px = 7.5f;
    CHECK(cb::ConfigSave(kPath, in));

    cb::Config out;
    CHECK(cb::ConfigLoad(kPath, out));
    CHECK(out.port == 4321 && out.bind_ip == "192.168.1.50");
    CHECK(out.sens > 0.316f && out.sens < 0.318f);
    CHECK(out.tolerance > 21.4f && out.tolerance < 21.6f);
    CHECK(!out.colors[1].enabled && out.colors[0].enabled);
    CHECK(out.com_port == "COM7" && out.aim_bind.kind == 2 && out.aim_bind.key == 'Q');
    CHECK(out.source_game_width == 128);
    CHECK(out.trigger_fov_w == 24 && out.trigger_fov_h == 40);
    CHECK(out.detect_gap == 5);
    CHECK(out.aim_humanize_ms == 120);
    CHECK(out.aim_assist_pct == 22);
    CHECK(out.aim_hold_ms == 150);
    CHECK(!out.aim_lock_mouse);
    CHECK(out.aim_model_ms == 32);
    CHECK(out.aim_latency_ms == 85);
    CHECK(out.aim_deadband_px > 2.4f && out.aim_deadband_px < 2.6f);
    CHECK(out.aim_hysteresis_px > 7.4f && out.aim_hysteresis_px < 7.6f);
    std::remove(kPath);

    {   // The old default lock froze real mice: pre-rev files migrate to off.
        std::ofstream old_cfg("test_lock_migrate.ini");
        old_cfg << "aim_lock_mouse=1\n";
        old_cfg.close();
        cb::Config old;
        CHECK(cb::ConfigLoad("test_lock_migrate.ini", old));
        CHECK(!old.aim_lock_mouse);
        std::remove("test_lock_migrate.ini");

        cb::Config optin = cb::DefaultConfig();
        optin.aim_lock_mouse = true;
        CHECK(cb::ConfigSave("test_lock_migrate.ini", optin));
        cb::Config loaded;
        CHECK(cb::ConfigLoad("test_lock_migrate.ini", loaded));
        CHECK(loaded.aim_lock_mouse);   // an explicit post-upgrade opt-in survives
        std::remove("test_lock_migrate.ini");
    }

    cb::ConfigStore store(cb::DefaultConfig());
    CHECK(store.Snapshot().port == 1234);
    store.Edit([](cb::Config& c) { c.port = 5555; });
    CHECK(store.Snapshot().port == 5555);
    cb::Config next = store.Snapshot(); next.port = 6666;
    store.Update(next);
    CHECK(store.Snapshot().port == 6666);

    {   // The UI commits a stale snapshot; the engine's toggle must survive.
        cb::ConfigStore s(cb::DefaultConfig());
        const cb::Config base = s.Snapshot();
        s.Edit([](cb::Config& c) { c.enabled = true; });
        cb::Config edited = base;                 // still enabled == false
        edited.port = 4321;
        s.UpdateDelta(base, edited);
        const cb::Config after = s.Snapshot();
        CHECK(after.enabled);                     // concurrent edit preserved
        CHECK(after.port == 4321);                // UI edit applied
    }

    {   // Corrupt/hand-edited values are clamped, not accepted as-is.
        std::ofstream bad_file("test_bad.ini");
        bad_file << "mode=9\ndecode_scale=99\nport=70000\nsens=-1\nfov_w=-5\nmin_pixels=0\n"
                    "detect_gap=99\n"
                    "aim_humanize_ms=999\naim_assist_pct=-5\naim_hold_ms=9999\naim_lock_mouse=2\n"
                    "aim_model_ms=17\naim_latency_ms=900\naim_deadband_px=80\naim_hysteresis_px=1\n"
                    "source=7\nbaud=123\nsource_game_width=99999\ntrigger_fov_w=0\ntrigger_fov_h=-9\n"
                    "color0=1,350,10,120,-5,0,200\n";
        bad_file.close();
        cb::Config bad;
        CHECK(cb::ConfigLoad("test_bad.ini", bad));
        CHECK(bad.mode == 2 && bad.decode_scale == 3 && bad.port == 65535);
        CHECK(bad.sens >= 0.01f && bad.fov_w >= 1 && bad.min_pixels >= 1);
        CHECK(bad.source <= 1 && (bad.baud == 115200 || bad.baud == 4000000));
        CHECK(bad.source_game_width == bad.game_width);   // crop cannot exceed the game
        CHECK(bad.trigger_fov_w >= 1 && bad.trigger_fov_h >= 1);
        CHECK(bad.detect_gap >= 0 && bad.detect_gap <= 12);
        CHECK(bad.aim_humanize_ms == 250 && bad.aim_assist_pct == 0);
        CHECK(bad.aim_hold_ms == 500 && !bad.aim_lock_mouse);   // pre-rev migration
        CHECK(bad.aim_model_ms == 16 && bad.aim_latency_ms == 300);
        CHECK(bad.aim_deadband_px == 80.0f && bad.aim_hysteresis_px == 80.0f);
        CHECK(bad.colors[0].range.h_low <= bad.colors[0].range.h_high);
        CHECK(bad.colors[0].range.s_high <= 100.0f && bad.colors[0].range.v_high <= 100.0f);
        std::remove("test_bad.ini");
    }
}
