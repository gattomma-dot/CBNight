#include "config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <windows.h>

#include "valorant.hpp"

namespace cb {
namespace {

std::string Trim(std::string s) {
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

float ToFloat(const std::string& s) { return std::strtof(s.c_str(), nullptr); }
int ToInt(const std::string& s) { return static_cast<int>(std::strtol(s.c_str(), nullptr, 10)); }

bool ParseColor(const std::string& v, ColorPreset& out) {
    int enabled = 0;
    float hl = 0, hh = 0, sl = 0, sh = 0, vl = 0, vh = 0;
    if (std::sscanf(v.c_str(), "%d,%f,%f,%f,%f,%f,%f", &enabled, &hl, &hh, &sl, &sh, &vl, &vh) != 7)
        return false;
    out.enabled = enabled != 0;
    out.range = HsvRange{ hl, hh, sl, sh, vl, vh };
    return true;
}

bool ParseBind(const std::string& v, Bind& out) {
    int kind = 0, key = 0, mode = 0;
    if (std::sscanf(v.c_str(), "%d,%d,%d", &kind, &key, &mode) != 3) return false;
    out = Bind{ kind, key, mode };
    return true;
}

} // namespace

Config DefaultConfig() {
    Config c;
    c.colors[0] = ColorPreset{ true, kPresetPurple };
    c.colors[1] = ColorPreset{ true, kPresetYellow };
    c.colors[2] = ColorPreset{ true, kPresetYellow2 };

    // The early defaults were deliberately conservative (35%, 40 ms settle).
    // New installs now start on the Strong profile: 60% assist, a tighter
    // band and a faster settle. The Aim tab still exposes Chill/Legit and the
    // full-blast Blatant profile.
    c.aim_humanize_ms = 25;
    c.aim_assist_pct = 60;
    c.aim_hold_ms = 120;
    c.aim_deadband_px = 1.5f;
    c.aim_hysteresis_px = 4.0f;
    c.aim_max_step = 90;
    // The axis lock is opt-in: on some firmware it can outlive the engine.
    c.aim_lock_mouse = false;
    return c;
}

namespace {

int ClampInt(int value, int low, int high) { return value < low ? low : (value > high ? high : value); }
float ClampFloat(float value, float low, float high) { return value < low ? low : (value > high ? high : value); }

void SanitizeBind(Bind& bind) {
    bind.mode = ClampInt(bind.mode, 0, 1);
    bind.kind = ClampInt(bind.kind, 0, 2);
    if (bind.kind == 0) bind.key = 0;
    else if (bind.kind == 1) bind.key = ClampInt(bind.key, 1, 5);
    else bind.key = ClampInt(bind.key, 1, 255);
}

void SanitizeRange(HsvRange& range) {
    range.h_low = ClampFloat(range.h_low, 0.0f, 360.0f);
    range.h_high = ClampFloat(range.h_high, 0.0f, 360.0f);
    range.s_low = ClampFloat(range.s_low, 0.0f, 100.0f);
    range.s_high = ClampFloat(range.s_high, 0.0f, 100.0f);
    range.v_low = ClampFloat(range.v_low, 0.0f, 100.0f);
    range.v_high = ClampFloat(range.v_high, 0.0f, 100.0f);
    if (range.h_low > range.h_high) { const float t = range.h_low; range.h_low = range.h_high; range.h_high = t; }
    if (range.s_low > range.s_high) { const float t = range.s_low; range.s_low = range.s_high; range.s_high = t; }
    if (range.v_low > range.v_high) { const float t = range.v_low; range.v_low = range.v_high; range.v_high = t; }
}

bool SameBind(const Bind& a, const Bind& b) {
    return a.kind == b.kind && a.key == b.key && a.mode == b.mode;
}

bool SameRange(const HsvRange& a, const HsvRange& b) {
    return a.h_low == b.h_low && a.h_high == b.h_high && a.s_low == b.s_low &&
           a.s_high == b.s_high && a.v_low == b.v_low && a.v_high == b.v_high;
}

bool SameColor(const ColorPreset& a, const ColorPreset& b) {
    return a.enabled == b.enabled && SameRange(a.range, b.range);
}

} // namespace

void SanitizeConfig(Config& c) {
    c.mode = ClampInt(c.mode, 0, 2);
    c.tolerance = ClampFloat(c.tolerance, 0.0f, 50.0f);
    c.min_pixels = ClampInt(c.min_pixels, 1, 200);
    c.detect_gap = ClampInt(c.detect_gap, 0, 12);
    for (ColorPreset& color : c.colors) SanitizeRange(color.range);

    c.trigger_cooldown_ms = ClampInt(c.trigger_cooldown_ms, 1, 2000);
    c.hold_ms = ClampInt(c.hold_ms, 1, 200);
    c.hold_rand_ms = ClampInt(c.hold_rand_ms, 0, 100);
    c.click_count = ClampInt(c.click_count, 1, 10);
    c.weapon_preset = ClampInt(c.weapon_preset, 0, kWeaponCount - 1);

    c.sens = ClampFloat(c.sens, 0.01f, 2.0f);
    c.hfov = ClampFloat(c.hfov, 60.0f, 120.0f);
    c.game_width = ClampInt(c.game_width, 320, 7680);
    c.source_game_width = ClampInt(c.source_game_width, 0, c.game_width);
    c.aim_smoothing = ClampInt(c.aim_smoothing, 0, 100);
    c.aim_max_step = ClampInt(c.aim_max_step, 1, 1000);
    c.aim_segments = ClampInt(c.aim_segments, 0, 32);
    c.aim_humanize_ms = ClampInt(c.aim_humanize_ms, 10, 250);
    c.aim_assist_pct = ClampInt(c.aim_assist_pct, 0, 100);
    c.aim_hold_ms = ClampInt(c.aim_hold_ms, 0, 500);
    if (c.aim_model_ms != 8 && c.aim_model_ms != 16 && c.aim_model_ms != 32)
        c.aim_model_ms = 16;
    c.aim_latency_ms = ClampInt(c.aim_latency_ms, 0, 300);
    c.aim_deadband_px = ClampFloat(c.aim_deadband_px, 0.0f, 100.0f);
    c.aim_hysteresis_px = ClampFloat(c.aim_hysteresis_px, c.aim_deadband_px, 200.0f);

    c.fov_w = ClampInt(c.fov_w, 1, 4096);
    c.fov_h = ClampInt(c.fov_h, 1, 4096);
    c.fov_off_x = ClampInt(c.fov_off_x, -4096, 4096);
    c.fov_off_y = ClampInt(c.fov_off_y, -4096, 4096);
    c.fov_shape = ClampInt(c.fov_shape, 0, 1);
    c.trigger_fov_w = ClampInt(c.trigger_fov_w, 1, 4096);
    c.trigger_fov_h = ClampInt(c.trigger_fov_h, 1, 4096);

    c.port = ClampInt(c.port, 1, 65535);
    c.decode_scale = ClampInt(c.decode_scale, 0, 3);
    if (c.baud != 115200 && c.baud != 4000000) c.baud = 4000000;
    c.source = ClampInt(c.source, 0, 1);

    SanitizeBind(c.aim_bind);
    SanitizeBind(c.trigger_bind);
    SanitizeBind(c.toggle_bind);
}

bool ConfigLoad(const char* path, Config& out) {
    std::ifstream file(path);
    if (!file) return false;

    Config c = DefaultConfig();
    int rev = 0;
    std::string line;
    while (std::getline(file, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        const std::string key = Trim(line.substr(0, eq));
        const std::string val = Trim(line.substr(eq + 1));

        if (key == "config_rev") rev = ToInt(val);
        else if (key == "enabled") c.enabled = ToInt(val) != 0;
        else if (key == "mode") c.mode = ToInt(val);
        else if (key == "tolerance") c.tolerance = ToFloat(val);
        else if (key == "min_pixels") c.min_pixels = ToInt(val);
        else if (key == "detect_gap") c.detect_gap = ToInt(val);
        else if (key == "trigger_cooldown_ms") c.trigger_cooldown_ms = ToInt(val);
        else if (key == "hold_ms") c.hold_ms = ToInt(val);
        else if (key == "hold_rand_ms") c.hold_rand_ms = ToInt(val);
        else if (key == "click_count") c.click_count = ToInt(val);
        else if (key == "weapon_preset") c.weapon_preset = ToInt(val);
        else if (key == "sens") c.sens = ToFloat(val);
        else if (key == "hfov") c.hfov = ToFloat(val);
        else if (key == "game_width") c.game_width = ToInt(val);
        else if (key == "source_game_width") c.source_game_width = ToInt(val);
        else if (key == "aim_smoothing") c.aim_smoothing = ToInt(val);
        else if (key == "aim_max_step") c.aim_max_step = ToInt(val);
        else if (key == "aim_segments") c.aim_segments = ToInt(val);
        else if (key == "aim_humanize_ms") c.aim_humanize_ms = ToInt(val);
        else if (key == "aim_assist_pct") c.aim_assist_pct = ToInt(val);
        else if (key == "aim_hold_ms") c.aim_hold_ms = ToInt(val);
        else if (key == "aim_lock_mouse") c.aim_lock_mouse = ToInt(val) != 0;
        else if (key == "aim_model_ms") c.aim_model_ms = ToInt(val);
        else if (key == "aim_latency_ms") c.aim_latency_ms = ToInt(val);
        else if (key == "aim_deadband_px") c.aim_deadband_px = ToFloat(val);
        else if (key == "aim_hysteresis_px") c.aim_hysteresis_px = ToFloat(val);
        else if (key == "fov_w") c.fov_w = ToInt(val);
        else if (key == "fov_h") c.fov_h = ToInt(val);
        else if (key == "fov_off_x") c.fov_off_x = ToInt(val);
        else if (key == "fov_off_y") c.fov_off_y = ToInt(val);
        else if (key == "fov_shape") c.fov_shape = ToInt(val);
        else if (key == "trigger_fov_w") c.trigger_fov_w = ToInt(val);
        else if (key == "trigger_fov_h") c.trigger_fov_h = ToInt(val);
        else if (key == "bind_ip") c.bind_ip = val;
        else if (key == "port") c.port = ToInt(val);
        else if (key == "decode_scale") c.decode_scale = ToInt(val);
        else if (key == "com_port") c.com_port = val;
        else if (key == "baud") c.baud = ToInt(val);
        else if (key == "source") c.source = ToInt(val);
        else if (key == "aim_bind") ParseBind(val, c.aim_bind);
        else if (key == "trigger_bind") ParseBind(val, c.trigger_bind);
        else if (key == "toggle_bind") ParseBind(val, c.toggle_bind);
        else if (key == "color0") ParseColor(val, c.colors[0]);
        else if (key == "color1") ParseColor(val, c.colors[1]);
        else if (key == "color2") ParseColor(val, c.colors[2]);
        // Unknown keys are ignored on purpose (forward compatibility).
    }

    // Older builds shipped the axis lock on. It froze real mice when the
    // planner stayed in pursuit, so pre-revision files migrate to unlocked;
    // the toggle must be enabled again explicitly after the upgrade.
    if (rev < 2) c.aim_lock_mouse = false;

    SanitizeConfig(c);
    out = c;
    return true;
}

bool ConfigSave(const char* path, const Config& in) {
    const std::string tmp = std::string(path) + ".tmp";
    std::ofstream file(tmp, std::ios::trunc);
    if (!file) return false;

    file << "# CB 2PC colorbot\n";
    file << "config_rev=2\n";
    file << "enabled=" << (in.enabled ? 1 : 0) << "\n";
    file << "mode=" << in.mode << "\n";
    file << "tolerance=" << std::fixed << in.tolerance << "\n";
    file << "min_pixels=" << in.min_pixels << "\n";
    file << "detect_gap=" << in.detect_gap << "\n";
    for (int i = 0; i < 3; ++i) {
        const ColorPreset& p = in.colors[i];
        file << "color" << i << "=" << (p.enabled ? 1 : 0) << ','
             << p.range.h_low << ',' << p.range.h_high << ','
             << p.range.s_low << ',' << p.range.s_high << ','
             << p.range.v_low << ',' << p.range.v_high << "\n";
    }
    file << "trigger_cooldown_ms=" << in.trigger_cooldown_ms << "\n";
    file << "hold_ms=" << in.hold_ms << "\n";
    file << "hold_rand_ms=" << in.hold_rand_ms << "\n";
    file << "click_count=" << in.click_count << "\n";
    file << "weapon_preset=" << in.weapon_preset << "\n";
    file << "sens=" << in.sens << "\n";
    file << "hfov=" << in.hfov << "\n";
    file << "game_width=" << in.game_width << "\n";
    file << "source_game_width=" << in.source_game_width << "\n";
    file << "aim_smoothing=" << in.aim_smoothing << "\n";
    file << "aim_max_step=" << in.aim_max_step << "\n";
    file << "aim_segments=" << in.aim_segments << "\n";
    file << "aim_humanize_ms=" << in.aim_humanize_ms << "\n";
    file << "aim_assist_pct=" << in.aim_assist_pct << "\n";
    file << "aim_hold_ms=" << in.aim_hold_ms << "\n";
    file << "aim_lock_mouse=" << (in.aim_lock_mouse ? 1 : 0) << "\n";
    file << "aim_model_ms=" << in.aim_model_ms << "\n";
    file << "aim_latency_ms=" << in.aim_latency_ms << "\n";
    file << "aim_deadband_px=" << std::fixed << in.aim_deadband_px << "\n";
    file << "aim_hysteresis_px=" << std::fixed << in.aim_hysteresis_px << "\n";
    file << "fov_w=" << in.fov_w << "\n";
    file << "fov_h=" << in.fov_h << "\n";
    file << "fov_off_x=" << in.fov_off_x << "\n";
    file << "fov_off_y=" << in.fov_off_y << "\n";
    file << "fov_shape=" << in.fov_shape << "\n";
    file << "trigger_fov_w=" << in.trigger_fov_w << "\n";
    file << "trigger_fov_h=" << in.trigger_fov_h << "\n";
    file << "bind_ip=" << in.bind_ip << "\n";
    file << "port=" << in.port << "\n";
    file << "decode_scale=" << in.decode_scale << "\n";
    file << "com_port=" << in.com_port << "\n";
    file << "baud=" << in.baud << "\n";
    file << "source=" << in.source << "\n";
    file << "aim_bind=" << in.aim_bind.kind << ',' << in.aim_bind.key << ',' << in.aim_bind.mode << "\n";
    file << "trigger_bind=" << in.trigger_bind.kind << ',' << in.trigger_bind.key << ',' << in.trigger_bind.mode << "\n";
    file << "toggle_bind=" << in.toggle_bind.kind << ',' << in.toggle_bind.key << ',' << in.toggle_bind.mode << "\n";
    file.flush();
    if (!file) return false;
    file.close();

    const std::wstring wtmp(tmp.begin(), tmp.end());
    const std::wstring wdst(path, path + std::strlen(path));
    return MoveFileExW(wtmp.c_str(), wdst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

ConfigStore::ConfigStore(const Config& initial) : cfg_(initial) {}

Config ConfigStore::Snapshot() const {
    std::shared_lock<std::shared_mutex> lock(mu_);
    return cfg_;
}

void ConfigStore::Update(const Config& next) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    cfg_ = next;
}

void ConfigStore::UpdateDelta(const Config& base, const Config& next) {
    std::unique_lock<std::shared_mutex> lock(mu_);

#define CB_TAKE(field) if (!(next.field == base.field)) cfg_.field = next.field
    CB_TAKE(enabled);
    CB_TAKE(mode);
    CB_TAKE(tolerance);
    CB_TAKE(min_pixels);
    CB_TAKE(detect_gap);
    CB_TAKE(trigger_cooldown_ms);
    CB_TAKE(hold_ms);
    CB_TAKE(hold_rand_ms);
    CB_TAKE(click_count);
    CB_TAKE(weapon_preset);
    CB_TAKE(sens);
    CB_TAKE(hfov);
    CB_TAKE(game_width);
    CB_TAKE(source_game_width);
    CB_TAKE(aim_smoothing);
    CB_TAKE(aim_max_step);
    CB_TAKE(aim_segments);
    CB_TAKE(aim_humanize_ms);
    CB_TAKE(aim_assist_pct);
    CB_TAKE(aim_hold_ms);
    CB_TAKE(aim_lock_mouse);
    CB_TAKE(aim_model_ms);
    CB_TAKE(aim_latency_ms);
    CB_TAKE(aim_deadband_px);
    CB_TAKE(aim_hysteresis_px);
    CB_TAKE(fov_w);
    CB_TAKE(fov_h);
    CB_TAKE(fov_off_x);
    CB_TAKE(fov_off_y);
    CB_TAKE(fov_shape);
    CB_TAKE(trigger_fov_w);
    CB_TAKE(trigger_fov_h);
    CB_TAKE(bind_ip);
    CB_TAKE(port);
    CB_TAKE(decode_scale);
    CB_TAKE(com_port);
    CB_TAKE(baud);
    CB_TAKE(source);
#undef CB_TAKE

    for (int i = 0; i < 3; ++i)
        if (!SameColor(next.colors[i], base.colors[i])) cfg_.colors[i] = next.colors[i];
    if (!SameBind(next.aim_bind, base.aim_bind)) cfg_.aim_bind = next.aim_bind;
    if (!SameBind(next.trigger_bind, base.trigger_bind)) cfg_.trigger_bind = next.trigger_bind;
    if (!SameBind(next.toggle_bind, base.toggle_bind)) cfg_.toggle_bind = next.toggle_bind;
}

void ConfigStore::Edit(const std::function<void(Config&)>& fn) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    fn(cfg_);
}

} // namespace cb
