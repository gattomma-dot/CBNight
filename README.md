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
smoke test, five-point fade, deadband/hysteresis, latency and camera-motion
compensation, and the 1 kHz report scheduler). The last run: **809 checks,
0 failures**.

## Configuration

`CB.ini` is written next to `CB.exe` on exit and loaded on start. Defaults are tuned
for Valorant: sensitivity `0.40`, hFOV `103°` at 1920 px, video coverage `0` (full
game width), aim FOV `160 × 160`, trigger FOV `32 × 32` (centred on the crosshair),
trigger cooldown `103 ms` (Vandal), tolerance `12`, minimum `3` pixels, detection
gap `2`, decode scale `1/2`. All three color presets (purple, yellow, yellow 2) are
enabled and matched simultaneously.

`Tolerance` widens the saturation/value bounds of every preset (not the hue band).
A value around `20–30` recovers the blended outline edges left by JPEG 4:2:0 chroma
subsampling and OBS scaling; `0` keeps the raw preset ranges.

Assisted aim defaults: ABCurves **16 ms** model, **100 ms** latency compensation,
**2 px** deadband / **6 px** hysteresis, **40 ms** humanize fade, **35%** assist,
**80 ms** target hold, physical axes locked while assistance is active. These are
the `aim_model_ms`, `aim_latency_ms`, `aim_deadband_px`, `aim_hysteresis_px`,
`aim_humanize_ms`, `aim_assist_pct`, `aim_hold_ms` and `aim_lock_mouse` keys in
`CB.ini`; the Aim tab exposes the same values.

`Join gaps` (Main tab) bridges small holes in a thin outline before the pixels are
grouped into components. The value is a radius in decoded video pixels: `2` (the
default) joins two fragments separated by up to about 4 px, `4` by up to 8 px. It is
the useful idea from the Python 2PC reference's `cv2.dilate(5)`, but the dilation is
used only for grouping: centroid, pixel count and bounding box are computed on the
original matches, so the halo cannot inflate the target or the trigger. Raise it to
`3–5` if the outline flickers; lower it if two nearby enemies merge into one target.
`0` disables the bridge.

The aim and trigger use **separate FOV boxes**:

- **Aim FOV** (Aim tab): the wide search area for the aimbot, with offsets and
  square/circle shape.
- **Trigger FOV** (Trigger tab): a small box always centred on the crosshair. The
  trigger only fires when a matching cluster is inside this box, even if the wide
  aim FOV sees another target.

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

- **A 160×160 stream is a ~7° window**, not the whole screen. If the OBS crop is
  `128×128` game pixels, enemies outside that small centre square are simply not in
  the video, so no detector can find them. Use a `320×320` game crop for a usable
  field of view.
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

## UI tabs

The only navigation is the icon rail on the left; the header shows the page name.

| Tab | Contents |
| --- | --- |
| Main | master enable, mode (trigger/aim/both), three HSV presets with live swatches and `Pick` eyedropper, color tolerance (S/V), min pixels, join gaps |
| Monitor | live packets/FPS/age, skipped/incomplete/bad decode counters, aim+trigger targets and centroids, engine loop/detect/binds timing, bot/aim/trigger inputs, MAKCU button mask, received frame and bot view |
| Trigger | weapon preset (cooldown/hold), cooldown, hold, random jitter, click count, trigger FOV width/height, test click |
| Aim | sensitivity, resolution preset, hFOV, video coverage, max step, ABCurves model (8/16/32 ms), latency compensation, humanize fade, assist %, target hold, axis lock, deadband/hysteresis, aim FOV size/offset/shape, planner status |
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
the engagement seed; a five-point Bezier only scales the **assistance weight** while
the native planner supplies the trajectory.

- **Model** (Aim tab): 8, 16 (default) or 32 ms. The value selects the learned
  commitment horizon; it does not change the 1 kHz output cadence. A model change
  is deferred until the current engagement ends.
- **Latency compensation** (0–300 ms, default 100): target motion is estimated from
  consecutive frames and projected forward by this amount. Known injected movement
  is added back before estimating velocity, so the assist's own camera motion is
  not mistaken for a moving target.
- **Deadband / hysteresis** (default 2 / 6 px): inside the deadband, pursuit is
  paused with an explicit `UNAVAILABLE` observation; it resumes only outside the
  larger hysteresis radius. This suppresses detector jitter around the crosshair.
- **Humanize** (10–250 ms, default 40): the assist weight fades from 1 to 0 over the
  engagement. `km.lock_mx/my` is held while the weight is nonzero and released when
  the fade completes, so manual input returns.
- **Assist** (0–100%, default 35): overall multiplier applied to the Renderer's
  native reports. `0` disables assisted aim.
- **Target hold** (0–500 ms, default 80): keeps the engagement through a short
  detection gap; releasing the aim bind ends it immediately.

One engagement persists while the target stays in the FOV. The planner is not reset
per frame and the Renderer is not rebuilt; committed segments are requested just in
time, one at a time, which preserves the relative-origin window required by
`ABC_TARGET_RELATIVE`. Frames are re-based onto the controller's own virtual clock:
pulling a segment advances that clock by up to one model horizon, so a raw wall-clock
timestamp from the next frame can be older than the controller and would be rejected
as stale (or, if ahead, keep the observation pending for that whole gap). Treating
each fresh frame as current on the planner clock avoids both; the real
capture-to-execution latency is carried by the pixel-space predictor above. After the
fade completes, the engagement stays alive while the target is visible, but no
further observations are submitted until the bind is released or the target is lost.

The target error is converted from decoded video pixels to common angular counts
with a crop-aware horizontal FOV and a yaw-first perspective decomposition; vertical
FOV is derived from the frame aspect. Common counts become native mouse counts with
Valorant's `0.07 × sensitivity` degrees/count. ABCurves uses X-right/Y-up, so Y is
negated only at the final `km.move` boundary. `aim_max_step` clamps each axis of each
1 ms report.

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
   the one whose nearest pixel is closest to the FOV centre. The returned centroid,
   pixel count and bounding box use only the original matching pixels.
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

Verified on this machine (PC2 + MAKCU + OBS hardware validation is still pending;
`CB.exe` was deliberately not run on the development/OBS PC):

- `tests\run.bat`: **809 checks, 0 failures**.
- Release build: clean, no warnings; `abcurves.dll` and the MSVC runtime DLLs are
  copied to `x64\Release`.
- `tools\run_video_check.bat`: **187 frames in 3 s (63 fps), skipped 0, incomplete 0,
  bad decode 0, 640×360**, 10/10 shutdown cycles clean.

Known limitations:

- The HSV ranges do not wrap around hue `0/360`, so an eyedropper pick within
  `tolerance` of red gets a truncated band. The Valorant presets (purple, two
  yellows) are far from the wrap and unaffected.
- The bundled 256-report Renderer profile is a representative sample, not a
  measurement of the user's mouse.
- `km.lock_mx/my` still needs hardware verification; set `Lock axes` off if the
  lock interacts badly with the injected moves.
- The 1.5.1 embedded models return only HOLDING when the planner is created with an
  empty history prefix. CB supplies a small zero-net 160-sample movement prefix; this
  is an implementation workaround, not a replacement trajectory.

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
   Valorant sensitivity and the matching resolution preset. Start with model `16 ms`,
   latency `100 ms`, deadband `2`, hysteresis `6`, humanize `40 ms`, assist `35%`.
   If the pull is too weak, raise `Assist` toward 40–45% or the fade toward 60–80 ms;
   if it overshoots, raise the deadband/hysteresis or lower `Assist`. Keep assist
   below 45% for a natural look. The Aim tab shows the DLL/model/profile and the
   number of 1 kHz reports. If movement is steppy, check `loop` in the Monitor and
   the video FPS; the output itself stays at 1 kHz.
6. Deadband: hold MB2 on a stationary target with a noisy outline. The crosshair
   should stop inside 2 px and move only after the error crosses 6 px.
7. Model switch: release MB2, change 16 → 32 ms, then re-engage. The status should
   show the new model; switching during an engagement is deferred until release.
8. Disconnect the MAKCU mid-session → status `Disconnected`, no further injection,
   left button released, axes unlocked.
