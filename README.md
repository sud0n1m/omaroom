# Omaroom

A lightweight, keyboard-first, single-window native Zoom meeting client for **Linux / Wayland** (designed for **Omarchy** and **Hyprland**), built in C++20 and Qt 6.11/QML on the Zoom Meeting SDK for Linux.

![Omaroom in-meeting gallery view showing four video tiles, active speaker border, live mic status, AI Companion indicator, and single-key bottom controls](docs/screenshots/gallery.png)

## Screenshots

*Captured in offline `--fake` mode using synthetic participants and color-bar streams.*

### Pre-Join & Home

Join by meeting ID or Zoom link, check live microphone levels and test speakers inline, or sign in via OAuth to view upcoming meetings and host calls.

![Omaroom home and pre-join screen with join form, inline microphone meter, speaker test, and OAuth sign-in card](docs/screenshots/home.png)

### Single-Window Inline Drawers

People, Chat, and Audio settings dock inline inside the single Wayland toplevel window—reflowing the video stage cleanly for tiling compositors without spawning popups or secondary windows.

![Omaroom in-meeting view with the inline People drawer open showing meeting details, AI Companion status, per-participant audio meters, host badge, and raised hand](docs/screenshots/people.png)

## Features

- **Single Wayland toplevel:** Exactly one window — no popups, floating overlays, or stray dialogs for tiling compositors to misplace. Settings, People, Chat, device pickers, share sheets, and adaptive narrow-bar menus all render inline.
- **Keyboard-driven UX:** Fast single-key meeting controls (`M` mute, `V` camera, `S` share, `O` audio-only for this call, `G` gallery/speaker, `P` people, `C` chat, `H` raise hand, `A` AI Companion, `D` audio devices, `,` settings, `PgUp`/`PgDn` gallery pages, `Escape` leave/cancel).
- **Host-first OAuth & ZAK workflow:** Sign in via Zoom public-client PKCE OAuth to list upcoming meetings, start your Personal Meeting ID (`Alt+P`), create an instant meeting (`Alt+N`), admit waiting-room guests, copy invite links (`L`), and start Zoom AI Companion smart summaries when hosting.
- **Fast native video rendering:** Receives raw I420 frames and uploads Y/U/V as three GPU `R8` textures via Qt RHI, with display-aligned presentation ticks, gallery paging, Wayland occlusion/idle pause (`ext-idle-notify-v1`), and an adaptive raw video capacity budget.
- **Wayland screen sharing & PipeWire audio:** Screen sharing via `xdg-desktop-portal` + PipeWire with live self-share preview, optional PipeWire application-audio capture, and mute-independent perceptual mic level meters with clip detection.
- **Omarchy integration (gracefully optional):** Live-reloads colors, fonts, and themed icons from Omarchy's active theme ([docs/THEMING.md](docs/THEMING.md)), manages Stay Awake during calls via `omarchy-toggle-idle`, and optionally exposes a hidden XWayland marker window for Roam meeting Do-Not-Disturb detection.
- **Offline `--fake` backend:** Build, test, and run the entire UI with synthetic participants and color-bar streams — no Zoom credentials or proprietary SDK required.

## Before You Start

- **Bring your own Zoom Marketplace app & SDK:** Zoom's Linux Meeting SDK is proprietary and is **not** included in this repository. Each user creates a Zoom Marketplace General App and downloads the Linux SDK directly from Zoom (tested with **SDK 7.1.5 `x86_64`**).
- **Unpublished app scope:** Zoom restricts unpublished Marketplace apps to meetings hosted on the app owner's own Zoom account (`MeetingFailCode=63` otherwise).
- **Non-host remote video:** The Linux Meeting SDK gates raw video behind host/co-host role or local-recording privilege. Self camera preview works for non-hosts automatically; remote video requires host permission, co-host role, or the optional `meeting:read:local_recording_token:admin` scope.

See **[docs/SETUP.md](docs/SETUP.md)** for the complete, step-by-step setup guide for both humans and AI coding agents.

## Quickstart

1. **Install dependencies** (Arch / Omarchy — see [docs/SETUP.md](docs/SETUP.md#1-system-dependencies) for Ubuntu/Fedora notes):
   ```sh
   sudo pacman -S --needed \
     base-devel cmake ninja pkgconf git python \
     qt6-base qt6-declarative qt6-shadertools qt6-wayland \
     wayland wayland-protocols \
     pipewire glib2 curl openssl libjpeg-turbo \
     xdg-utils xdg-desktop-portal desktop-file-utils librsvg
   ```
2. **Create a Zoom Marketplace General App** with Meeting SDK enabled, Public PKCE OAuth redirect `http://127.0.0.1:47831/oauth/callback`, and the 5 required scopes (full walkthrough in [docs/SETUP.md](docs/SETUP.md#2-zoom-marketplace-app-setup-bring-your-own-credentials)).
3. **Save credentials privately** in `~/.config/omaroom/credentials.toml` (`chmod 600`):
   ```toml
   client_id = "YOUR_MEETING_SDK_CLIENT_ID"
   client_secret = "YOUR_MEETING_SDK_CLIENT_SECRET"
   oauth_client_id = "YOUR_PUBLIC_OAUTH_CLIENT_ID"
   ```
4. **Extract the Zoom Meeting SDK for Linux** into `sdk/` (so `sdk/h/zoom_sdk.h` and `sdk/libmeetingsdk.so` exist) or set `ZC_SDK_DIR=/absolute/path/to/sdk`.
5. **Build, test, and install** via `tools/build.sh`:
   ```sh
   tools/build.sh all
   ```
   Then launch `omaroom` (ensure `~/.local/bin` is on your `PATH`), click **Sign in** (`Alt+I`), and complete browser consent. Optionally register `zoommtg://` and `zoomus://` links with `./packaging/install.sh --set-handler`.

## Developing Without the SDK (`--fake` Mode)

You can compile, run tests, and explore the full UI without downloading the Zoom SDK or configuring credentials:

```sh
tools/build.sh test
./build/ui/omaroom --fake --auto-join
```

You can also exercise recovery and permission flows with `--fake-scenario` (`nonhost`, `reconnect`, `reconnect-fail`, `waiting`, `locked`, `devices`, `share-audio-failure`), or run synthetic CLI checks with `./build/tools/zc-spike --fake --list-meetings`.

## Repository Layout & Documentation

- `core/` — C++20 Zoom SDK wrapper, OAuth/JWT, PipeWire audio, portal screen capture, and fake backend (no UI dependencies).
- `ui/` — Qt 6.11 / QML single-window Wayland front end.
- `tools/` — Build wrapper (`tools/build.sh`), `zc-spike` CLI diagnostics, and test utilities.
- `packaging/` — Local installer ([packaging/omarchy/README.md](packaging/omarchy/README.md)) and local Arch package ([packaging/arch/README.md](packaging/arch/README.md)).
- `sdk/` — Gitignored directory for the user-downloaded Zoom Meeting SDK for Linux.

Further reading:
- [docs/SETUP.md](docs/SETUP.md) — Complete setup, Zoom Marketplace app, credentials, SDK layout, troubleshooting, and AI agent checklist.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Architecture, threading, video pipeline, Wayland integration, and Linux SDK notes.
- [docs/DECISIONS.md](docs/DECISIONS.md) — Curated architectural and product decisions.
- [docs/THEMING.md](docs/THEMING.md) — Live Omarchy theme role mapping.
- [CONTRIBUTING.md](CONTRIBUTING.md) & [AGENTS.md](AGENTS.md) — Contributor and AI coding agent guidelines.

## License & Legal Notices

- **Omaroom** is licensed under the **MIT License** — see [LICENSE](LICENSE).
- **Third-party code:** Omaroom bundles [PicoJSON](core/vendor/picojson/picojson.h) under the **BSD 2-Clause License** (Copyright 2009–2010 Cybozu Labs, Inc.; Copyright 2011–2014 Kazuho Oku).
- **Disclaimer:** Omaroom is an independent open-source project and is **not** affiliated with, endorsed by, or sponsored by Zoom Video Communications, Inc. "Zoom" and "Zoom Meeting SDK" are trademarks of Zoom Video Communications, Inc. This repository does **not** include or redistribute the proprietary Zoom Meeting SDK for Linux; users download the SDK directly from the Zoom App Marketplace subject to Zoom's applicable license and terms.
