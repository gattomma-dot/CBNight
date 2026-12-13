# Colorbot 2PC (Valorant) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Convert the single-PC `CB111` triggerbot into a dual-PC Valorant colorbot that decodes an MJPEG UDP stream, detects the enemy highlight color, and injects aim/trigger input through a MAKCU board.

**Architecture:** A UDP receiver reassembles concatenated JPEG datagrams into whole frames (dropping stale ones); a decoder thread turns the newest JPEG into a BGRA frame with WIC; an engine thread runs HSV detection inside a FOV box and emits MAKCU ASCII commands, gated by physical bind state read back from the MAKCU itself.

**Tech Stack:** C++20, MSVC v143 x64, Win32, DirectX 11, vendored ImGui, WIC (`windowscodecs`), Winsock (`ws2_32`), SetupAPI, Win32 serial (`CreateFile` on `\\.\COMx`).

**Spec:** `docs/superpowers/specs/2026-12-13-colorbot-2pc-valorant-design.md`

## Global Constraints

- Project root: `E:\Colorbot\source_[unknowncheats.me]_\CB111` (repository root is `E:\Colorbot`). Every path contains `[`/`]`: quote it in `cmd`, use `-LiteralPath` in PowerShell.
- Toolset **v143** everywhere (`PlatformToolset` currently says `v145`, which is not installed).
- Additional link libraries, exactly: `d3d11.lib;dxgi.lib;d3dcompiler.lib;ws2_32.lib;windowscodecs.lib;ole32.lib;setupapi.lib`.
- No third-party code beyond the vendored `imgui/` already in the repo.
- Build command (Release):
  `& "D:\Visual Studio Prodotto\MSBuild\Current\Bin\MSBuild.exe" "CB.vcxproj" /p:Configuration=Release /p:Platform=x64 /m /v:m /nologo`
- Test command: `cmd /c tests\run.bat` from the project root; it must print `ALL TESTS PASSED` and exit 0.
- Defaults that must appear in code: `bind_ip = "0.0.0.0"`, `port = 1234`, `baud = 4000000`, decode scale `1/2`, FOV `160x160`, three color presets enabled (Purple, Yellow, Yellow 2).
- Workers never sleep more than 1 ms in a hot loop and never block on the socket or serial port while holding a lock.
- Every UI string in English. Files use CRLF on disk (git `core.autocrlf` default is fine).

## Review Focus

1. **Frame freshness under burst.** If the network delivers 3 frames while decode takes 20 ms, the engine must see the newest one, not a backlog: old frames are dropped and counted, never queued past depth 1.
2. **Truncated/corrupt JPEG.** A lost datagram mid-frame yields a buffer without `FFD9`: it must be discarded on the next `FFD8` and never handed to WIC or the detector; no crash, no assert.
3. **MAKCU missing / wrong baud / wrong COM.** The app must still start, show `Disconnected`, keep receiving video, and inject nothing; connect failures must not leak the serial handle or leave `km.left(1)` latched.
4. **Video resolution ≠ game resolution (or stretched 4:3).** Aim deltas are video pixels and must be scaled by `game_width / video_width` before the sens conversion, otherwise the aim overshoots by the scale factor.
5. **Physical button stream variants.** Firmware emits either a bare mask byte or `km.<mask>\r\n`; a bind must work on both, and must ignore echo text such as `km.buttons(1,10)`.

---

### Task 1: Toolset, link libraries, and repository hygiene

**Files:**
- Modify: `CB.vcxproj` (both `ItemDefinitionGroup` blocks, `ItemGroup` compile/include lists as tasks land)
- Create: `tests/run.bat`, `tests/test_main.cpp`
- Modify: `.gitignore` (already created at repo root)

**Interfaces:**
- Consumes: nothing.
- Produces: a working `tests/run.bat` that compiles every `tests\*.cpp` plus a configurable list of product `.cpp` files into `tests\test_all.exe` and runs it. Later tasks add themselves to the source list by editing one line of `run.bat`.

- [ ] **Step 1: Switch the toolset and add libraries**

In `CB.vcxproj`, replace both occurrences of `<PlatformToolset>v145</PlatformToolset>` with `v143`, and both `AdditionalDependencies` values with:
`d3d11.lib;dxgi.lib;d3dcompiler.lib;ws2_32.lib;windowscodecs.lib;ole32.lib;setupapi.lib;%(AdditionalDependencies)`

- [ ] **Step 2: Write the test harness**

`tests/test_util.hpp` (shared by every test file):

```cpp
#pragma once
#include <cstdio>

extern int g_failures;
extern int g_checks;
void CheckImpl(bool ok, const char* expr, const char* file, int line);
#define CHECK(expr) CheckImpl((expr), #expr, __FILE__, __LINE__)
```

`tests/test_main.cpp`:

```cpp
#include "test_util.hpp"

int g_failures = 0;
int g_checks = 0;

void CheckImpl(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s:%d  %s\n", file, line, expr);
    }
}

void RunHsvTests();
void RunReassemblerTests();
void RunConfigTests();
void RunValorantTests();
void RunDetectorTests();
void RunMakcuProtoTests();
void RunEngineTests();

int main() {
    RunHsvTests();
    RunReassemblerTests();
    RunConfigTests();
    RunValorantTests();
    RunDetectorTests();
    RunMakcuProtoTests();
    RunEngineTests();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { std::printf("TESTS FAILED\n"); return 1; }
    std::printf("ALL TESTS PASSED\n");
    return 0;
}
```

Each `Run*Tests` function gets its own file (`tests/test_hsv.cpp`, …). Until a task exists, its `Run*Tests` is an empty stub declared in that task's file; keep stubs only while their task is outstanding.

- [ ] **Step 3: Write `tests/run.bat`**

```bat
@echo off
setlocal
call "D:\Visual Studio Prodotto\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /W3 /I".." /Fe:test_all.exe ^
   test_main.cpp test_hsv.cpp test_reassembler.cpp test_config.cpp ^
   test_valorant.cpp test_detector.cpp test_makcu_proto.cpp test_engine.cpp ^
   ..\config.cpp ..\detector.cpp ..\engine_core.cpp ^
   /link /SUBSYSTEM:CONSOLE >build.log
if errorlevel 1 (type build.log & exit /b 1)
test_all.exe
exit /b %errorlevel%
```

- [ ] **Step 4: Create empty test files**

For each name in the list above, create the file with its `Run*Tests()` definition containing nothing but `}` (or a stub that will be filled by its task) plus the includes it needs. `test_main.cpp` compiles and links; all tests trivially pass.

- [ ] **Step 5: Verify build and tests**

Run: `cmd /c tests\run.bat`
Expected: `0 checks, 0 failures` then `ALL TESTS PASSED`.
Run the Release build command from Global Constraints.
Expected: `CB.vcxproj -> ...\x64\Release\CB.exe`.

- [ ] **Step 6: Commit**

```bash
git add .gitignore CB.vcxproj tests
git commit -m "build: use v143 toolset, add libraries and test harness"
```

---

### Task 2: HSV core (`hsv.hpp`)

**Files:**
- Create: `CB111/hsv.hpp` (header-only, namespace `cb`)
- Create: `tests/test_hsv.cpp`

**Interfaces:**
- Consumes: nothing.
- Produces:
  - `struct Hsv { float h, s, v; };` (h 0–360, s/v 0–100)
  - `Hsv RgbToHsv(int r, int g, int b);`
  - `struct HsvRange { float h_low, h_high, s_low, s_high, v_low, v_high; };`
  - `bool HsvMatches(const Hsv& c, const HsvRange& range);`
  - `HsvRange RangeAround(const Hsv& c, float hue_half_width, float sv_tolerance);` — clamps to [0,360]/[0,100]; no hue wraparound (documented limitation).
  - `bool HsvMatchesAny(const Hsv& c, const HsvRange* ranges, int count);`
  - `constexpr HsvRange kPresetPurple, kPresetYellow, kPresetYellow2;` = `{275,320,35,100,85,100}`, `{48,62,55,100,80,100}`, `{40,52,60,100,90,100}`.

- [ ] **Step 1: Write the failing tests**

`tests/test_hsv.cpp`:

```cpp
#include "../hsv.hpp"
#include <cstdio>
#include "test_util.hpp"

static bool Near(float a, float b, float eps = 0.5f) { return (a > b - eps) && (a < b + eps); }

void RunHsvTests() {
    auto red = cb::RgbToHsv(255, 0, 0);
    CHECK(Near(red.h, 0.0f) && Near(red.s, 100.0f) && Near(red.v, 100.0f));

    auto grey = cb::RgbToHsv(128, 128, 128);
    CHECK(Near(grey.s, 0.0f) && Near(grey.h, 0.0f));

    auto purple = cb::RgbToHsv(160, 90, 255);   // H ~ 267
    CHECK(Near(purple.h, 267.0f, 1.5f));

    auto yellow = cb::RgbToHsv(255, 230, 0);    // H ~ 54
    CHECK(Near(yellow.h, 54.0f, 1.5f));

    CHECK(cb::HsvMatches(purple, cb::kPresetPurple));
    CHECK(!cb::HsvMatches(yellow, cb::kPresetPurple));
    CHECK(cb::HsvMatches(yellow, cb::kPresetYellow));

    auto around = cb::RangeAround(cb::RgbToHsv(255, 0, 0), 10.0f, 20.0f);
    CHECK(around.h_low == 0.0f && around.h_high == 10.0f);
    CHECK(around.s_low == 80.0f && around.v_low == 80.0f);

    cb::HsvRange set[2] = { cb::kPresetPurple, cb::kPresetYellow };
    CHECK(cb::HsvMatchesAny(yellow, set, 2));
    CHECK(!cb::HsvMatchesAny(cb::RgbToHsv(0, 200, 0), set, 2));
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat`
Expected: compile error `Cannot open include file: '../hsv.hpp'`.

- [ ] **Step 3: Implement `hsv.hpp`**

Port the math from `colorbot.cpp` (`RGBtoHSV`, `MatchesHSV`) into free functions, add the clamp in `RangeAround` (`h_low = max(0, h - half)`, `h_high = min(360, h + half)`, same for S/V with `tolerance`), and define the three presets.

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat`
Expected: `ALL TESTS PASSED`.

- [ ] **Step 5: Commit**

```bash
git add CB111/hsv.hpp tests/test_hsv.cpp
git commit -m "feat: add HSV core with Valorant color presets"
```

---

### Task 3: MJPEG reassembler (`mjpeg_reassembler.hpp`)

**Files:**
- Create: `CB111/mjpeg_reassembler.hpp`
- Create: `tests/test_reassembler.cpp`

**Interfaces:**
- Consumes: nothing.
- Produces: `cb::JpegReassembler` with
  - `void Feed(const uint8_t* data, size_t len);`
  - `bool Pop(std::vector<uint8_t>& out);` — returns the oldest complete JPEG, removes it.
  - `size_t DroppedFrames() const;` and `void ResetStats();`
  - `static constexpr size_t kMaxFrameBytes = 8u * 1024u * 1024u;`, queue depth 2 (drop oldest when a third completes).

- [ ] **Step 1: Write the failing tests**

`tests/test_reassembler.cpp`:

```cpp
#include "../mjpeg_reassembler.hpp"
#include <vector>
#include "test_util.hpp"

static std::vector<uint8_t> Jpeg(uint8_t a, uint8_t b, size_t pad) {
    std::vector<uint8_t> v{0xFF,0xD8, a, b};
    v.insert(v.end(), pad, 0x11);
    v.push_back(0xFF); v.push_back(0xD9);
    return v;
}

void RunReassemblerTests() {
    {   // one complete frame in one datagram
        cb::JpegReassembler r; auto f = Jpeg(1, 2, 10);
        r.Feed(f.data(), f.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
        CHECK(!r.Pop(out));
    }
    {   // split across datagrams, junk before SOI
        cb::JpegReassembler r; auto f = Jpeg(3, 4, 50);
        uint8_t junk[3] = {0x00, 0x12, 0x34};
        r.Feed(junk, 3);
        r.Feed(f.data(), 20);
        r.Feed(f.data() + 20, f.size() - 20);
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
    }
    {   // two frames in one datagram
        cb::JpegReassembler r; auto a = Jpeg(5, 6, 4); auto b = Jpeg(7, 8, 4);
        std::vector<uint8_t> both = a; both.insert(both.end(), b.begin(), b.end());
        r.Feed(both.data(), both.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == a);
        CHECK(r.Pop(out) && out == b);
    }
    {   // truncated frame then a good one: 1 dropped, frame recovered
        cb::JpegReassembler r; auto f = Jpeg(9, 10, 60);
        r.Feed(f.data(), 10);                 // no EOI yet
        r.Feed(f.data(), f.size());           // new SOI -> drop partial, then complete
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == f);
        CHECK(r.DroppedFrames() == 1);
    }
    {   // oversized frame is dropped, never queued
        cb::JpegReassembler r;
        std::vector<uint8_t> big{0xFF,0xD8};
        big.resize(cb::JpegReassembler::kMaxFrameBytes + 16, 0x22);
        r.Feed(big.data(), big.size());
        std::vector<uint8_t> out;
        CHECK(!r.Pop(out));
        CHECK(r.DroppedFrames() >= 1);
    }
    {   // depth 2: third frame completes -> oldest dropped
        cb::JpegReassembler r;
        auto a = Jpeg(1,1,2), b = Jpeg(2,2,2), c = Jpeg(3,3,2);
        r.Feed(a.data(), a.size()); r.Feed(b.data(), b.size()); r.Feed(c.data(), c.size());
        std::vector<uint8_t> out;
        CHECK(r.Pop(out) && out == b);
        CHECK(r.Pop(out) && out == c);
    }
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — expected: missing include `../mjpeg_reassembler.hpp`.

- [ ] **Step 3: Implement**

State machine over a `std::deque<std::vector<uint8_t>> completed_` plus `std::vector<uint8_t> partial_`:
scan for `FF D8` to start (`partial_.clear()`; if it was non-empty, `++dropped_`), copy bytes, detect `FF D9` to finish (push, trim to depth 2 counting drops), reset on `partial_.size() > kMaxFrameBytes` (drop + count). `Feed` must tolerate bytes arriving in any chunking and must not allocate per byte beyond the partial buffer.

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Commit**

```bash
git add CB111/mjpeg_reassembler.hpp tests/test_reassembler.cpp
git commit -m "feat: add JPEG datagram reassembler with loss resync"
```

---

### Task 4: Configuration (`config.hpp/.cpp`)

**Files:**
- Create: `CB111/config.hpp`, `CB111/config.cpp`
- Create: `tests/test_config.cpp`

**Interfaces:**
- Consumes: `hsv.hpp` (`HsvRange`, presets).
- Produces:

```cpp
namespace cb {

struct Bind { int kind = 0; int key = 0; int mode = 0; }; // kind 0 none,1 mouse(1..5),2 keyboard(VK); mode 0 hold,1 toggle
struct ColorPreset { bool enabled = false; HsvRange range = {}; };
struct Config {
    bool enabled = false; int mode = 2;          // 0 trigger, 1 aim, 2 both
    float tolerance = 12.0f;
    ColorPreset colors[3];
    int trigger_cooldown_ms = 103, hold_ms = 20, hold_rand_ms = 8, click_count = 1;
    int weapon_preset = 0;                        // index into cb::kWeapons
    float sens = 0.40f, hfov = 103.0f; int game_width = 1920;
    int aim_smoothing = 35, aim_max_step = 60, aim_segments = 0;
    int fov_w = 160, fov_h = 160, fov_off_x = 0, fov_off_y = 0, fov_shape = 0; // 0 square, 1 circle
    int min_pixels = 3;
    std::string bind_ip = "0.0.0.0"; int port = 1234; int decode_scale = 1;    // 0..3 -> 1/8,1/4,1/2,1
    std::string com_port = "AUTO"; int baud = 4000000;
    int source = 1;                               // 0 screen, 1 udp
    Bind aim_bind{1, 2, 0}, trigger_bind{1, 1, 0}, toggle_bind{1, 5, 1};
};
Config DefaultConfig();
bool ConfigLoad(const char* path, Config& out);   // false if file missing/unreadable; out untouched
bool ConfigSave(const char* path, const Config& in); // atomic replace via .tmp

// Thread-safe holder shared by the UI (writer) and the workers (readers).
class ConfigStore {
public:
    explicit ConfigStore(const Config& initial);
    Config Snapshot() const;                 // shared lock, returns a copy
    void Update(const Config& next);         // unique lock
    void Edit(const std::function<void(Config&)>& fn); // unique lock, then write
private:
    mutable std::shared_mutex mu_;
    Config cfg_;
};

} // namespace cb
```

- [ ] **Step 1: Write the failing tests**

`tests/test_config.cpp`:

```cpp
#include "../config.hpp"
#include <cstdio>
#include <cstring>
#include "test_util.hpp"
static const char* kPath = "test_cb.ini";

void RunConfigTests() {
    cb::Config d = cb::DefaultConfig();
    CHECK(d.bind_ip == "0.0.0.0" && d.port == 1234 && d.baud == 4000000);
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
    CHECK(cb::ConfigSave(kPath, in));

    cb::Config out;
    CHECK(cb::ConfigLoad(kPath, out));
    CHECK(out.port == 4321 && out.bind_ip == "192.168.1.50");
    CHECK(out.sens > 0.316f && out.sens < 0.318f);
    CHECK(out.tolerance > 21.4f && out.tolerance < 21.6f);
    CHECK(!out.colors[1].enabled && out.colors[0].enabled);
    CHECK(out.com_port == "COM7" && out.aim_bind.kind == 2 && out.aim_bind.key == 'Q');
    std::remove(kPath);

    cb::ConfigStore store(cb::DefaultConfig());
    CHECK(store.Snapshot().port == 1234);
    store.Edit([](cb::Config& c) { c.port = 5555; });
    CHECK(store.Snapshot().port == 5555);
    cb::Config next = store.Snapshot(); next.port = 6666;
    store.Update(next);
    CHECK(store.Snapshot().port == 6666);
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — expected: missing include `../config.hpp`.

- [ ] **Step 3: Implement**

Text INI format, `key=value` lines, `[section]` ignored on read, unknown keys ignored, `#` starts a comment. `config.hpp` includes `<functional>`, `<mutex>`, `<shared_mutex>`, `<string>`, `<vector>`, `"hsv.hpp"`; `ConfigStore` methods live in `config.cpp` (`Snapshot` takes `std::shared_lock`, `Update`/`Edit` take `std::unique_lock`). Encode colors as `color0=h_low,h_high,s_low,s_high,v_low,v_high,enabled`. Parse numbers with `std::strtof`/`std::strtol`; write floats with `%.3f` so the round-trip test passes. `ConfigSave` writes `path.tmp` then `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)`; create parent dirs are not needed (file sits next to the exe).

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Commit**

```bash
git add CB111/config.hpp CB111/config.cpp tests/test_config.cpp
git commit -m "feat: add persistent configuration with INI save/load"
```

---

### Task 5: Valorant presets and aim math (`valorant.hpp`)

**Files:**
- Create: `CB111/valorant.hpp`
- Create: `tests/test_valorant.cpp`

**Interfaces:**
- Consumes: nothing.
- Produces:
  - `struct WeaponPreset { const char* name; int cooldown_ms; int hold_ms; };`
  - `extern const WeaponPreset kWeapons[]; extern const int kWeaponCount;` — order: Vandal 103/20, Phantom 91/18, Spectre 75/16, Guardian 190/20, Sheriff 256/22, Operator 1667/25, Marshal 667/24, Classic 148/18, Ghost 148/18, Bulldog 150/19, Odin 83/15, Ares 77/15, Custom 100/20.
  - `struct AimPreset { const char* name; int width, height; float hfov; };` with `kAimPresets[]`, `kAimPresetCount`: `"1920x1080 (16:9)" 1920 1080 103.0f`, `"1440x1080 (4:3 stretched)" 1440 1080 77.3f`, `"1280x960 (4:3 stretched)" 1280 960 77.3f`, `"1024x768 (4:3 stretched)" 1024 768 77.3f`.
  - `float CountsForPixels(float pixels, float sens, float hfov_deg, int game_width_px);` — `(pixels * hfov / game_width) / (0.07f * sens)`; returns 0 for `sens <= 0`, non-finite for negative `hfov` guarded to 0.
  - `float VideoToGameScale(int video_width, int game_width);` — `game_width / (float)video_width` (1.0 when video width ≤ 0).

- [ ] **Step 1: Write the failing tests**

`tests/test_valorant.cpp`:

```cpp
#include "../valorant.hpp"
#include <cmath>
#include <string>
#include "test_util.hpp"

void RunValorantTests() {
    CHECK(cb::kWeaponCount >= 12);
    CHECK(std::string(cb::kWeapons[0].name) == "Vandal" && cb::kWeapons[0].cooldown_ms == 103);
    auto it = std::string(cb::kWeapons[5].name);
    CHECK(it == "Operator" && cb::kWeapons[5].cooldown_ms == 1667);

    // 100 px, sens 0.4, hFOV 103, 1920 wide: 100*103/1920 = 5.3646 deg; /0.028 = 191.6 counts
    float c = cb::CountsForPixels(100.0f, 0.4f, 103.0f, 1920);
    CHECK(c > 191.0f && c < 192.5f);
    CHECK(cb::CountsForPixels(50.0f, 0.4f, 103.0f, 1920) < c);
    CHECK(cb::CountsForPixels(10.0f, 0.0f, 103.0f, 1920) == 0.0f);
    CHECK(cb::CountsForPixels(10.0f, 0.4f, 103.0f, 0) == 0.0f);

    CHECK(cb::VideoToGameScale(960, 1920) == 2.0f);
    CHECK(cb::VideoToGameScale(0, 1920) == 1.0f);
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — missing include `../valorant.hpp`.

- [ ] **Step 3: Implement**

Plain tables plus the two formulas, with the early-out guards described above. Arrays are `inline constexpr` in the header and `kWeaponCount`/`kAimPresetCount` use `sizeof(kWeapons) / sizeof(kWeapons[0])` (no `<iterator>` needed).

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Commit**

```bash
git add CB111/valorant.hpp tests/test_valorant.cpp
git commit -m "feat: add Valorant weapon and resolution presets with aim math"
```

---

### Task 6: Detector (`detector.hpp/.cpp`)

**Files:**
- Create: `CB111/detector.hpp`, `CB111/detector.cpp`
- Create: `tests/test_detector.cpp`

**Interfaces:**
- Consumes: `hsv.hpp`, `config.hpp` (`ColorPreset`), `frame.hpp` (Task 8 defines it; this task introduces it).
- Produces:

```cpp
// frame.hpp
struct Frame {
    int width = 0, height = 0, stride = 0;   // stride in bytes
    std::vector<uint8_t> bgra;               // width*height*4
    uint64_t seq = 0;
    int64_t timestamp_ms = 0;
};
using FramePtr = std::shared_ptr<const Frame>;

// detector.hpp
struct RectI { int x = 0, y = 0, w = 0, h = 0; };
RectI FovRect(int frame_w, int frame_h, int fov_w, int fov_h, int off_x, int off_y);
struct Detection { bool found = false; float cx = 0, cy = 0; int pixels = 0; };
Detection Detect(const Frame& frame, const RectI& roi, const cb::HsvRange* ranges, int range_count,
                 int min_pixels, bool circular);
```

- [ ] **Step 1: Write the failing tests**

`tests/test_detector.cpp`:

```cpp
#include "../detector.hpp"
#include "../hsv.hpp"
#include <vector>
#include "test_util.hpp"

static Frame MakeFrame(int w, int h) {
    Frame f; f.width = w; f.height = h; f.stride = w * 4;
    f.bgra.assign(w * h * 4, 0);
    for (int i = 0; i < w * h; ++i) { f.bgra[i*4+0] = 0; f.bgra[i*4+1] = 0; f.bgra[i*4+2] = 0; f.bgra[i*4+3] = 255; }
    return f;
}
static void Put(Frame& f, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    size_t i = (size_t)y * f.stride + (size_t)x * 4;
    f.bgra[i+0] = b; f.bgra[i+1] = g; f.bgra[i+2] = r; f.bgra[i+3] = 255;
}

void RunDetectorTests() {
    cb::HsvRange purple = cb::kPresetPurple;

    {   // no matching pixels
        Frame f = MakeFrame(64, 64);
        Detection d = Detect(f, FovRect(64, 64, 32, 32, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // 3x3 purple blob at (40,20) -> centroid (41,21)
        Frame f = MakeFrame(64, 64);
        for (int y = 20; y <= 22; ++y) for (int x = 40; x <= 42; ++x) Put(f, x, y, 160, 90, 255);
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), &purple, 1, 3, false);
        CHECK(d.found && d.pixels >= 9);
        CHECK(d.cx > 40.5f && d.cx < 41.5f && d.cy > 20.5f && d.cy < 21.5f);
    }
    {   // blob outside the ROI is ignored
        Frame f = MakeFrame(64, 64);
        for (int y = 2; y <= 4; ++y) for (int x = 2; x <= 4; ++x) Put(f, x, y, 160, 90, 255);
        Detection d = Detect(f, FovRect(64, 64, 20, 20, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // nearest cluster wins when two colors are present
        Frame f = MakeFrame(64, 64);
        for (int y = 30; y <= 32; ++y) for (int x = 30; x <= 32; ++x) Put(f, x, y, 255, 230, 0); // yellow at center
        for (int y = 2; y <= 4; ++y)  for (int x = 58; x <= 60; ++x) Put(f, x, y, 160, 90, 255); // purple corner
        cb::HsvRange both[2] = { purple, cb::kPresetYellow };
        Detection d = Detect(f, FovRect(64, 64, 63, 63, 0, 0), both, 2, 3, false);
        CHECK(d.found && d.cx > 30.0f && d.cx < 32.0f);
    }
    {   // min_pixels filters single-pixel noise
        Frame f = MakeFrame(64, 64);
        Put(f, 32, 32, 160, 90, 255);
        Detection d = Detect(f, FovRect(64, 64, 32, 32, 0, 0), &purple, 1, 3, false);
        CHECK(!d.found);
    }
    {   // circle ROI clips the box corners
        RectI r = FovRect(64, 64, 20, 20, 0, 0);
        CHECK(r.w == 20 && r.x == 22);
        Frame f = MakeFrame(64, 64);
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) Put(f, r.x + x, r.y + y, 160, 90, 255);
        CHECK(!Detect(f, r, &purple, 1, 1, true).found);
        CHECK(Detect(f, r, &purple, 1, 1, false).found);
    }
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — missing `../detector.hpp`.

- [ ] **Step 3: Implement**

`FovRect` clamps the box into the frame and centers it plus offsets. `Detect` walks only the ROI (row-major, respects `stride`), collects matches with `RgbToHsv` + `HsvMatchesAny`, discards matches outside the circle when `circular` (`dx*dx + dy*dy > r*r`). Cluster selection: keep the match closest to the ROI center, then take the mean of all matches within 6 px of it (Chebyshev). `found = pixels >= min_pixels`. No allocation on the hot path.

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Add the new sources to the project and tests**

Add `<ClCompile Include="detector.cpp" />` and `<ClInclude Include="detector.hpp" />` + `frame.hpp` to `CB.vcxproj`; `detector.cpp` is already in `tests\run.bat`. Re-run `tests\run.bat` and the Release build.

- [ ] **Step 6: Commit**

```bash
git add CB111/frame.hpp CB111/detector.hpp CB111/detector.cpp CB.vcxproj tests/test_detector.cpp
git commit -m "feat: add FOV detector with multi-range matching and centroid"
```

---

### Task 7: MAKCU protocol and device (`makcu_proto.hpp`, `makcu.hpp/.cpp`)

**Files:**
- Create: `CB111/makcu_proto.hpp` (pure, header-only), `CB111/makcu.hpp`, `CB111/makcu.cpp` (Win32 serial)
- Create: `tests/test_makcu_proto.cpp`

**Interfaces:**
- Consumes: nothing.
- Produces (pure, tested):
  - `std::string CmdMove(int dx, int dy, int segments = 0);` → `"km.move(dx,dy,segments)\r\n"` or `"km.move(dx,dy)\r\n"` when `segments <= 0`; deltas clamped to `[-32768, 32767]`.
  - `std::string CmdClick(int button, int count, int delay_ms);` → `"km.click(1,3,50)\r\n"`.
  - `std::string CmdButton(int button, int state);` → `"km.left(1)\r\n"` for 1, `km.right`, `km.middle`, `km.side1`, `km.side2`; state 1 down / 0 up.
  - `std::string CmdIsDown(const char* key);` → `"km.isdown(\"a\")\r\n"`.
  - `std::string CmdButtonsStream(int mode, int period_ms);` → `"km.buttons(1,10)\r\n"`, `"km.buttons(0)\r\n"` when mode == 0.
  - `std::string CmdEcho(int on);` → `"km.echo(0)\r\n"`.
  - `std::string CmdVersion();` → `"km.version()\r\n"`.
  - `class ButtonMaskParser { public: void Feed(const uint8_t* data, size_t len); bool Pop(uint8_t& mask); };` — accepts bare mask bytes and `km.<byte>\r\n` frames, ignores ASCII echo text.
  - `bool ParseIsDownReply(const std::string& line, bool* out);`
- Produces (Win32):
  - `class MakcuDevice` — `bool Connect(const std::string& port, int baud, std::string* error)`, `void Disconnect()`, `bool Connected() const`, `std::string Version() const`, `bool Send(const std::string& cmd)`, `uint8_t Buttons() const`, `static std::vector<std::string> EnumeratePorts()`.

- [ ] **Step 1: Write the failing tests**

`tests/test_makcu_proto.cpp`:

```cpp
#include "../makcu_proto.hpp"
#include <string>
#include "test_util.hpp"

void RunMakcuProtoTests() {
    CHECK(cb::makcu::CmdMove(10, -3) == "km.move(10,-3)\r\n");
    CHECK(cb::makcu::CmdMove(10, -3, 8) == "km.move(10,-3,8)\r\n");
    CHECK(cb::makcu::CmdMove(40000, -40000) == "km.move(32767,-32768)\r\n");
    CHECK(cb::makcu::CmdClick(1, 3, 50) == "km.click(1,3,50)\r\n");
    CHECK(cb::makcu::CmdButton(1, 1) == "km.left(1)\r\n");
    CHECK(cb::makcu::CmdButton(5, 0) == "km.side2(0)\r\n");
    CHECK(cb::makcu::CmdButton(3, 1) == "km.middle(1)\r\n");
    CHECK(cb::makcu::CmdIsDown("a") == "km.isdown(\"a\")\r\n");
    CHECK(cb::makcu::CmdButtonsStream(1, 10) == "km.buttons(1,10)\r\n");
    CHECK(cb::makcu::CmdButtonsStream(0, 0) == "km.buttons(0)\r\n");
    CHECK(cb::makcu::CmdEcho(0) == "km.echo(0)\r\n");

    {   // bare mask byte
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const uint8_t in[1] = {0x03};
        p.Feed(in, 1); CHECK(p.Pop(m) && m == 0x03);
        CHECK(!p.Pop(m));
    }
    {   // km-prefixed frame with echo noise around it
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const char* noise = "km.buttons(1,10)\r\n>>> km.";
        p.Feed((const uint8_t*)noise, strlen(noise));
        const uint8_t tail[3] = {0x02, 0x0D, 0x0A};
        p.Feed(tail, 3);
        CHECK(p.Pop(m) && m == 0x02);
    }
    {   // mask split across two reads
        cb::makcu::ButtonMaskParser p; uint8_t m = 0;
        const uint8_t a[4] = {'k','m','.', 0x01};
        const uint8_t b[2] = {0x0D, 0x0A};
        p.Feed(a, 4); CHECK(!p.Pop(m));
        p.Feed(b, 2); CHECK(p.Pop(m) && m == 0x01);
    }

    bool down = false;
    CHECK(cb::makcu::ParseIsDownReply("km.isdown(1)\r\n>>> ", &down) && down);
    CHECK(cb::makcu::ParseIsDownReply("km.isdown(0)\r\n>>> ", &down) && !down);
    CHECK(!cb::makcu::ParseIsDownReply("noise", &down));
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — missing `../makcu_proto.hpp`.

- [ ] **Step 3: Implement the pure protocol layer**

All builders return the exact strings above. `ButtonMaskParser` keeps a byte buffer: on `k`,`m`,`.` sequence parse the next byte as mask and require CRLF (or end of buffer) to accept; for bytes `< 0x20` outside a `km.` prefix, treat the byte as a bare mask; ignore printable ASCII otherwise (echo). Keep at most 4 pending masks in a small deque.

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Implement the Win32 device**

`makcu.cpp`: `CreateFileW(L"\\\\.\\COM7", GENERIC_READ|GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr)`; `SetupComm(h, 65536, 65536)`; `DCB` with `BaudRate = baud`, `ByteSize = 8`, `Parity = NOPARITY`, `StopBits = ONESTOPBIT`, `fBinary = TRUE`, `fDtrControl = DTR_CONTROL_ENABLE`, `fRtsControl = RTS_CONTROL_DISABLE`, `fOutxCtsFlow = FALSE`; `SetCommTimeouts` with `ReadIntervalTimeout = MAXDWORD`, `ReadTotalTimeoutConstant = 10`, `ReadTotalTimeoutMultiplier = 0`, `WriteTotalTimeoutConstant = 50`. Connect sequence: send `CmdVersion()`, read up to 400 ms, success only if the reply contains `"km."`; then send `CmdEcho(0)` and `CmdButtonsStream(1, 10)`. A reader thread continuously `ReadFile` (1024-byte buffer) and feeds a `ButtonMaskParser` behind a mutex; `Buttons()` returns the newest mask. Destructor/`Disconnect` cancels I/O, joins the thread, sends `CmdButton(1, 0)` best-effort, and closes the handle. `EnumeratePorts()` reads `HKEY_LOCAL_MACHINE\HARDWARE\DEVICEMAP\SERIALCOMM` through `setupapi`/`RegEnumValueW` and returns `"COM1"…` sorted.

- [ ] **Step 6: Add to project, build, commit**

Add `makcu.cpp` to `CB.vcxproj`; run the Release build (must link with `setupapi.lib` already added). `makcu.cpp` is **not** in `tests\run.bat`.

```bash
git add CB111/makcu_proto.hpp CB111/makcu.hpp CB111/makcu.cpp CB.vcxproj tests/test_makcu_proto.cpp
git commit -m "feat: add MAKCU protocol, mask parser and serial device"
```

---

### Task 8: Video pipeline (`video.hpp/.cpp`)

**Files:**
- Create: `CB111/video.hpp`, `CB111/video.cpp`
- Modify: `CB.vcxproj`

**Interfaces:**
- Consumes: `frame.hpp`, `mjpeg_reassembler.hpp`.
- Produces:

```cpp
struct VideoStats { int fps = 0; uint64_t frames = 0, dropped = 0, bad_decode = 0; int width = 0, height = 0; int64_t last_frame_ms = 0; };
class VideoReceiver {
public:
    bool Start(const std::string& bind_ip, int port, std::string* error); // idempotent: Stop() first
    void Stop();
    FramePtr Latest() const;                 // newest decoded frame or nullptr
    VideoStats Stats() const;
    bool Running() const;
private:
    void ReceiveLoop();                      // socket + reassembler
    void DecodeLoop();                       // WIC
};
```

- [ ] **Step 1: Implement the socket side**

`WSAStartup(MAKEWORD(2,2))` once per process; `socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)`; `SO_RCVBUF = 8 * 1024 * 1024`; `bind` to `inet_pton(bind_ip)` or `INADDR_ANY` when the string is `0.0.0.0`; `ioctlsocket(FIONBIO, 1)`. `ReceiveLoop`: `recvfrom` into a 64 KB stack buffer in a loop; on `WSAEWOULDBLOCK` `std::this_thread::sleep_for(1ms)`; on each datagram count `bytes` and `Feed` the reassembler; pop at most 4 frames per iteration into a 1-slot "pending JPEG" handoff (mutex + `std::atomic<bool> has_pending`), overwriting (counting drops).

- [ ] **Step 2: Implement the WIC decoder**

`CoInitializeEx(nullptr, COINIT_MULTITHREADED)` inside the decode thread; `CoCreateInstance(CLSID_WICImagingFactory, …)`. Per frame: `CreateStream` + `InitializeFromMemory` over the JPEG bytes, `CreateDecoderFromStream` (`WICDecodeMetadataCacheOnDemand`), `GetFrame(0)`; query `IWICBitmapSourceTransform`, compute target `width/height` from the decode scale (1/8, 1/4, 1/2, 1 via `GetClosestSize`), `CopyPixels` into a `IWICBitmap`/`IWICFormatConverter` configured to `GUID_WICPixelFormat32bppBGRA`. Fallback path: `GetSize` → `CopyPixels` to BGRA → `IWICBitmapScaler`. Publish with `std::shared_ptr<Frame>` plus `std::atomic<uint64_t> seq_`, so readers never block on decode.

- [ ] **Step 3: Stats**

Compute FPS over a 1 s window from decoded frames; `last_frame_ms` = `NowMs()` at publish; `dropped` from the reassembler plus handoff overwrites; `bad_decode` increments on any HRESULT failure.

- [ ] **Step 4: Build**

Add `video.cpp` to `CB.vcxproj`. Release build must succeed. No unit test (Winsock + WIC); verification is Task 12's fake sender against the running app.

- [ ] **Step 5: Commit**

```bash
git add CB111/video.hpp CB111/video.cpp CB.vcxproj
git commit -m "feat: add UDP MJPEG receiver and WIC decoder pipeline"
```

---

### Task 9: Engine (`engine.hpp/.cpp`)

**Files:**
- Create: `CB111/engine.hpp`, `CB111/engine_core.cpp` (pure `Decide`, unit tested), `CB111/engine.cpp` (threads + Windows)
- Create: `CB111/bind_tracker.hpp` (maps MAKCU/local input to `BindState`)
- Create: `tests/test_engine.cpp`
- Delete: `CB111/colorbot.cpp`, `CB111/colorbot.hpp`

**Interfaces:**
- Consumes: `config.hpp`, `detector.hpp`, `frame.hpp`, `valorant.hpp`, `makcu_proto.hpp`.
- Produces:

```cpp
struct BindState { bool aim_held = false, trigger_held = false, toggle_pressed = false; };
struct EngineOut { bool fire = false; int move_dx = 0, move_dy = 0; bool has_move = false; };
struct EngineState { int cooldown_left_ms = 0; float residual_x = 0, residual_y = 0; };

// Pure decision core (unit tested, engine_core.cpp, no Windows headers)
EngineOut Decide(const cb::Config& cfg, const Detection& det, const BindState& binds, int frame_w, int frame_h,
                 EngineState& st, int delta_ms);

// Threaded runtime
class Engine {
public:
    void Start(); void Stop();
    void Bind(VideoReceiver* video, MakcuDevice* makcu, cb::ConfigStore* cfg);
    EngineStats Stats() const;               // fps, detections, last_cmd_ms, last_error
};
```

- [ ] **Step 1: Write the failing tests**

`tests/test_engine.cpp`:

```cpp
#include "../engine.hpp"
#include "test_util.hpp"

static Detection Det(float cx, float cy) { Detection d; d.found = true; d.cx = cx; d.cy = cy; d.pixels = 40; return d; }

void RunEngineTests() {
    cb::Config cfg = cb::DefaultConfig();
    cfg.mode = 2; cfg.enabled = true; cfg.aim_max_step = 1000; cfg.aim_smoothing = 35;

    {   // no target -> nothing
        EngineState st; BindState b{true, true, false};
        EngineOut o = Decide(cfg, Detection{}, b, 1920, 1080, st, 16);
        CHECK(!o.fire && !o.has_move);
    }
    {   // trigger held, target found, cooldown free -> fires and resets cooldown
        EngineState st; BindState b{false, true, false};
        EngineOut o = Decide(cfg, Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(o.fire);
        CHECK(st.cooldown_left_ms == cfg.trigger_cooldown_ms);
    }
    {   // cooldown blocks the second shot
        EngineState st; BindState b{false, true, false};
        Decide(cfg, Det(960, 540), b, 1920, 1080, st, 16);
        EngineOut o = Decide(cfg, Det(960, 540), b, 1920, 1080, st, 16);
        CHECK(!o.fire);
    }
    {   // trigger not held -> no fire, but aim still moves
        EngineState st; BindState b{true, false, false};
        EngineOut o = Decide(cfg, Det(1060, 540), b, 1920, 1080, st, 16);
        CHECK(!o.fire && o.has_move && o.move_dx > 0);
    }
    {   // aim not held -> no movement
        EngineState st; BindState b{false, true, false};
        EngineOut o = Decide(cfg, Det(1060, 540), b, 1920, 1080, st, 16);
        CHECK(!o.has_move);
    }
    {   // max step clamps the converted movement (counts)
        cb::Config c = cfg; c.aim_max_step = 5;
        EngineState st; BindState b{true, false, false};
        EngineOut o = Decide(c, Det(1500, 540), b, 1920, 1080, st, 16);
        CHECK(o.has_move && o.move_dx <= 5 && o.move_dx >= 1);
    }
    {   // sens scaling: lower sens -> larger counts for the same pixel delta
        cb::Config slow = cfg; slow.sens = 0.2f;
        EngineState a, b2; BindState b{true, false, false};
        int fast = Decide(cfg, Det(1100, 540), b, 1920, 1080, a, 16).move_dx;
        int slowdx = Decide(slow, Det(1100, 540), b, 1920, 1080, b2, 16).move_dx;
        CHECK(slowdx > fast);
    }
    {   // video smaller than the game: delta must be scaled up
        EngineState st; BindState b{true, false, false};
        int at1080 = Decide(cfg, Det(1100, 540), b, 1920, 1080, st, 16).move_dx;
        EngineState st2;
        int at720 = Decide(cfg, Det(1100, 340), b, 1280, 720, st2, 16).move_dx;
        CHECK(at720 > at1080);
    }
}
```

- [ ] **Step 2: Run to verify it fails**

Run: `cmd /c tests\run.bat` — missing `../engine.hpp`.

- [ ] **Step 3: Implement `Decide`**

Order of operations: decrement `st.cooldown_left_ms` by `delta_ms` (floor 0); if not `cfg.enabled` or `!det.found` return empty. Trigger: if `cfg.mode != 1 && binds.trigger_held && st.cooldown_left_ms <= 0` → `fire = true`, `cooldown_left_ms = cfg.trigger_cooldown_ms` (+ jitter from `hold_rand_ms`). Aim: if `cfg.mode != 0 && binds.aim_held`: `dx_px = det.cx - frame_w/2`, `dy_px = det.cy - frame_h/2`; multiply by `VideoToGameScale(frame_w, cfg.game_width)`; divide by `(1 + aim_smoothing/100)`; convert each axis with `CountsForPixels` accumulating `residual_x/y` so fractional counts are not lost; **then** clamp each axis to `±aim_max_step` counts; `has_move` when either rounded count is non-zero. Clamping after conversion is what makes the "max step" test assertion meaningful.

- [ ] **Step 4: Run to verify it passes**

Run: `cmd /c tests\run.bat` — `ALL TESTS PASSED`.

- [ ] **Step 5: Implement the threaded runtime**

`Engine::Start` spawns `Loop()`: obtains a `Config` snapshot every iteration (shared lock), pulls `video->Latest()`; if the frame is new (`seq` changed) runs `Detect` with the FOV rect and enabled colors; reads `binds` from a `BindTracker` (Task 10: mouse mask from `MakcuDevice::Buttons()` mapped to `kind==1` binds, keyboard from `km.isdown` polling at 20 ms, local `GetAsyncKeyState` fallback when the MAKCU is disconnected); calls `Decide` with the measured frame delta; on `fire` sends `CmdClick/ CmdButton` sequence (`km.left(1)`, sleep `hold_ms ± rand`, `km.left(0)` on the engine thread — or `km.click` when `click_count > 1`); on `has_move` sends `CmdMove(dx, dy, cfg.aim_segments)`. `mode` and `bind` changes are picked up automatically each iteration. Keep the loop at 1 ms sleep when idle, 0 extra sleep when a new frame was processed.

- [ ] **Step 6: Wire screen source, delete the old bot**

Move the `BitBlt` screen capture from `colorbot.cpp` into `engine.cpp` as `class ScreenSource` producing a `Frame` sized to the primary monitor (source 0). Delete `colorbot.cpp`/`colorbot.hpp` and their `CB.vcxproj` entries.

- [ ] **Step 7: Build and commit**

Release build must succeed; `cmd /c tests\run.bat` still passes. `engine_core.cpp` is the only engine source in the test build and must stay free of Windows/socket/serial includes; `engine.cpp` pulls `video.hpp` and `makcu.hpp` and is built only by MSBuild.

```bash
git add CB111/engine.hpp CB111/engine_core.cpp CB111/engine.cpp CB.vcxproj tests/test_engine.cpp
git rm CB111/colorbot.cpp CB111/colorbot.hpp
git commit -m "feat: add bot engine with aim/trigger decision core"
```

---

### Task 10: UI (`ui_main.hpp`)

**Files:**
- Modify: `CB111/ui_main.hpp` (rewrite)
- Modify: `CB111/main.cpp` (wire the new objects)

**Interfaces:**
- Consumes: `ConfigStore`, `Engine`, `VideoReceiver`, `MakcuDevice`, `valorant.hpp`, `ui_theme.hpp`.
- Produces: `UIRenderer::Render(Context&, bool& should_exit)` where `Context` exposes `ConfigStore* cfg; Engine* engine; VideoReceiver* video; MakcuDevice* makcu; ID3D11Device* device;` and `UIRenderer::State()` keeps `tab`, `binding` (which bind is being captured), `suppressed_key`.

- [ ] **Step 1: Implement the tab shell**

Six rails/tabs: `Main`, `Trigger`, `Aim`, `Video`, `Makcu`, `Binds`. Reuse `Section`, `RowLabel`, `ToggleRow`, `StepperRow`, `SliderRow`, `ComboField`, `KeybindRow` from the current file (keep their visuals), add: `TextFieldRow` (char buffer + `InputText`), `CheckboxChip` (color presets) and `ColorSwatch` drawing the live range as an HSV gradient.

- [ ] **Step 2: Main tab**

Master enable toggle; mode combo (`Trigger only`, `Aim only`, `Both`); three preset chips `Purple / Yellow / Yellow 2` each with `enabled` checkbox, the numeric HSV range as six small drag fields, and an `Pick` button that arms the eyedropper; tolerance slider 0–50; `min_pixels` stepper 1–50.

- [ ] **Step 3: Trigger tab**

Weapon preset combo (from `kWeapons`, writing cooldown/hold into the config), cooldown slider 1–2000 ms, hold slider 1–200 ms, random ±0–50 ms, click count 1–10, `Send test click` button (calls `makcu->Send(CmdClick(...))`).

- [ ] **Step 4: Aim tab**

Sens `DragFloat` 0.01–2.00 (3 decimals), resolution preset combo (from `kAimPresets` writing `width/height/hfov`), `hfov` slider 60–120, smoothing 0–100, max step 1–500 counts, segments 0–32, FOV width/height steppers 1–720, offset X/Y drag ±720, shape combo `Square/Circle`.

- [ ] **Step 5: Video tab**

Bind IP text field, port input 1–65535, decode scale combo `1/8, 1/4, 1/2, 1/1`, source combo `UDP / Local screen`, `Apply` (restarts `VideoReceiver` with the current config), `Connect/Disconnect` for the receiver, live stats (`FPS`, `dropped`, `bad decode`, `age ms`, `WxH`), preview image with the FOV rectangle and crosshair drawn over it, and eyedropper handling: on click inside the preview, read that pixel from the frame, call `RangeAround` with the current tolerance and write it into the armed preset.

- [ ] **Step 6: Makcu tab**

COM port combo from `MakcuDevice::EnumeratePorts()` plus `AUTO`, baud combo `4000000 / 115200`, `Connect`/`Disconnect`, status line (`Disconnected` / `Connected: <version>` / `Connect failed: <error>`), live mask readout (`MB1..MB5` lit when pressed), `Test move` (`CmdMove(50, 0)`), `Test click` (`CmdClick(1, 1, 30)`).

- [ ] **Step 7: Binds tab**

Three rows (Aim / Trigger / Master toggle), each with: `Bind` button that arms capture, `Mode` combo `Hold / Toggle`, and captured value text (`Mouse 4`, `Mouse 5`, `Key A`, `None`). Capture: mouse binds come from watching `makcu->Buttons()` transitions for 500 ms; keyboard binds from `GetAsyncKeyState` scanning on the UI thread (PC2 keyboard) mapped to a MAKCU key name. Show a hint line explaining that mouse binds are read from the MAKCU and require it connected.

- [ ] **Step 8: Wire `main.cpp`**

Create `ConfigStore`, `VideoReceiver`, `MakcuDevice`, `Engine`; load `CB.ini` (defaults if missing); start the receiver with the config's source; render `UIRenderer::Render(ctx, done)`; on exit `engine.Stop()`, `video.Stop()`, `makcu.Disconnect()`, `ConfigSave`. Remove the old `ColorBot bot;` usage and the `toggle_vkey` block (the bind tracker now owns toggling). Keep the `Insert` hide/show behaviour and the capture overlay only for `source == 0`.

- [ ] **Step 9: Build, run, and commit**

Release build; launch `CB.exe`; move between all six tabs (no crash, no ImGui ID collisions in the log/`OutputDebugString`). With no OBS running the Video tab must show `0 fps` and the app must stay responsive.

```bash
git add CB111/ui_main.hpp CB111/main.cpp
git commit -m "feat: rebuild UI for 2PC video, makcu and bind configuration"
```

---

### Task 11: Stream test sender (`tools/fake_sender.cpp`)

**Files:**
- Create: `tools/fake_sender.cpp`, `tools/run_sender.bat`
- Modify: `README.md` (create)

**Interfaces:**
- Consumes: nothing from the app.
- Produces: `fake_sender.exe <ip> <port> [width] [height]` — encodes solid-color JPEG frames with a moving purple blob using WIC (`IWICBitmapEncoder` with `GUID_ContainerFormatJpeg`) at 60 fps and sends them as one datagram per JPEG through a UDP socket.

- [ ] **Step 1: Implement the sender**

Create a `width × height` BGRA buffer (default 1280×720), clear to dark grey, draw a 24×24 purple (`160,90,255`) square whose center follows `(w/2 + 200*sin(t), h/2 + 200*cos(t))`, encode to JPEG via WIC, `sendto` the whole buffer to the target (splitting into 1472-byte datagrams when the frame is larger, matching the OBS output shape).

- [ ] **Step 2: Build and run against the app**

`tools/run_sender.bat` calls `vcvars64.bat`, compiles with `/EHsc /std:c++20 /link windowscodecs.lib ole32.lib ws2_32.lib`, then runs `fake_sender.exe 127.0.0.1 1234`.
With `CB.exe` open on the Video tab: preview shows the moving blob, `fps` ≈ 60, `bad decode` stays 0. With `source = Local screen` the same panel is not used.

- [ ] **Step 3: Commit**

```bash
git add tools README.md
git commit -m "test: add MJPEG UDP test sender and setup documentation"
```

---

### Task 12: End-to-end verification

**Files:**
- Modify: `README.md`

- [ ] **Step 1: Real-hardware pass (manual, requires MAKCU + PC1)**

Checklist to record in `README.md`:
1. MAKCU on `COMx`: `Connect` shows `Connected: km.<version>`; `Test move`/`Test click` move the physical cursor on PC1.
2. Bind capture: press MB4 → row shows `Mouse 4`; press `F` → row shows `Key F`.
3. OBS on PC1: Output mode `Advanced` → `Custom Output (FFmpeg)`, URL `udp://<pc2>:1234`, container `mjpeg`, encoder `mjpeg`, 1280×720@60. Video tab shows ~60 fps with `age < 40 ms`.
4. Trigger: hold MB1 on a purple/yellow target inside the FOV → clicks land at the weapon cadence, none when the color is absent.
5. Aim: hold MB2 → the crosshair converges on the blob without overshoot; verify with `sens` = the Valorant setting and the matching resolution preset.
6. Disconnect the MAKCU mid-session → status flips to `Disconnected`, no further injection, left button released.

- [ ] **Step 2: Final quality gate**

`cmd /c tests\run.bat` → `ALL TESTS PASSED`; Release build clean with no new warnings above Level3; `git status` clean.

- [ ] **Step 3: Commit**

```bash
git add README.md
git commit -m "docs: record end-to-end verification for the 2PC setup"
```
