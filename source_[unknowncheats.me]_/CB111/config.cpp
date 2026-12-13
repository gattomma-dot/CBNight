#include "config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <windows.h>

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
    return c;
}

bool ConfigLoad(const char* path, Config& out) {
    std::ifstream file(path);
    if (!file) return false;

    Config c = DefaultConfig();
    std::string line;
    while (std::getline(file, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        const std::string key = Trim(line.substr(0, eq));
        const std::string val = Trim(line.substr(eq + 1));

        if (key == "enabled") c.enabled = ToInt(val) != 0;
        else if (key == "mode") c.mode = ToInt(val);
        else if (key == "tolerance") c.tolerance = ToFloat(val);
        else if (key == "min_pixels") c.min_pixels = ToInt(val);
        else if (key == "trigger_cooldown_ms") c.trigger_cooldown_ms = ToInt(val);
        else if (key == "hold_ms") c.hold_ms = ToInt(val);
        else if (key == "hold_rand_ms") c.hold_rand_ms = ToInt(val);
        else if (key == "click_count") c.click_count = ToInt(val);
        else if (key == "weapon_preset") c.weapon_preset = ToInt(val);
        else if (key == "sens") c.sens = ToFloat(val);
        else if (key == "hfov") c.hfov = ToFloat(val);
        else if (key == "game_width") c.game_width = ToInt(val);
        else if (key == "aim_smoothing") c.aim_smoothing = ToInt(val);
        else if (key == "aim_max_step") c.aim_max_step = ToInt(val);
        else if (key == "aim_segments") c.aim_segments = ToInt(val);
        else if (key == "fov_w") c.fov_w = ToInt(val);
        else if (key == "fov_h") c.fov_h = ToInt(val);
        else if (key == "fov_off_x") c.fov_off_x = ToInt(val);
        else if (key == "fov_off_y") c.fov_off_y = ToInt(val);
        else if (key == "fov_shape") c.fov_shape = ToInt(val);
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

    out = c;
    return true;
}

bool ConfigSave(const char* path, const Config& in) {
    const std::string tmp = std::string(path) + ".tmp";
    std::ofstream file(tmp, std::ios::trunc);
    if (!file) return false;

    file << "# CB 2PC colorbot\n";
    file << "enabled=" << (in.enabled ? 1 : 0) << "\n";
    file << "mode=" << in.mode << "\n";
    file << "tolerance=" << std::fixed << in.tolerance << "\n";
    file << "min_pixels=" << in.min_pixels << "\n";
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
    file << "aim_smoothing=" << in.aim_smoothing << "\n";
    file << "aim_max_step=" << in.aim_max_step << "\n";
    file << "aim_segments=" << in.aim_segments << "\n";
    file << "fov_w=" << in.fov_w << "\n";
    file << "fov_h=" << in.fov_h << "\n";
    file << "fov_off_x=" << in.fov_off_x << "\n";
    file << "fov_off_y=" << in.fov_off_y << "\n";
    file << "fov_shape=" << in.fov_shape << "\n";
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

void ConfigStore::Edit(const std::function<void(Config&)>& fn) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    fn(cfg_);
}

} // namespace cb
