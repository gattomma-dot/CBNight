# Colorbot 2PC (Valorant) — Design

## Intent

Turn the existing single-PC triggerbot (`CB111`) into a dual-PC colorbot for Valorant:

- **PC1 (gaming)**: OBS streams the game over UDP with the FFmpeg *mjpeg* muxer to
  `udp://<pc2-ip>:1234`. A MAKCU board sits between the physical mouse (USB 3) and PC1
  (USB 1); its control port (USB 2, CH343 serial) is plugged into PC2. Nothing runs on PC1.
- **PC2 (bot)**: this application. Receives the JPEG stream, detects the enemy highlight
  color, and injects mouse input through the MAKCU serial port.

Why 2PC: Valorant's Vanguard runs at kernel level on PC1. All software lives on PC2, and
input reaches the game as HID traffic from the MAKCU board, physically indistinguishable
from the real mouse. The MCU *sums* injected movement with the physical mouse stream.

## Goals

- Receive MJPEG over UDP (bind `0.0.0.0`, port `1234` by default), reassemble JPEG frames,
  decode them, and expose the latest frame to the bot loop.
- Detect any of several HSV color ranges simultaneously (Valorant enemy highlight:
  purple + two yellows by default), restricted to a configurable FOV box around the crosshair.
- **Triggerbot**: click through the MAKCU when the target color is inside the FOV.
- **Aimbot**: move the crosshair toward the detected target with `km.move` relative deltas,
  sensitivity-based pixel→count conversion, smoothing and step limiting.
- Bind aim/trigger/master-toggle to *physical* mouse buttons 1–5 or keyboard keys, read from
  the MAKCU (`km.buttons` mask stream for mouse, `km.isdown` polling for keyboard).
- Persist configuration to `CB.ini` next to the executable.
- Keep a local-screen capture source selectable for testing without PC1.

## Non-goals

- No memory reading, no DMA board support, no screen OCR.
- No absolute `km.moveto` aiming (it fights the physical mouse).
- No scrolling the wheel as a held bind (wheel *click* = MB3 is supported).
- No control of PC1: no relay service, no OBS control, no anti-cheat interaction.

## Anti-goals (failure even if it "works")

- Queuing stale frames instead of dropping them (latency grows silently).
- Injecting when the MAKCU is missing, or leaving buttons locked down.
- Requiring exact OBS configuration to start: a dead/missing stream must degrade, not crash.
- Hardcoding one color range, one weapon timing, or a single PC resolution.

## Constraints

- C++20, MSVC toolset **v143** (the project file declares `v145`, which is not installed;
  it must be changed), x64, Unicode, Win32 + DirectX 11 + vendored ImGui.
- No third-party libraries. Decoding uses **WIC** (`windowscodecs.lib`), sockets use
  `ws2_32.lib`, COM enumeration uses `setupapi.lib`, WIC needs `ole32.lib`.
- Project path contains square brackets (`E:\Colorbot\source_[unknowncheats.me]_\CB111`):
  always quote paths in shells; PowerShell needs `-LiteralPath`.
- All UI strings in English, matching the existing menu.
- Hot paths never sleep more than 1 ms and never block on the network.

## Approaches considered

### JPEG decoding

| Option | Decision |
|---|---|
| **WIC** — built into Windows, JPEG decoder exposes DCT downscaling (1/2–1/8) | **Chosen**: lowest latency (1/2 ≈ 2–4 ms at 1080p), zero dependencies, no build risk |
| stb_image.h | Rejected: full-resolution decode only (~15–25 ms/frame) |
| libjpeg-turbo | Rejected: fastest full decode, but adds vcpkg/prebuilt binaries to the `.vcxproj` |

Fallback inside the chosen approach: if the frame decoder does not expose
`IWICBitmapSourceTransform`, decode at full size and scale with `IWICBitmapScaler`.

### Video container

| Option | Decision |
|---|---|
| **Raw concatenated JPEG datagrams** (OBS muxer `mjpeg`) | **Chosen**: what the user already runs; trivially reassembled by scanning `FFD8…FFD9`; loss corrupts one frame and resyncs on the next SOI |
| MPEG-TS + MJPEG | Rejected: needs a TS demuxer for the same payload |
| MPEG-TS + H.264 | Rejected: B-frame/latency risk, decoder complexity; only worth it for bandwidth |
| Raw video | Rejected: ~500 MB/s at 1080p60, and OBS does not emit it easily |

### How the bot learns the triggers are pressed

| Option | Decision |
|---|---|
| **MAKCU streams** (`km.buttons` raw mask; `km.isdown` for keyboard) | **Chosen**: the physical devices are on PC1, invisible to PC2; raw mode excludes injected clicks |
| Local keyboard/mouse on PC2 (`GetAsyncKeyState`) | Kept as fallback when the MAKCU is disconnected or firmware lacks the streams |
| Menu toggle only | Kept as a mode ("always on") |

### Layout

| Option | Decision |
|---|---|
| Plain POD `Config` + `shared_mutex`, snapshotted by worker threads | **Chosen**: settings are edited rarely, read often |
| `std::atomic` per field (current code) | Rejected: cannot hold strings, preset arrays, or bind structures coherently |

## Architecture

```
OBS (PC1) --UDP mjpeg--> [VideoReceiver thread]  reassemble JPEG (ring, drop old)
                                   |
                                   v  latest JPEG (mutex + seq, depth 1)
                         [Decoder thread]  WIC -> BGRA, decode scale 1/8..1
                                   |
                                   v  latest Frame (shared_ptr, seq)
                         [Engine thread]  ROI detect -> aim/trigger decision
                                   |
                                   v  km.* ASCII commands (mutex)
                         [MAKCU serial, COMx @ 4 Mbaud] --> USB1 --> PC1
                                   ^
                                   |  km.buttons mask stream / km.isdown replies
                         [Serial reader thread]
```

- UI runs on the DX11 thread; it uploads the latest frame into a dynamic texture for the preview.
- UI holds exclusive lock only while writing settings; workers take shared snapshots.

## Decided details

- Video: bind IP `0.0.0.0`, port `1234`, decode scale 1/2 default, 8 MB `SO_RCVBUF`,
  stats (FPS, dropped, ms since last frame, resolution).
- Detection ROI: FOV box centered on the frame (default 160×160 px, offset 0/0),
  square or circle, size 1–720.
- Colors: presets `Purple`, `Yellow`, `Yellow 2`, all enabled by default; tolerance applied
  to S/V of every active preset; eyedropper re-centers a preset on a picked pixel.
- Valorant aim math: degrees per count = `0.07 * sens`; degrees per pixel = `hfov / game_width`;
  presets: 1920×1080 (hFOV 103°), 1440×1080 and 1280×960 stretched 4:3 (hFOV 77.3°),
  1024×768. Closed loop corrects residual error.
- Trigger presets (cooldown ms): Vandal 103, Phantom 91, Spectre 75, Guardian 190, Sheriff 256,
  Operator 1667, Marshal 667, Classic 148, Ghost 148, Odin 83, Ares 77, Custom.
- Binds (hold/toggle each): aim = MB2 hold, trigger = MB1 hold, master toggle = MB5 toggle.
- MAKCU: port picked from enumerated COM list, baud 4 000 000 with 115 200 fallback,
  `km.echo(0)` after connect, `km.buttons(1,10)` mask stream while connected.
- Config file `CB.ini`; defaults written on first run.

## Left to the builder

- Exact widget placement inside the existing theme (keep `Px()` scaling and the current
  rail/tab look).
- Whether the preview renders at 1× or 2× zoom; how the FOV box is drawn over it.
- Wording of status strings and error messages.
- Order of the settings inside each tab beyond the section list agreed in the design.
