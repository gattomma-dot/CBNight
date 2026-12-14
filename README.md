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

## Build

```powershell
& "D:\Visual Studio Prodotto\MSBuild\Current\Bin\MSBuild.exe" `
  "E:\Colorbot\source_[unknowncheats.me]_\CB111\CB.vcxproj" `
  /p:Configuration=Release /p:Platform=x64 /m /v:m /nologo
```

Output: `source_[unknowncheats.me]_\CB111\x64\Release\CB.exe` (requires elevation,
as the original project did).

## Run

`CB.exe` runs on **PC2**, not on the OBS/game PC. Build it here, then copy
`source_[unknowncheats.me]_\CB111\x64\Release\CB.exe` to PC2 (next to `cb.bat` if
you use the launcher there). `CB.ini` is created next to the executable on PC2.

Double-click `cb.bat` in the repo root (or run it from a terminal). It starts the
built executable; Windows shows the UAC prompt because `CB.exe`'s manifest requests
administrator. No privileges are needed for the script itself. If the executable has
not been built yet, the script prints the build command instead of failing silently.

## Tests

```bat
cmd /c "E:\Colorbot\source_[unknowncheats.me]_\CB111\tests\run.bat"
```

Pure, Windows-free units are covered: HSV presets, JPEG datagram reassembly, config
persistence and validation, Valorant presets/aim math, the FOV detector, the MAKCU
protocol (framed masks including `0x0A`/`0x0D`, V4 result-only `km.isdown` replies,
reply draining) and the aim/trigger decision core. The last run: **120 checks,
0 failures**.

## Configuration

`CB.ini` is written next to `CB.exe` on exit and loaded on start. Defaults are tuned
for Valorant: sensitivity `0.40`, hFOV `103°` at 1920 px, video coverage `0` (full
game width), FOV box `160 × 160`, trigger cooldown `103 ms` (Vandal), tolerance `12`,
minimum `3` pixels, decode scale `1/2`. All three color presets (purple, yellow,
yellow 2) are enabled and matched simultaneously.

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
| Resolution / FPS | the crop size, e.g. `128×128` or `160×160` @ `60` |

When `Output to URL` is selected, the **URL field** is the one used; the recording
path is ignored. Press **Start Recording** to send the stream. The current profile
must point at PC2, not at a stale address: check the URL in the Recording tab.

If OBS sends an already-cropped region, set **Aim → Video covers** to the same crop
in game pixels (e.g. `128`) so the aim math uses the crop's angular span. Without it
a small crop makes the aim about `game_width / crop` times too strong.

In CB, open **Video**, set `Source = UDP video`, `Bind IP = 0.0.0.0` (or the PC2
LAN address), `Port = 1234`, `Decode scale = 1/2`, then **Apply**. The preview shows
the stream with the FOV box and a crosshair overlay; `age` should stay below ~40 ms.

If `Apply` reports a bind error, the message includes the Winsock code:

- `WSA 10048`: another app or a second CB instance owns the port. Only one CB can
  run at a time; close the other window. Check with `netstat -ano | findstr :1234`.
- `WSA 10049`: the bind IP is not assigned to PC2. Use `0.0.0.0` or the address
  shown by `ipconfig`.
- `WSA 10013`: Windows reserved the port (`netsh int ipv4 show excludedportrange
  protocol=udp`); pick a port outside the listed ranges and use the same port in OBS.

The receiver accepts any MJPEG resolution, including an already-cropped stream. The
`Decode scale` then applies to that stream, so use `1/1` if it is already small.
Note that aim math assumes the video covers the full game width: a 160×160 crop sent
from OBS needs the crop factor (see the Monitor tab), while a full 1280×720 frame
works with the current presets.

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
| Main | master enable, mode (trigger/aim/both), three HSV presets with live swatches and `Pick` eyedropper, tolerance, min pixels |
| Monitor | live packets/FPS/age, target pixels and centroid, bot/aim/trigger inputs, MAKCU button mask, received frame and bot view |
| Trigger | weapon preset (cooldown/hold), cooldown, hold, random jitter, click count, test click |
| Aim | sensitivity, resolution preset, hFOV, video coverage (full game or crop), smoothing, max step (counts), segments, FOV box size/offset/shape |
| Video | source, bind IP, port, decode scale, Apply/Disconnect, live stats, preview with FOV + crosshair, eyedropper |
| Makcu | port/baud, connect, status, live button mask, test move/click |
| Binds | aim, trigger and master toggle rows with Hold/Toggle and capture |

`Monitor` shows two previews side by side: the frame as received and a dimmed bot
view where every pixel matching an enabled HSV range is painted green. The FOV
outline and the nearest-cluster detection centroid are drawn on the bot view.

Default binds: aim **MB2 hold**, trigger **MB1 hold**, master **MB5 toggle**.
`Insert` hides/shows the menu.

### Aim math

Valorant turns `0.07 × sensitivity` degrees per mouse count. The pixel offset is
converted using the angular span of the video: for a full frame that span is `hFOV`;
for an OBS crop set **Aim → Video covers** to the number of game pixels across the
video (e.g. `128` for a 128 px crop of a 1920 px game, giving `103 × 128 / 1920°`).
The delta is divided by `smoothing / 100 + 1`, accumulated fractionally, and only
then clamped to `± max step` counts.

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

Verified on this machine (no MAKCU on hand, so the hardware items stay open):

- `tests\run.bat`: **120 checks, 0 failures**.
- Release build: clean, no warnings.
- `tools\run_video_check.bat`: **187 frames in 3 s (63 fps), 0 dropped, 0 bad
  decode, 640×360**, 10/10 shutdown cycles clean.

Known limitation: the HSV ranges do not wrap around hue `0/360`, so an eyedropper
pick within `tolerance` of red gets a truncated band. The Valorant presets (purple,
two yellows) are far from the wrap and unaffected.

## Verification checklist (real hardware)

1. MAKCU on `COMx`: `Connect` shows `Connected: km.<version>`; `Test move` and
   `Test click` move/click the physical cursor on PC1.
2. Bind capture: press MB4 → the row shows `Mouse 4`; press `F` → `Key F`.
3. OBS streaming: Video shows ~60 fps, `age < 40 ms`, `bad decode` stays 0.
4. Trigger: hold MB1 over a purple/yellow target inside the FOV → shots at the
   weapon cadence; nothing when the color is absent.
5. Aim: hold MB2 → the crosshair converges on the blob without overshoot, with the
   Valorant sensitivity and the matching resolution preset.
6. Disconnect the MAKCU mid-session → status `Disconnected`, no further injection,
   left button released.
