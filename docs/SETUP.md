# Setting Up Omaroom from Scratch

This guide covers everything needed to build, test, install, and authenticate **Omaroom** on Linux (Wayland / Hyprland / Omarchy). It is structured for both **humans** and **AI coding agents** onboarding a new machine.

> **Want to explore or develop without Zoom credentials or the proprietary SDK?**
> Skip directly to [Building & Testing WITHOUT the SDK (Fake Mode)](#building--testing-without-the-sdk-fake-mode). Everything compiles and runs offline with `--fake`.

---

## Quick Split: AI Agent vs. Human Responsibilities

If an AI coding agent is setting up Omaroom for a human user, follow this boundary strictly:

| Step | Owner | Notes |
|---|---|---|
| 1. Install system dependencies | **Agent** (or Human) | Use the distro package commands in [System Dependencies](#1-system-dependencies). |
| 2. Create Zoom Marketplace General App | **Human** | Requires interactive Zoom account login and Marketplace web UI. |
| 3. Download Zoom Meeting SDK for Linux & extract to `sdk/` | **Human** | Proprietary download gated by Zoom Marketplace login & EULA. |
| 4. Create `~/.config/omaroom/credentials.toml` (`chmod 600`) | **Human** | **Agents must NEVER read, echo, log, or commit secret values.** Agents may verify directory/file permissions with `stat -c '%a %n'`. |
| 5. Verify `sdk/` layout | **Agent** | Check `sdk/h/zoom_sdk.h`, `sdk/libmeetingsdk.so`, and `sdk/images/*.png` exist. |
| 6. Build, run tests & install via `tools/build.sh` | **Agent** | Always use `tools/build.sh` (never raw `cmake --build` or `ctest -j`). |
| 7. Complete browser OAuth sign-in | **Human** | Interactive Zoom consent in browser; agent can launch `zc-spike --zak-login` if needed. |
| 8. Verify auth & REST checks (`--auth-only`, `--list-meetings`, `--pmi`) | **Agent** (after sign-in) | Read-only checks that never print secrets or join meetings. |

---

## 1. System Dependencies

### Requirements Overview

- **Compiler & build tools:** C++20 compiler (`g++` or `clang++`), `cmake >= 3.25`, `ninja`, `pkgconf`, `python3 >= 3.11` (uses stdlib `tomllib`), `git`
- **Qt 6.11+:** `Qt6Core`, `Qt6Gui`, `Qt6GuiPrivate` (required for R8 plane GPU uploads and Vulkan validation), `Qt6Quick`, `Qt6Qml`, `Qt6ShaderTools`, `Qt6Test`, `Qt6Network`, `Qt6DBus`, plus `qt6-wayland` at runtime
- **Wayland:** `wayland` (`wayland-client` and `wayland-scanner`) and `wayland-protocols` (specifically `staging/ext-idle-notify/ext-idle-notify-v1.xml`)
- **Core media & network:** `pipewire` (`libpipewire-0.3`), `glib2` (`glib-2.0`, `gio-2.0`, `gio-unix-2.0`), `curl` (`libcurl`), `openssl` (`OpenSSL::Crypto`), `libjpeg-turbo` (required at configure time for offline JPEG test vectors)
- **Desktop & portal runtime:** `xdg-utils` (`xdg-open` for OAuth browser, `xdg-mime` for URL handlers), `xdg-desktop-portal` + compositor portal (e.g., `xdg-desktop-portal-hyprland` for Wayland screen sharing), `desktop-file-utils`, `librsvg` (themed icon PNG rendering)

### Arch Linux / Omarchy

```sh
sudo pacman -S --needed \
  base-devel cmake ninja pkgconf git python \
  qt6-base qt6-declarative qt6-shadertools qt6-wayland \
  wayland wayland-protocols \
  pipewire glib2 curl openssl libjpeg-turbo \
  xdg-utils xdg-desktop-portal desktop-file-utils librsvg
```

On Hyprland, also ensure `xdg-desktop-portal-hyprland` is installed for screen sharing.

> **Zoom SDK runtime libraries:** `libmeetingsdk.so` dynamically links against X11/XCB (`libx11`, `libxcb`, `libxfixes`), `mesa` (`libGL`, `libgbm`), `libdrm`, `dbus`, `glib2`, and system Qt 6 libraries. These are already present on a standard Arch/Omarchy desktop.

### Ubuntu / Debian & Fedora Notes

Omaroom requires **Qt 6.11 or newer** (`find_package(Qt6 6.11 REQUIRED ... GuiPrivate)` in `ui/CMakeLists.txt` and `ui/perf-rhi.cmake`). Older LTS distributions ship earlier Qt 6 versions and will require a newer Qt 6.11+ toolchain (e.g., backports or the Qt installer) with private headers enabled.

- **Debian / Ubuntu (with Qt 6.11+ available):**
  ```sh
  sudo apt install \
    build-essential cmake ninja-build pkg-config git python3 \
    qt6-base-dev qt6-base-private-dev qt6-declarative-dev \
    qt6-shadertools-dev qt6-wayland \
    libwayland-dev wayland-protocols \
    libpipewire-0.3-dev libglib2.0-dev libcurl4-openssl-dev \
    libssl-dev libjpeg-turbo8-dev \
    xdg-utils xdg-desktop-portal desktop-file-utils librsvg2-bin
  ```
- **Fedora (with Qt 6.11+ available):**
  ```sh
  sudo dnf install \
    gcc-c++ cmake ninja-build pkgconf-pkg-config git python3 \
    qt6-qtbase-devel qt6-qtbase-private-devel qt6-qtdeclarative-devel \
    qt6-qtshadertools-devel qt6-qtwayland \
    wayland-devel wayland-protocols-devel \
    pipewire-devel glib2-devel libcurl-devel \
    openssl-devel libjpeg-turbo-devel \
    xdg-utils xdg-desktop-portal desktop-file-utils librsvg2-tools
  ```

Verify the Wayland idle protocol XML exists before configuring (`ui/CMakeLists.txt` queries `pkg-config --variable=pkgdatadir wayland-protocols` and falls back to `/usr/share/wayland-protocols`):

```sh
ls "$(pkg-config --variable=pkgdatadir wayland-protocols)/staging/ext-idle-notify/ext-idle-notify-v1.xml"
```

> **Non-Omarchy desktops:** Omarchy theme reading (`~/.local/state/omarchy/current/theme/colors.toml`), `omarchy-toggle-idle`, and XWayland Roam presence degrade gracefully when absent; Omaroom falls back to built-in dark theme defaults.

---

## 2. Zoom Marketplace App Setup (Bring Your Own Credentials)

### Why Each User Creates Their Own App

1. The Zoom Meeting SDK for Linux is proprietary and cannot be redistributed in this repository; each user downloads it directly from Zoom Marketplace.
2. Zoom restricts **unpublished** Meeting SDK apps to authorizing users and joining meetings hosted on **the same Zoom account** (`MeetingFailCode=63` is returned for external accounts unless an app passes Zoom App Review). Creating your own General App lets you host, start, and join meetings on your own Zoom account immediately.

### Step-by-Step Marketplace Configuration

1. Open the [Zoom App Marketplace](https://marketplace.zoom.us/) and sign in to your Zoom account.
2. Click **Develop -> Build App** and choose **General App**.
3. Under **Basic Information**:
   - Choose **User-managed** (or Admin-managed if you also want the optional admin local-recording scope below).
   - Configure OAuth as a **Public Client** (PKCE `S256`).
     > **Important:** Zoom rejects loopback redirect URLs (`http://127.0.0.1:...`) on confidential OAuth clients. Omaroom defaults to PKCE public-client OAuth (no HTTP Basic auth / no `client_secret` on token requests). If your Meeting SDK app uses a confidential client, create a separate Public OAuth client and place its ID in `oauth_client_id`.
   - Set **OAuth Redirect URL** to the exact numeric loopback URL:
     ```
     http://127.0.0.1:47831/oauth/callback
     ```
   - Add the same URL (`http://127.0.0.1:47831/oauth/callback`) to **OAuth Allow List**.
4. Under **Features -> Embed**, enable **Meeting SDK**. This gives you your **Client ID** and **Client Secret** (used locally to sign HS256 Meeting SDK JWTs) and unlocks the Linux Meeting SDK download.
5. Under **Scopes**, add all **5 required scopes** (exact names from `core/src/oauth.cpp`):

   | Scope | Purpose |
   |---|---|
   | `user:read:zak` | Fetch a 5-minute ZAK token (`GET /v2/users/me/zak`) to start owned meetings and perform authenticated joins |
   | `meeting:read:meeting` | Check meeting ownership, status, join URL, and passcode (`GET /v2/meetings/{id}`) |
   | `user:read:user` | Read your Zoom user ID, display name, and Personal Meeting ID (`GET /v2/users/me`) |
   | `meeting:read:list_meetings` | List upcoming meetings on the pre-join screen (`GET /v2/users/me/meetings?type=upcoming&page_size=30`) |
   | `meeting:write:meeting` | Create instant meetings (`POST /v2/users/me/meetings`) |

6. **(Optional) Non-host raw video without prompting the host:**
   - The Linux Meeting SDK gates raw video behind host/co-host role or local-recording privilege. To receive raw video automatically in colleagues' meetings on the same Zoom account without requesting permission from the host:
     - Add `meeting:read:local_recording_token` (your own meetings) and/or `meeting:read:local_recording_token:admin` (any meeting on your Zoom account; requires account admin approval) in Marketplace.
     - Ensure hosts have Zoom's **Local recording** setting enabled (requires a paid Zoom account).
     - Launch Omaroom or `zc-spike --zak-login` with `OMAROOM_OAUTH_EXTRA_SCOPES` set so consent requests the extra scope(s):
       ```sh
       OMAROOM_OAUTH_EXTRA_SCOPES="meeting:read:local_recording_token meeting:read:local_recording_token:admin" \
         ./build/tools/zc-spike --zak-login
       ```
     - Omaroom never requests these scopes unless `OMAROOM_OAUTH_EXTRA_SCOPES` is set, so standard sign-in works without them.

---

## 3. Credentials File & Local Storage Paths

Never place credentials or tokens inside the git repository.

### Creating `~/.config/omaroom/credentials.toml`

Create the directory with mode `0700` and the credentials file with mode `0600`:

```sh
mkdir -p ~/.config/omaroom
chmod 700 ~/.config/omaroom
install -m 600 /dev/null ~/.config/omaroom/credentials.toml
```

Edit `~/.config/omaroom/credentials.toml` with your values:

```toml
# Zoom Meeting SDK credentials (used to sign local HS256 SDK JWTs)
client_id = "YOUR_MEETING_SDK_CLIENT_ID"
client_secret = "YOUR_MEETING_SDK_CLIENT_SECRET"

# Optional: Public PKCE OAuth client ID if separate from Meeting SDK client_id.
# Omit this line if your General App is already a public client using client_id.
oauth_client_id = "YOUR_PUBLIC_OAUTH_CLIENT_ID"
```

**Strict parser rules (`core/src/auth.cpp`):**
- Only `client_id`, `client_secret`, and `oauth_client_id` are valid keys (unknown or duplicate keys throw an error).
- Every value **must** be a single- or double-quoted string (`"..."` or `'...'`).
- Blank lines and `#` comments are allowed.

### Environment Variable Overrides

Environment variables override values from `credentials.toml`:

- `ZC_CLIENT_ID` — overrides `client_id`
- `ZC_CLIENT_SECRET` — overrides `client_secret`
- `ZC_OAUTH_CLIENT_ID` — overrides `oauth_client_id`

### Config, Token, Log & State Locations

| Path | Permissions | Purpose |
|---|---|---|
| `~/.config/omaroom/credentials.toml` | `0600` | Meeting SDK & OAuth client credentials |
| `~/.config/omaroom/oauth.json` (+ `.lock`) | `0600` (enforced by `fstat`) | Cached OAuth access & refresh tokens (bound to `client_id`; auto-refreshes within 60 s of expiry, on suspend/clock jump, or on HTTP 401) |
| `~/.config/omaroom/settings.ini` | user | Persisted UI & media settings (`QSettings` INI) |
| `~/.local/state/omaroom/logs/` | `0700` / `0600` | Timestamped session logs (`omaroom-YYYYMMDD-HHMMSS.log`, `latest` symlink, retained 30 days) |
| `~/.local/state/omaroom/upcoming.json` | `0600` | Cached upcoming meetings list shown immediately on launch |
| `~/.zoomsdk/omaroom/` | `0700` | Zoom Meeting SDK internal runtime data (`sdkPathPostfix`) |

> Legacy compatibility: if `~/.config/omaroom/{credentials.toml,oauth.json}` does not exist, Omaroom falls back per-file to `~/.config/zoom-client/`. New setups should always use `~/.config/omaroom/`.

---

## 4. Download & Extract the Zoom Meeting SDK for Linux

1. In your Zoom Marketplace General App, go to **Features -> Embed -> Meeting SDK** and download **Meeting SDK for Linux (`x86_64`)**.
   - Tested with **Zoom Meeting SDK for Linux 7.1.5 (`x86_64`)**.
2. Extract the archive directly into `sdk/` inside the repository root (gitignored), or into any stable absolute directory and export `ZC_SDK_DIR=/absolute/path/to/sdk`.

### Expected `sdk/` Directory Layout

Verify that headers and libraries sit directly under `sdk/` (no extra nested version folder):

```text
sdk/
├── h/
│   ├── zoom_sdk.h
│   ├── zoom_sdk_def.h
│   ├── zoom_sdk_raw_data_def.h
│   ├── auth_service_interface.h
│   ├── meeting_service_interface.h
│   ├── setting_service_interface.h
│   ├── meeting_service_components/
│   └── rawdata/
├── images/
│   ├── Avatar_Default.png
│   ├── people_avatar_big.png
│   ├── avatar_h323.png
│   ├── avatar_phone.png
│   └── avatar_phone_inmeeting_talking.png
├── libmeetingsdk.so
├── libcml.so
├── libmpg123.so
├── json/
├── qt_libs/
└── ...
```

Quick verification command (safe for AI agents):

```sh
test -f sdk/h/zoom_sdk.h && test -f sdk/libmeetingsdk.so && test -f sdk/images/Avatar_Default.png && echo "SDK layout OK"
```

### How CMake Handles `libmeetingsdk.so.1` & RPATH

Zoom's Linux SDK archive ships `libmeetingsdk.so` with an ELF `SONAME` of `libmeetingsdk.so.1`, but omits the `libmeetingsdk.so.1` symlink itself. To keep `sdk/` untouched and read-only:

- When CMake detects `${ZC_SDK_DIR}/h/zoom_sdk.h`, it creates `build/core/sdk-runtime/` containing symlinks to every entry in `sdk/` plus `libmeetingsdk.so.1 -> ${ZC_SDK_DIR}/libmeetingsdk.so`.
- CMake embeds the RPATH `-Wl,--disable-new-dtags -Wl,-rpath,${ZC_SDK_DIR}:${ZC_SDK_RUNTIME}` into linked binaries so **no `LD_LIBRARY_PATH` is required**.
- **Important RPATH caveats:**
  - **`packaging/install.sh` (`~/.local/bin/omaroom`):** Uses the build-tree RPATH. **Keep both `sdk/` and `build/core/sdk-runtime/` in place** after installing. If you move the repository or remove `build/`, re-run `tools/build.sh install`.
  - **`packaging/arch/PKGBUILD` (`/usr/bin/omaroom`):** Sets `CMAKE_INSTALL_RPATH=/usr/lib/omaroom` and installs `/usr/lib/omaroom/libmeetingsdk.so.1 -> $ZC_SDK_DIR/libmeetingsdk.so`. The temporary build directory can be deleted, but `$ZC_SDK_DIR` must stay at its stable absolute path.

---

## 5. Build, Test & Install

**Always build and test through `tools/build.sh`.** Unbounded `cmake --build` / `ctest -j` on C++/Qt can exhaust memory and starve a Wayland desktop. `tools/build.sh` runs in a memory-capped, idle-priority systemd user scope (falling back to `nice`/`ionice` when systemd is unavailable) with a cross-worktree lock.

Available environment tunables:
- `OMAROOM_BUILD_JOBS` (default `6`)
- `OMAROOM_TEST_JOBS` (default `4`)
- `OMAROOM_BUILD_MEM` (default `6G`; `MemoryMax` is `+2G`)
- `OMAROOM_BUILD_DIR` (default `<repo>/build`)
- `OMAROOM_TOOLS_BIN` (optional extra `bin/` directory prepended to `PATH`, e.g. for user-local `cmake`/`ninja`)
- `ZC_SDK_DIR` (default `<repo>/sdk`, or the main checkout's `sdk/` in a git worktree)

### Building & Testing WITH the SDK

```sh
# Configure (if needed) and build with the SDK in sdk/ (or $ZC_SDK_DIR)
tools/build.sh build

# Build and run the full CTest suite (sets QT_NO_GLIB=1 automatically)
tools/build.sh test

# Build and install into ~/.local/bin/omaroom + desktop entry + Omarchy icon hook
tools/build.sh install

# Or run build + test + install together
tools/build.sh all
```

Optional desktop URL handler & packaging flags (`packaging/install.sh`):

```sh
# Register Omaroom as the handler for zoommtg:// and zoomus:// links
./packaging/install.sh --set-handler

# Restore native Zoom (Zoom.desktop) as the URL handler
./packaging/install.sh --unset-handler

# Test an isolated staging install without touching ~/.local or ~/.config
./packaging/install.sh --prefix /tmp/omaroom-stage

# Uninstall binaries, desktop entry, icons & hook (preserves credentials and state)
./packaging/install.sh --uninstall
```

Ensure `~/.local/bin` is on your `PATH`.

### Optional: Local Arch Linux Package (`PKGBUILD`)

For a `/usr` install managed by `pacman` (local use only; never redistribute the SDK):

```sh
cd packaging/arch
export OMAROOM_SOURCE_DIR=/absolute/path/to/omaroom
export ZC_SDK_DIR=/absolute/path/to/omaroom/sdk
makepkg -si
```

See [packaging/arch/README.md](../packaging/arch/README.md) and [packaging/omarchy/README.md](../packaging/omarchy/README.md) for packaging details.

### Building & Testing WITHOUT the SDK (Fake Mode)

If `sdk/` is not present (or `ZC_SDK_DIR` points to an empty directory), CMake sets `ZC_HAVE_ZOOM_SDK=OFF` and compiles `core/src/zoom_stub.cpp` + `core/src/fake_client.cpp`.

```sh
# Build and run all offline core + UI tests without the SDK or credentials
tools/build.sh test

# Launch the full single-window UI with synthetic participants and color-bar video
./build/ui/omaroom --fake

# Launch and join the synthetic meeting immediately
./build/ui/omaroom --fake --auto-join

# Exercise specific edge-case scenarios
./build/ui/omaroom --fake --fake-scenario nonhost
./build/ui/omaroom --fake --fake-scenario reconnect

# Synthetic CLI checks
./build/tools/zc-spike --fake --list-meetings
./build/tools/zc-spike --fake --pmi
```

Available `--fake-scenario` values: `reconnect`, `reconnect-fail`, `waiting`, `locked`, `devices`, `nonhost`, `share-audio-failure`.

> Note: `packaging/install.sh` and `packaging/arch/PKGBUILD` require the real SDK and intentionally refuse stub-only installs.

---

## 6. First-Time Sign-In & Verification

### Option A: Sign in via the GUI

1. Launch `omaroom` (or `./build/ui/omaroom`).
2. Click **Sign in** (or press `Alt+I`).
3. Your browser opens Zoom's OAuth consent screen. Approve the requested scopes.
4. The browser redirects to `http://127.0.0.1:47831/oauth/callback` and displays *"Omaroom received your authorization. You may close this tab."*
5. Tokens are saved atomically to `~/.config/omaroom/oauth.json` (`0600`), and your upcoming meetings appear on the pre-join screen.

### Option B: Sign in & Verify via `zc-spike` CLI

```sh
# 1. Run browser OAuth sign-in (also prints the URL and writes build/spike/oauth-authorize-url.txt)
./build/tools/zc-spike --zak-login

# 2. Verify Meeting SDK JWT authentication without joining any meeting
QT_NO_GLIB=1 ./build/tools/zc-spike --auth-only --seconds 30

# 3. Verify OAuth REST endpoints (read-only)
./build/tools/zc-spike --list-meetings
./build/tools/zc-spike --pmi
```

Expected results:
- `--auth-only` exits `0` after reporting `AUTHRET_SUCCESS` (`SDKError=0`).
- `--list-meetings` prints upcoming meetings (exit `2` means missing scope / re-consent needed).
- `--pmi` prints your Personal Meeting ID without creating or joining a meeting.

---

## 7. Troubleshooting

### Zoom Error Code `4711` / "Invalid access token, does not contain scopes"
- **Cause:** One or more of the 5 required scopes (`user:read:zak`, `meeting:read:meeting`, `user:read:user`, `meeting:read:list_meetings`, `meeting:write:meeting`) was missing when you last consented.
- **Fix:** Confirm all 5 scopes are enabled in your Zoom Marketplace General App, then sign in again via GUI **Sign in** or `./build/tools/zc-spike --zak-login`.

### `MeetingFailCode=63` ("This meeting is on another Zoom account")
- **Cause:** Zoom blocks **unpublished** Meeting SDK General Apps from joining meetings hosted outside the app owner's Zoom account.
- **Fix:** Use Omaroom with meetings hosted on your own Zoom account, or submit your Marketplace app through Zoom App Review for external meeting access.

### Loopback Redirect Rejected During Browser OAuth
- **Cause:** Zoom rejects `http://127.0.0.1:47831/oauth/callback` on confidential OAuth clients, or the redirect URL does not match the allow list.
- **Fix:**
  1. Ensure your OAuth client is configured as a **Public Client** (PKCE) — or set `oauth_client_id` to a Public Client ID in `credentials.toml`.
  2. Add `http://127.0.0.1:47831/oauth/callback` to **both** **OAuth Redirect URL** and **OAuth Allow List** in Marketplace.
  3. Confirm nothing else is listening on `127.0.0.1:47831` (`ss -ltn | grep 47831`).

### `libmeetingsdk.so.1: cannot open shared object file`
- **Cause:** `sdk/` or `build/core/sdk-runtime/` was moved or deleted after installing with `packaging/install.sh`.
- **Fix:** Re-run `tools/build.sh install` from the current checkout path (or check `/usr/lib/omaroom/libmeetingsdk.so.1` if installed via `PKGBUILD`).

### Non-Host Sees "Video needs host permission" / No Remote Video
- **Cause:** The Linux Meeting SDK gates raw video renderers behind host/co-host role or local-recording privilege.
- **Fix:**
  - Click the in-app **Request video** button so the host can approve local recording, OR
  - Have the host promote you to co-host, OR
  - On a paid account where you are an admin, add `meeting:read:local_recording_token:admin`, re-consent with `OMAROOM_OAUTH_EXTRA_SCOPES="meeting:read:local_recording_token:admin"`, and ensure the host has Local Recording enabled.
  - Note: your own camera self-preview works even without host permission via the SDK's camera pre-processor tap.

### Wayland Screen Sharing Picker Does Not Appear or Fails
- **Cause:** `xdg-desktop-portal` or its compositor backend (e.g., `xdg-desktop-portal-hyprland`) or `pipewire` is not running in the user session.
- **Fix:** Check `systemctl --user status pipewire xdg-desktop-portal xdg-desktop-portal-hyprland` and verify `WAYLAND_DISPLAY` and `XDG_CURRENT_DESKTOP` are exported to the user systemd environment.

### SDK Authentication Hangs When Running Tools Manually
- **Cause:** Qt's GLib event dispatcher owns the default `GMainContext` that the Zoom SDK dispatches callbacks on, starving `onAuthenticationReturn`.
- **Fix:** `omaroom` sets `QT_NO_GLIB=1` automatically at startup, and `tools/build.sh test` exports it for CTest. When invoking SDK-linked Qt tools manually, prefix them with `QT_NO_GLIB=1`.

### `credentials.toml` or `oauth.json` Permission / Parse Errors
- **Cause:** Unquoted values or unknown keys in `credentials.toml`, or loose permissions on `oauth.json`.
- **Fix:** Ensure every value in `credentials.toml` is quoted, remove any unknown keys, and lock permissions:
  ```sh
  chmod 700 ~/.config/omaroom
  chmod 600 ~/.config/omaroom/credentials.toml ~/.config/omaroom/oauth.json 2>/dev/null || true
  ```
