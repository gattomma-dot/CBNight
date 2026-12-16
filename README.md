# CB — 2PC Valorant colorbot

A color triggerbot **and** aimbot for a two-PC setup:

- **PC1 (gaming PC)**: Valorant, OBS, the physical mouse and keyboard. Runs nothing of ours.
- **PC2 (this app)**: receives the OBS video stream over UDP, detects enemy highlight
  colors, and injects aim/trigger input through a **MAKCU** board connected by USB.

```
 PC1: Valorant ──► OBS Custom Output (mjpeg over UDP) ──► LAN ──► PC2: CB.exe
 PC1: mouse ◄── MAKCU USB3        MAKCU USB2 (COM) ──► PC2: CB.exe
                       MAKCU USB1 ──► PC1 (power/data)
```

The MAKCU sums the injected movement with the physical mouse movement, so CB only
ever sends **relative** moves (`km.move`); absolute positioning is never used.

## Requirements

- Windows 10/11 x64
- Visual Studio 2022 with the v143 toolset (MSVC 14.4x)
- Windows SDK 10 (WIC, Winsock)
- OBS on PC1, MAKCU flashed with the `km.` serial protocol firmware
- ABCurves-Lib **1.5.1** native DLL, vendored in
  `source_[unknowncheats.me]_\CB111\third_party\abcurves_lib\abcurves.dll`
  (MIT, see `LICENSE`/`NOTICE` there). No Python, NumPy, SciPy or Numba.

## Build

```powershell
& "D:\Visual Studio Prodotto\MSBuild\Current\Bin\MSBuild.exe" `
  "E:\Colorbot\source_[unknowncheats.me]_\CB111\CB.vcxproj" `
  /p:Configuration=Release /p:Platform=x64 /m /v:m /nologo
```

Output: `source_[unknowncheats.me]_\CB111\x64\Release\CB.exe`. The post-build step
copies `abcurves.dll` and the three MSVC runtime DLLs (`msvcp140.dll`,
`vcruntime140.dll`, `vcruntime140_1.dll`) beside it.

## Run

`CB.exe` runs on **PC2**, not on the OBS/game PC. Build it here, then copy the whole
`source_[unknowncheats.me]_\CB111\x64\Release` folder (or at least `CB.exe`,
`abcurves.dll` and the three runtime DLLs) to PC2. `CB.ini` and `CB.profile` are
optional and live next to the executable on PC2.

Double-click `cb.bat` in the repo root (or run it from a terminal). It starts the
built executable; Windows shows the UAC prompt because `CB.exe`'s manifest requests
administrator. No privileges are needed for the script itself. If the executable has
not been built yet, the script prints the build command instead of failing silently.

## Tests

```bat
cmd /c "E:\Colorbot\source_[unknowncheats.me]_\CB111\tests\run.bat"
```

Pure units are covered without Windows: HSV presets, JPEG datagram reassembly,
config persistence and validation, Valorant presets/aim math, the FOV detector,
the MAKCU protocol (framed masks including `0x0A`/`0x0D`, V4 result-only
`km.isdown` replies, reply draining), the aim/trigger decision core, and the
ABCurves layer (DLL load/ABI/model 8/16/32, profile fallback, native planner
smoke test, absolute-target session, deadband/hysteresis, 60 Hz/100 ms
full-frame regression, the 1 kHz report scheduler, the Monitor trail integrator,
the assist presets, the lock safety policy, and the pre-revision config
migration). The last run: **2204 checks, 0 failures**.

## Configuration

`CB.ini` is written next to `CB.exe` on exit and loaded on start. Defaults are tuned
for Valorant: sensitivity `0.40`, hFOV `103°` at 1920 px, video coverage `0` (full
game width), aim FOV `160 × 160`, trigger FOV `32 × 32` (centred on the crosshair),
trigger cooldown `103 ms` (Vandal), tolerance `12`, minimum `3` pixels, detection
gap `2` (the aim pass floors it at `4`), decode scale `1/2`. All three color presets
(purple, yellow, yellow 2) are enabled and matched simultaneously.

`Tolerance` widens the saturation/value bounds of every preset (not the hue band).
A value around `20–30` recovers the blended outline edges left by JPEG 4:2:0 chroma
subsampling and OBS scaling; `0` keeps the raw preset ranges.

Assisted aim defaults: ABCurves **16 ms** model, **100 ms** latency compensation,
**1.5 px** deadband / **4 px** hysteresis, **25 ms** humanize settle, **60%** assist,
**120 ms** target hold, physical axes **unlocked** (opt-in). This is the **Strong**
preset. The Aim tab also offers **Chill** (12%), **Legit** (35%, the old
conservative default) and **Blatant** (100%). These are the `aim_model_ms`,
`aim_latency_ms`, `aim_deadband_px`, `aim_hysteresis_px`, `aim_humanize_ms`,
`aim_assist_pct`, `aim_hold_ms`, `aim_lock_mouse` and `aim_max_step` keys in
`CB.ini`; the Aim tab exposes the same values. A preset changes aim tuning only,
not sensitivity, FOV or colors.

Aim height comes from the **top of the detected silhouette**, not its centroid:
the anchor is 16% of the component's visible height below the top edge. This keeps
the pull on the head instead of the chest. It also removes the vertical jump that
happened when the lower-body outline broke away from the torso component: the
centroid moved with that fragment, while the head top does not.

`Join gaps` (Main tab) bridges small holes in a thin outline before the pixels are
grouped into components. The value is a radius in decoded video pixels: `2` joins
two fragments separated by up to about 4 px, `4` by up to 8 px. It is the useful
idea from the Python 2PC reference's `cv2.dilate(5)`, but the dilation is used only
for grouping: centroid, pixel count and bounding box are computed on the original
matches, so the halo cannot inflate the target or the trigger. The **aim detector
uses at least 4 px** regardless of the slider, because at 1080p a 2 px bridge can
leave the head as a separate component; the nearest-to-crosshair rule then picks
the torso fragment, aims at chest height, and jumps when the fragment changes. The
trigger keeps the configured value. Raise it to `3–5` if the outline still
flickers; lower it if the trigger merges two nearby enemies. `0` disables the
trigger bridge.

The aim and trigger use **separate FOV boxes**:

- **Aim FOV** (Aim tab): the wide search area for the aimbot, with offsets and
  square/circle shape.
- **Trigger FOV** (Trigger tab): a small box always centred on the crosshair. The
  trigger only fires when a matching cluster is inside this box, even if the wide
  aim FOV sees another target.

Every numeric field with `-`/`+` buttons can also be edited directly: click the
value in the middle of the control, type the number and press **Enter** (or click
elsewhere). The `-`/`+` buttons keep working as before.

The Monitor tab draws the aim box in violet, the trigger box in orange, and their
detected centroids with green/orange markers.

## OBS on PC1

`Settings → Output → Output Mode: Advanced → Recording` (yes, Recording: the
FFmpeg output is started with **Start Recording**, not Start Streaming):

| Field | Value |
| --- | --- |
| Type | `Custom Output (FFmpeg)` |
| FFmpeg Output Type | `Output to URL` |
| File path or URL | `udp://<PC2-ip>:1234` |
| Container Format | `mjpeg` |
| Video Encoder | `mjpeg` |
| Resolution / FPS | `640×640 @ 60–120` (320 px game crop), or `320×320 @ 60` |

Two details matter more than raw resolution:

- **A 160×160 stream is a ~12° window**, not the whole screen. If the OBS crop is
  `128×128` game pixels it sees about 9.6°; enemies outside that small centre square
  are simply not in the video, so no detector can find them. Use a `320×320` game
  crop for a usable field of view.
- MJPEG is encoded as **4:2:0** (half-resolution chroma), which blurs 1–2 px
  colored outlines. Encoding the crop at 2× (e.g. `640×640` for a `320×320` crop)
  gives each game pixel two encoded pixels and preserves the outline color. Upscale
  in OBS (Base/Output resolution + source scale), not with bilinear filters after
  capture.

For an old PC2, start at `640×640 @ 60`, `Decode scale = 1/2` (decodes to 320×320)
and raise it to 120 only if the Monitor shows CPU headroom (`loop` near the video
FPS, low `detect ms/s`). At 60 fps the aim updates every 16.7 ms; at 120 fps every
8.3 ms and the movement is visibly smoother.

When `Output to URL` is selected, the **URL field** is the one used; the recording
path is ignored. Press **Start Recording** to send the stream. The current profile
must point at PC2, not at a stale address: check the URL in the Recording tab.

If OBS sends an already-cropped region, set **Aim → Video covers** to the same crop
in game pixels (e.g. `320`) so the aim math uses the crop's angular span. Without it
a small crop makes the aim about `game_width / crop` times too strong. The Aim tab
shows the resulting coverage in degrees next to the slider.

In CB, open **Video**, set `Source = UDP video`, `Bind IP = 0.0.0.0` (or the PC2
LAN address), `Port = 1234`, then **Apply**.

**Decode scale** is the WIC JPEG decode target, after which detection and the FOV
boxes operate. It is not capture quality and it cannot add detail:

| Scale | 640×640 stream becomes | Use |
| --- | --- | --- |
| `1/8` | 80×80 | unusable for aim: one pixel is 8 game px |
| `1/4` | 160×160 | last resort on a very slow CPU |
| `1/2` | 320×320 | recommended: half the decode cost, four times the pixels of 1/8 |
| `1/1` | 640×640 | only when the frame is already small (≤320 px) or the CPU is fast |

The preview always shows the *decoded* frame, so `1/8` also looks like a 180p
thumbnail. The FOV boxes are in decoded pixels: a `160×160` aim box already covers a
whole 160×160 stream, so a small decode scale plus a wide box does not help.

The Monitor line reports `skipped` and `incomplete` separately:

- **skipped** = decoded frames superseded by a newer one before the engine consumed
  them. With OBS at 240 fps and a 120 fps decode/engine this grows fast by design;
  it is the latency-saving behavior, not packet loss.
- **incomplete** = truncated/broken JPEGs discarded by the reassembler. Anything
  above zero on a stable LAN means real UDP loss and worth investigating.
- `bad decode` counts WIC failures of complete JPEGs; keep it at 0.

If `Apply` reports a bind error, the message includes the Winsock code:

- `WSA 10048`: another app or a second CB instance owns the port. Only one CB can
  run at a time; close the other window. Check with `netstat -ano | findstr :1234`.
- `WSA 10049`: the bind IP is not assigned to PC2. Use `0.0.0.0` or the address
  shown by `ipconfig`.
- `WSA 10013`: Windows reserved the port (`netsh int ipv4 show excludedportrange
  protocol=udp`); pick a port outside the listed ranges and use the same port in OBS.

The receiver accepts any MJPEG resolution, including an already-cropped stream. Use
`Decode scale = 1/1` when the stream is already ≤320 px wide.

`Source = Local screen` captures PC2's primary monitor with BitBlt instead, for
testing without OBS. The screen outline is only drawn in that mode.

## MAKCU

Open **Makcu**, pick the COM port (`AUTO` probes every enumerated port) and
`4000000` baud (falls back to `115200` automatically), then **Connect**. The status
line shows `Connected: <version>`; `Test move` / `Test click` act on PC1.

- `MB1..MB5` light up live from the `km.buttons` mask stream.
- The button stream must use the framed form (`km.` + mask + CRLF, `km.buttons(1,10)`,
  mode 1/2 on V4 firmware). Bare-byte streams are accepted only for masks below
  `0x20` other than CR/LF: a bare `0x0A`/`0x0D` is indistinguishable from a line
  ending, and guessing would inject phantom buttons.
- `Buttons` binds come from that same stream; without the MAKCU the local mouse
  still picks the button. Keyboard binds are polled with `km.isdown`, whose V4 reply
  is a bare `0`/`1`, falling back to local keys when the link is down.
- If the cable is pulled, the reader detects the failed read, drops the link (status
  `Disconnected`, no latched binds) and the injected left button is released.
- Disconnect and shutdown close the port under the writer lock, after any in-flight
  move, so no command can be written to a recycled handle.
- On shutdown the report stream stops first and an unconditional `km.lock_mx/my(0)`
  pair is written before the engine thread is joined, so a stuck planner cannot
  delay the release.

## UI tabs

The only navigation is the icon rail on the left; the header shows the page name.

| Tab | Contents |
| --- | --- |
| Main | master enable, mode (trigger/aim/both), three HSV presets with live swatches and `Pick` eyedropper, color tolerance (S/V), min pixels, join gaps |
| Monitor | live packets/FPS/age, skipped/incomplete/bad decode counters, aim+trigger targets and centroids, engine loop/detect/binds timing, bot/aim/trigger inputs, MAKCU button mask, received frame and bot view with the orange ABCurves trail |
| Trigger | weapon preset (cooldown/hold), cooldown, hold, random jitter, click count, trigger FOV width/height, test click |
| Aim | sensitivity, resolution preset, hFOV, video coverage, ABCurves model (8/16/32 ms), latency compensation, humanize settle, assist %, target hold, axis lock, deadband/hysteresis, aim FOV size/offset/shape, planner status, assist presets (Chill/Legit/Strong/Blatant) |
| Video | source, bind IP, port, decode scale, Apply/Disconnect, live stats with coverage °, preview with aim+trigger FOV and crosshair, eyedropper |
| Makcu | port/baud, connect, status, live button mask, test move/click |
| Binds | aim, trigger and master toggle rows with Hold/Toggle and capture |

`Monitor` shows two previews side by side: the frame as received and a dimmed bot
view where every pixel matching an enabled HSV range is painted green. The aim FOV
is violet, the trigger FOV is orange, and the detected centroids are marked.

Keyboard bind polling runs on its own thread (`km.isdown` is a blocking serial round
trip), so it no longer stalls the aim loop. The Monitor's `loop`/`detect ms/s`/
`binds ms/s` numbers show where a slow PC spends its time.

Default binds: aim **MB2 hold**, trigger **MB1 hold**, master **MB5 toggle**.
`Insert` hides/shows the menu.

### Assisted aim: native ABCurves planner

CB no longer generates its own S-curve trajectory. The 1.5.1 Windows DLL is loaded
with `LoadLibraryW`/`GetProcAddress` (no import library), the selected embedded
model is loaded once, and each engagement creates a fresh planner +
`SegmentController`. The Renderer is kept alive across engagements and reset with
the engagement seed; a five-point Bezier provides the settle-weight curve shown in
the status, while the native planner supplies the trajectory. The optional axis lock
is governed by actual reports: it is held only while movement is reaching the device,
and never for more than 600 ms continuously.

The planner assumes that everything it generates is executed. CB therefore renders
and executes every committed segment 1:1 and applies the **Assist** strength to the
target observation instead of the output. Scaling rendered reports would desynchronise
the planner's virtual position from the real camera; the next observation would then
fight movement the planner had already accounted for.

- **Model** (Aim tab): 8, 16 (default) or 32 ms. The value selects the learned
  commitment horizon; it does not change the 1 kHz output cadence. A model change
  is deferred until the current engagement ends.
- **Latency compensation** (0–300 ms, default 100): the estimated glass-to-receipt
  delay. A frame is stamped `receipt - latency`, and its measured error is mapped
  into the planner's position at that capture time. Target velocity is not
  predicted: the planner's own generated trajectory supplies the motion between
  capture and receipt.
- **Deadband / hysteresis** (default 1.5 / 4 px): inside the deadband, pursuit is
  paused with an explicit `UNAVAILABLE` observation; it resumes only outside the
  larger hysteresis radius. The committed plan is held inside that ring; the host
  does not re-plan a small residual. The native planner stops a few pixels short,
  and re-planning that residual restarted ABCurves after every settle, which made
  the crosshair hunt left/right around a stationary target.
- **Humanize** (10–250 ms, default 25): settle/hand-over window after the target
  enters the deadband. The planner is told the target is unavailable and queued
  reports are allowed to finish. Pursuit itself is continuous while the target
  remains outside the hysteresis radius.
- **Lock axes** (default off): opt-in `km.lock_mx/my`. It is a safety-governed
  feature, not part of the presets: the lock is acquired only after a report has
  actually been written, drops after 80 ms without injected movement, and is capped
  at 600 ms of continuous ownership (150 ms forced release). A stalled planner can
  therefore never freeze the physical mouse indefinitely. `CB.ini` revision 2
  migrates every older file to lock-off; re-enable the toggle explicitly if you
  really need it.
- **Assist** (0–100%, default 60): scales the target error before it reaches the
  planner. The generated trajectory is executed at full strength. `0` disables
  assisted aim.
- **Target hold** (0–500 ms, default 120): keeps the engagement through a short
  detection gap; releasing the aim bind ends it immediately.

**Presets** (Aim tab, all with axis lock off): **Chill** = 12% assist, 16 ms model,
0 latency, 160 ms settle, 6/12 px band; **Legit** = 35%, 16 ms, 100 ms, 40 ms,
2/6 px (the previous default); **Strong** = 60%, 16 ms, 100 ms, 25 ms, 1.5/4 px
(the new default); **Blatant** = 100%, 16 ms, 100 ms, 10 ms, 0.5/2 px. The active
preset is highlighted; moving any aim slider or toggling **Lock axes** clears the
highlight. A preset is applied immediately except the model, which the engine
defers until the current engagement ends. `aim_max_step` is retained in `CB.ini`
for compatibility but no longer clamps reports; committed samples are executed
1:1.

**Monitor trail**: the bot view draws an orange trail of the crosshair's recent
ABCurves movement. Points come from the signed cumulative totals of reports actually
written to the device, are sampled every 16 ms and large jumps, and fade over 1.4 s.
The whole path is drawn: the aim FOV is a detection region, not a clip rectangle, so
a longer pull no longer appears as disconnected dashes. A stream generation counter
identifies a restart, so a
genuine left/up movement (a negative delta) is not mistaken for a counter wrap. The
newest point stays on the crosshair; old points drift away as the camera moves. The
trail resets when a new engagement starts, so it shows the current engagement rather
than a stale path. In the same view, green is the current target, violet is the aim
FOV and the thin orange rectangle is the trigger box.

One engagement persists while the target stays in the FOV. The planner is not reset
per frame and the Renderer is not rebuilt. Every accepted frame becomes one absolute
target observation: the measured error is added to the planner's own position at the
capture time, and the **Assist** strength is applied to that absolute target relative
to the planner's position at receipt. The planner then carries the target in its own
frame and generates the trajectory; the host neither predicts target velocity nor
adds back reports it has already injected.

The receiver can only timestamp a frame when decoding finishes, which is already
`aim_latency_ms` after the pixels were captured; `AimCaptureMs()` therefore uses
`receipt - latency`, while a frame timestamp that is genuinely older still wins. It
never invents a future time. The planner's staleness window is widened to 350 ms so
the 300 ms latency setting remains valid without accepting arbitrary half-second-old
frames. Segments are requested just in time, one at a time, and only while the
planner's numerical clock has not passed the real session clock. That keeps the
capture-time position inside the retained trajectory history; pre-generating ahead
of real time would discard the position a delayed frame refers to. Every sample of a
committed segment is rendered through `abc_segment_render` and executed, even across
a hand-over, so the planner's virtual position and the physical camera stay aligned.
After hand-over the engagement stays alive while the target is visible but produces
no reports; leaving the hysteresis radius resumes pursuit without resetting the
planner or the Renderer.

The planner seed is fixed to upstream's default `7`. Its low32 value selects a
humanization branch that includes the initial reaction delay; a time-random seed
produced 17–1425 ms delays for the same target, so some engagements appeared dead.
Seed `7` starts in about 100 ms for the 8/16/32 ms models and 8–33 ms observation
cadences.

The target error is converted from decoded video pixels to common angular counts
using the full game viewport width and HFOV plus the number of game pixels covered by
the video width. The projection is nonlinear: a 320 px crop of a 1920 px,
103-degree view is 23.7 degrees wide, not 17.2. Square pixels make the vertical
tangent scale equal to the horizontal one; a yaw-first decomposition gives the two
common-count components. Common counts become native mouse counts with Valorant's
`0.07 × sensitivity` degrees/count. ABCurves uses X-right/Y-up, so Y is negated only
at the final `km.move` boundary. Reports are executed exactly as rendered; there is
no per-report clamp. The legacy `aim_max_step` value is ignored.

The Renderer needs exactly 256 signed int16 native-count reports:
`CB.profile` = 4-byte `CBP1`, uint16 version `1`, uint16 count `256`, then 256
little-endian `(dx,dy)` pairs. A missing or malformed file falls back to a bundled
representative 256-report sample and the Aim tab reports which profile is active.
This sample is a placeholder, not a measurement of the user's mouse; supplying
`CB.profile` from the actual device is recommended.

If the Renderer call fails, CB falls back to Planner Only conversion with a
fractional-count accumulator, so an assist never becomes a hard jump or stops the
engine. The DLL is required for assisted aim; without it the detector, trigger and
UI still start and the Aim tab shows `ABCurves: cannot load abcurves.dll`.

### Detection pipeline

Per frame, detection runs twice: once over the wide aim FOV and once over the small
trigger box (only modes that permit aim/trigger run their pass). Each pass:

1. Builds a boolean HSV mask. `RgbMatchesAny` computes only max/min first and skips
   the hue conversion for dark/desaturated pixels, which is most of a game frame.
2. Optionally dilates the mask with the **Join gaps** radius so fragments of one
   outline become a single component, then finds 8-connected components and picks
   the one whose nearest pixel is closest to the FOV centre. The aim pass uses at
   least a 4 px radius so the head stays attached to the torso at 1080p; the trigger
   pass uses the configured value. The returned centroid, pixel count and bounding
   box use only the original matching pixels. Aim uses the top of that bounding box
   plus 16% of its height, so the chest-centred centroid is never the vertical aim
   target; the trigger still uses detection at the crosshair.
3. Requires `min_pixels` for the chosen component.

The colour tolerance widens S/V so blended outline pixels survive 4:2:0 chroma
subsampling and OBS scaling. The eyedropper samples the most saturated pixel in a
7×7 neighbourhood, so a click near (not exactly on) a thin outline still yields a
useful colour.

Measured on the development machine with a synthetic game-like frame and three ranges
(160/320/480 px), no bridge: **0.30 / 1.02 / 2.28 ms per detect**; with the default
`Join gaps = 2`: **0.40 / 1.49 / 3.02 ms**. The old nearest-pixel detector took
**0.33 / 1.31 / 3.00 ms**. On a much older CPU expect roughly 3–4× those times. A
160×160 aim FOV at 120 fps needs about 0.4 ms per detect (5% of a modern core); a
full 320×320 FOV with the bridge costs about 1.5 ms. If `detect ms/s` is high, drop
OBS to 60 fps or the crop to 160×160 before raising the decode scale.

## Test sender

To verify the video path without PC1/OBS:

```bat
tools\run_sender.bat 127.0.0.1 1234
```

It compiles `tools/fake_sender.cpp`, then streams 1280×720 JPEG frames at ~60 fps
with a moving purple blob. In CB's Video tab you should see ~60 fps, `bad decode`
staying at 0, and the blob moving in the preview.

### Automated video self-test

```bat
tools\run_video_check.bat
```

Runs `VideoReceiver` against the sender on `127.0.0.1:12399` without a GUI and
without elevation. It asserts ~60 fps, `bad decode = 0`, the 1/2 decode scale
(1280×720 → 640×360) and the frame buffer size, then restarts the receiver ten
times under live traffic to cover the UI's `Apply`/`Disconnect` path.

## Verification results

Verified on this machine (hardware validation on PC2 with MAKCU + OBS is still
pending):

- `tests\run.bat`: **2204 checks, 0 failures**.
- Closed-loop full-frame preset sweep (320 px video over the full 1920 px, 103°
  view; 30 px target; capture-age timestamp): **Chill** 171 ms / 0.61 px, **Legit**
  249 ms / 0.22 px, **Strong** 313 ms / 0.22 px, **Blatant** 200 ms / 0.04 px.
- Real-cadence regression (60 Hz frames, 100 ms transport, 1280×720 full-frame 103°
  view, seed 7): **Blatant** on target at 531 / 626 / 357 ms for 30 / 60 / 100 px,
  final error **0.39 / 0.04 / 0.34 px**, first movement in 67–101 ms. **Strong**
  reaches 30 / 100 px at 265 / 337 ms with **0.29 / 0.57 px** final error. The
  corrected camera scale is derived from the aim calibration, so the native-count
  totals match the view.
- Latency-mismatch regression (static 100 px target, closed production path): real
  frame age 30 ms with the preset assuming 100 ms converges in 500 ms with
  **0.25 px** final error and a **299 px** camera path; the opposite mismatch
  (real 100 ms, assumed 0) converges in 274 ms with **2.70 px** and a 274 px path.
  The former used to orbit for 4301 px in the planner simulation.
- Lock safety policy: acquires only after a report is written, releases after 80 ms
  without motion, caps continuous ownership at 600 ms and enforces a 150 ms release.
- Release build: clean, no warnings; `abcurves.dll` and the MSVC runtime DLLs are
  copied to `x64\Release`.
- Diagnostic package: `CB-native-abcurves.zip` (3,605,649 bytes, SHA-256
  `0D044AD0F26C658AAEA2849A8834E7C4A63C8A4C5ED5B0E24519E33332DE1DE3`) contains
  `CB.exe` (1,906,176 bytes, SHA-256
  `BC9EF73F4737D11BEDFA7EF99DE171E6D43CA6CF6A815C74F2FA288305AEC013`),
  `abcurves.dll`, `msvcp140.dll`, `vcruntime140.dll` and `vcruntime140_1.dll`.
- `tools\run_video_check.bat`: **187 frames in 3 s (63 fps), skipped 0, incomplete 0,
  bad decode 0, 640×360**, 10/10 shutdown cycles clean.

Known limitations:

- The HSV ranges do not wrap around hue `0/360`, so an eyedropper pick within
  `tolerance` of red gets a truncated band. The Valorant presets (purple, two
  yellows) are far from the wrap and unaffected.
- The bundled 256-report Renderer profile is a representative sample, not a
  measurement of the user's mouse.
- The capture timestamp is an estimate: the receiver knows only when decode finished,
  so `AimCaptureMs()` subtracts `aim_latency_ms`. If the real glass-to-receipt delay
  differs, the first flick can land short or long. Re-targeting is bounded to 10 Hz
  (immediate only when the output has drained and the camera is still), so a wrong
  estimate no longer drives a per-frame orbit; the settle correction lands the
  crosshair. Measure the delay with OBS/network timing for the best first flick.
- The native DLL is **ABCurves-Lib**, a C++20 port of upstream ABCurves (MIT), not
  the official Python runtime. The port declares numerical parity and verifies its
  own `ABCMODL1` exports; if bit-exact upstream behavior is required, validate it
  offline against the Python runtime on PC1.
- `km.lock_mx/my` still needs hardware verification and is off by default. The
  engine bounds it as described above, but a firmware that ignores the unlock, or
  a hard process kill while locked, can still leave the device locked until it is
  power-cycled. Leave **Lock axes** off unless you specifically need it.
- The native ABCurves planner needs about 100 ms after target acquisition before its
  first movement (seed `7`). This is the model's reaction horizon, not the old fade:
  the settle window never gates the start of a pursuit, and every committed sample is
  executed.
- Below about 0.16° (8 common) of requested target the native planner tends to hold.
  At full assist it can therefore settle a few pixels before the exact centre; the
  preset's deadband/hysteresis ring is the accepted final error, not a host clamp.
- Assist scales the submitted absolute target, not the rendered trajectory. Below
  about 20% the planner's own humanization texture can dominate a very large error,
  which is why the wide-banded **Chill** preset is the only one tuned that low;
  **Strong** and **Blatant** are the decisive presets.
- The 8 ms model has the liveliest texture. The 16 ms model is the default and what
  all four presets use; 8 and 32 ms remain available for custom tuning.
- The Monitor trail is reconstructed from injected reports, not optical flow. Physical
  mouse movement and the video latency can make it drift slightly relative to scene
  features, but it still shows the ABCurves pull and its direction.

## Verification checklist (real hardware)

1. MAKCU on `COMx`: `Connect` shows `Connected: km.<version>`; `Test move` and
   `Test click` move/click the physical cursor on PC1.
2. Bind capture: press MB4 → the row shows `Mouse 4`; press `F` → `Key F`.
3. OBS streaming: Video shows the expected FPS (`60` or `120`), `age < 40 ms`,
   `bad decode` stays 0, and `incomplete` stays at 0 on LAN.
4. Trigger: hold MB1 with a purple/yellow target under the crosshair only → shots at
   the weapon cadence; a target in the wide aim box but outside the orange trigger
   box must not fire.
5. Aim: hold MB2 → the crosshair converges on the blob without overshoot, with the
   Valorant sensitivity and the matching resolution preset. Start on the **Strong**
   preset (16 ms, 100 ms, 1.5/4 px, 25 ms settle, 60% assist). If the pull is too
   weak, try **Blatant**; if it is too obvious, step down to **Legit** or **Chill**.
   **Lock axes** stays off on every preset. If an old `CB.ini` still has it on,
   click **Strong** or turn the toggle off; the governed lock is bounded, but it
   is not needed for the assist to work. `Humanize` only controls the settle window
   and axis release, not the pull strength.
   The Aim tab shows the DLL/model/profile and the number of 1 kHz reports. The
   Monitor bot view draws the orange trail while the assist is moving; it is the
   fastest way to see whether the planner is producing reports. If movement is
   steppy, check `loop` in the Monitor and the video FPS; the output normally
   runs at 1 kHz. If the MAKCU link cannot sustain 1 kHz, every report that became
   due is merged into one device command instead of being discarded, so the total
   displacement is preserved and the crosshair still converges.
6. Deadband: hold MB2 on a stationary target with a noisy outline. The crosshair
   should settle inside the preset's hysteresis ring (Strong: deadband 1.5 px,
   hold up to 4 px) and move only after the error crosses 4 px.
7. Model switch: release MB2, change 16 → 32 ms, then re-engage. The status should
   show the new model; switching during an engagement is deferred until release.
8. Disconnect the MAKCU mid-session → status `Disconnected`, no further injection,
   left button released, axes unlocked.

## Diagnostics: the crosshair does not move

Every build writes `CB-diag.log` next to `CB.exe`. It is truncated at startup,
contains one line per second and stops after 1800 lines (30 minutes), so it cannot
grow without bound. The header records the executable directory and the exact
`CB.ini` that was loaded; each line records the whole aim path:

```text
t=... enabled=1 mode=2 source=1 makcu=1 baud=4000000 frame=1 aim_held=1 found=1
err=42.10,-3.20 engaged=1 pursuing=1 handover=0 deadband=0 weight=1.00
gen=12 sent=12 cmds=12 failed=0 pending=3 dropped=0
acc=4 rej=0 stale=0 order=0 dup=0 obs_pending=0 last_rej=0 age_us=100023
planner_us=16000 status="ABCurves: engaged · model 16 ms"
```

Read it in this order:

| Field | If it is wrong | Meaning |
|---|---|---|
| `enabled` | `0` | Master bot enable is off; a preset alone does not enable it. |
| `aim_held` | `0` while the bind is held | Bind not detected. Mouse binds require a live MAKCU link; keyboard binds fall back to `GetAsyncKeyState`. |
| `source` | `0` while using OBS | The video source is **Local screen**. OBS/UDP is `1`; press **Apply** after changing it. |
| `makcu` | `0` while the device is plugged in | MAKCU link is down; mouse binds and all injection are disabled. |
| `baud` | `115200` when `4000000` was selected | The link fell back. It still works with report merging, but 4 Mbaud is the intended rate. |
| `found` | `0` with the target visible | HSV range, aim FOV box, `min_pixels`, or the wrong video source. |
| `engaged` / `pursuing` | `0` | The target is inside the deadband, the bind was not held, or the planner did not start. |
| `acc` / `rej` | `rej` grows, `acc` stays `0` | Observations are rejected. `stale` means older than 350 ms, `order` means receipt went backward, `dup` means the same capture was sent twice. |
| `gen` | `0` while `engaged=1` | The planner produced no nonzero report; check `status` for the DLL/model error. |
| `sent` | stays `0` while `gen` grows and `failed` grows | The device write failed. The physical link or firmware is the boundary, not ABCurves. |
| `cmds` | below `sent` | The link is slower than 1 kHz, so due reports are merged. The motion is slightly chunkier but the displacement total is exact. |
| `pending` / `dropped` | `dropped` grows | The queue overflowed because the sender stalled for more than 128 ms; the CPU, link, or firmware stopped draining. |
| `age_us` | above `350000` | The latency estimate/capture age exceeds the controller limit. Lower **Latency comp.** or fix the video queue. |

If `found=1`, `aim_held=1`, `enabled=1`, `gen` rises but the physical mouse stays
still, the problem is the MAKCU link or firmware, not ABCurves. If `gen=0`, send the
log and the exact `status` line; that is the planner boundary.
