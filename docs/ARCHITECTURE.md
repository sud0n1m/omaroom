# Omaroom Architecture & Linux SDK Notes

This document summarizes Omaroom's module structure, threading/rendering pipeline, Wayland integrations, and practical quirks of the **Zoom Meeting SDK for Linux** (tested with SDK **7.1.5 `x86_64`**).

---

## 1. Repository & Layer Boundaries

```text
core/        C++20 static library (zc_core): Zoom SDK adapter, OAuth/JWT, PipeWire audio,
             xdg-desktop-portal screen capture, fake backend. Zero UI dependencies.
ui/          Qt 6.11+ / QML single-window Wayland front end. Never includes SDK headers.
tools/       CLI diagnostics (zc-spike), build wrapper (tools/build.sh), and test harnesses.
packaging/   Local installer (install.sh), Omarchy icon theme hook, and local Arch PKGBUILD.
sdk/         Untracked. Proprietary Zoom Meeting SDK for Linux extracted by the user.
```

### The `core/` <-> `ui/` Contract

- `ui/` links against `zc_core` and includes only public headers in `core/include/zc/` (`client.h`, `frame.h`, `auth.h`, `oauth.h`, `join_plan.h`, `video_source.h`, etc.).
- When `ZC_HAVE_ZOOM_SDK=OFF` (no `sdk/h/zoom_sdk.h`), `zc_core` compiles `core/src/zoom_stub.cpp` alongside `core/src/fake_client.cpp`. The entire UI, `zc-spike --fake`, and offline test suite compile and run with zero SDK or Zoom credentials.
- `core/src/zoom_client.cpp` is the sole Zoom Meeting SDK adapter.

---

## 2. Single-Window Wayland UI & Threading

- **One Wayland toplevel:** `ui/Main.qml` renders all views — pre-join, meeting stage, gallery/speaker view, People/Chat/Settings side panes, leave confirmation, device picker popover, share sheet, and adaptive narrow-bar "More" menu — inside a single `Window`. No Qt popups or floating windows are created, ensuring predictable tiling under Hyprland.
- **GLib event-loop isolation (`QT_NO_GLIB=1`):** The Linux Zoom SDK delivers callbacks on the default `GMainContext`, pumped by `ZoomClient`'s dedicated worker thread. If Qt's GLib event dispatcher ran on the GUI thread, it would claim the default `GMainContext` and starve SDK callbacks such as `onAuthenticationReturn`. `ui/main.cpp` sets `QT_NO_GLIB=1` before instantiating `QGuiApplication`, and `ZoomClient` fails fast if another thread owns that context.
- **Non-blocking network/OAuth:** All OAuth consent, token refresh, ZAK fetching, and Meetings API calls run off the UI thread. Upcoming meetings are cached in `~/.local/state/omaroom/upcoming.json` for instant display on startup and updated asynchronously.
- **Omarchy theming:** `Theme` watches `~/.local/state/omarchy/current/theme/` (`colors.toml`, `shell.toml`, `theme.name`) and live-reloads colors and fonts without restarting (see [THEMING.md](THEMING.md)). Falls back to built-in dark defaults outside Omarchy.

---

## 3. Video Rendering, Presentation Clock & Capacity Budget

### Frame Path (I420 -> GPU R8 Planes)

1. SDK raw video callbacks (and local portal capture threads for self-share preview) deliver I420 frames into `FrameHub` (`ui/framehub.*`), which copies planes into lock-free triple buffers per `(UserId, StreamKind)`.
2. `I420VideoItem` (`ui/yuvvideoitem.*`) uploads the Y, U, and V planes as three `R8` GPU textures via Qt RHI (enabled by default via CMake option `ZC_RHI_PLANES=ON` / `OMAROOM_RHI_PLANES=1`, using `Qt6::GuiPrivate`) and converts YUV -> RGB in a batchable fragment shader (`ui/shaders/i420.frag`).
3. `ui/main.cpp` selects `QSG_RENDER_LOOP=basic` and validates Qt's Vulkan default instance (`QVulkanDefaultInstance`) before window creation, falling back cleanly if Vulkan initialization fails.

### Display-Aligned Presentation Clock

- In large meetings, waking Qt's scene graph whenever any remote stream delivers a frame can trigger a redraw on every vsync.
- `FrameHub` + `PlayoutClock` batch presentation onto display-refresh multiples (`>= 10 Hz`, `<= 30 Hz`, paced to the fastest visible stream) and phase-lock stream deadlines. Set `OMAROOM_PRESENT_FPS=0` to restore per-arrival presentation for debugging.

### Demand-Driven Subscriptions, Gallery Paging & Capacity Budget

- **Visibility & paging:** Gallery view displays up to `media/galleryTiles` per page (default 25; configurable 9/16/25/49; `PgUp`/`PgDn`). Off-page tiles are unsubscribed. When the window is occluded or the user is idle (monitored via the Wayland `ext-idle-notify-v1` protocol and compositor visibility), remote video subscriptions pause automatically.
- **Demand & debounce:** Each visible `I420VideoItem` reports its physical-pixel size; a trailing geometry debounce maps demand to SDK classes (`90p`, `180p`, `360p`, `720p`, `1080p`) and updates existing renderers in place (preserving frames across resizes).
- **Adaptive capacity budget (`zc::VideoCapacity`):** The Linux SDK enforces an undocumented resolution-weighted limit on concurrent raw video subscriptions, failing excess calls with `SDKERR_WRONG_USAGE (2)`. Rather than hardcoding a fixed stream count:
  - `VideoCapacity` starts at **80 units** (`90p=1`, `180p=4`, `360p=16`) with a **32-unit** floor.
  - When a remote stream fails `SDKERR_WRONG_USAGE` twice consecutively while other remote streams are subscribed, `ZoomClient` emits `on_video_capacity_limited`, shrinking the budget by 12 units (at most once per 5 s) while preserving the priority speaker (2.5 s speech hysteresis).
  - Downgrades apply before upgrades so new subscriptions fit; quiet intervals gradually raise both the budget and per-stream ceilings back toward demand.

---

## 4. Audio, Screen Sharing & Desktop Integration

- **Wayland Screen Sharing (`core/src/portal_capture.cpp`):** Uses `org.freedesktop.portal.ScreenCast` over D-Bus and reads PipeWire video buffers, converting to I420 (2x box-downscaling captures wider than 4096 px) and feeding both the SDK's external share source and `FrameHub` directly for self-share preview (`thumbnail`, `full`, or `none`).
- **Application Audio Sharing (`core/src/app_audio_tap.cpp`, `mic_mix_source.cpp`):** Supports tapping PipeWire application audio streams and mixing into outgoing audio during screen sharing.
- **Audio Meters (`core/src/mic_meter.cpp`, `raw_audio_meter.cpp`):**
  - Local mic meter captures from PipeWire independently of SDK mute state, mapping `-50 dBFS`..`-6 dBFS` perceptually and exposing unclipped held peak for `>-3 dBFS` clip warnings.
  - Remote participant meters measure 100 ms per-user raw PCM RMS when raw recording is active, falling back to SDK active-audio indication otherwise.
- **Stay Awake (`ui/stayawake.*`):** Uses `omarchy-toggle-idle` with an owner marker in `~/.local/state/omarchy/indicators/stay-awake` so Omaroom only releases Stay Awake if Omaroom itself turned it on (and clears stale markers after a crash).
- **Roam Presence (`ui/roampresence.*`):** Optional setting that holds a hidden XWayland window (`title="Meeting"`, `class="zoom"`) during active meetings so Roam's Linux meeting detector sets automatic Do Not Disturb.

---

## 5. Zoom Meeting SDK for Linux Quirks (SDK 7.1.5)

Practical details discovered and handled in `core/` and CMake:

1. **Missing `libmeetingsdk.so.1` SONAME symlink:**
   `sdk/libmeetingsdk.so` declares ELF `SONAME` `libmeetingsdk.so.1`, but the Marketplace archive omits that symlink. `core/CMakeLists.txt` keeps `sdk/` read-only, builds `build/core/sdk-runtime/` with symlinks to all SDK entries plus `libmeetingsdk.so.1 -> ${ZC_SDK_DIR}/libmeetingsdk.so`, and propagates `-Wl,--disable-new-dtags -Wl,-rpath,${ZC_SDK_DIR}:${ZC_SDK_RUNTIME}`.
2. **Loose avatar PNGs & `AvatarMgr` Qt resource warnings:**
   During `CleanUPSDK`, the SDK's `AvatarMgr` loads Qt resource URLs (`:/images/Avatar_Default.png`, `people_avatar_big.png`, `avatar_h323.png`, `avatar_phone.png`, `avatar_phone_inmeeting_talking.png`), even though the archive ships them as loose files in `sdk/images/`. `core/CMakeLists.txt` embeds those five files at build time from `${ZC_SDK_DIR}/images` via `qt_add_resources` without copying proprietary assets into git.
3. **SDK data directory (`sdkPathPostfix`):**
   `InitParam.obConfigOpts.sdkPathPostfix` isolates SDK data under `~/.zoomsdk/<lowercase-name>/`. However, the SDK only creates the final directory component — if `~/.zoomsdk` does not already exist, `InitSDK` succeeds while silently writing nothing and later failing. `prepare_sdk_data_dir()` ensures `~/.zoomsdk` exists with mode `0700` before `InitSDK`.
4. **Local-recording permission gate & non-host self preview:**
   On Linux, raw video renderers (`createRenderer`) fail with `SDKERR_NO_PERMISSION (12)` unless the participant is host/co-host or holds local-recording privilege (granted by host or via `JoinParam4WithoutLogin::app_privilege_token` from `GET /v2/meetings/{id}/jointoken/local_recording`). This gate also applies to the self user ID; Omaroom falls back to `IZoomSDKVideoSourceHelper::setPreProcessor` (`SelfPreviewTap`) so non-hosts always see their own camera preview without contending for the V4L2 camera device.
5. **Noise suppression API (`Suppress_BGNoise_Level_None`):**
   `Suppress_BGNoise_Level_None` is rejected at runtime on Linux SDK 7.1.5. Omaroom implements "Off" by enabling original-input audio mode and reports both requested and actual SDK states via `on_noise_suppression`.
6. **Join vs. Start identity parameters:**
   - Hosting an owned meeting uses `IMeetingService::Start` with `SDK_UT_WITHOUT_LOGIN`, `ZoomUserType_APIUSER`, fresh ZAK, and SDK JWT role `1`.
   - Joining (as owner fallback or authenticated participant) uses `IMeetingService::Join` with `JoinParam4WithoutLogin`, `SDK_UT_WITHOUT_LOGIN`, `userZAK`, and `userName` (leaving `customer_key` and `vanityID` empty).
7. **Unpublished Marketplace app boundary:**
   Unpublished General Apps can only join meetings hosted on their own Zoom account; meetings on external accounts return `MeetingFailCode=63`.
