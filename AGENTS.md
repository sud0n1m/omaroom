# Agent Notes

Guidelines for AI coding agents working in this repository. For onboarding a new machine (including the split between agent-automated and human-only setup steps), read [docs/SETUP.md](docs/SETUP.md) first.

## Target Environment

- Linux on Wayland (Hyprland / Omarchy), Qt 6.11+ (including `GuiPrivate` and `qt6-wayland`), PipeWire, `wayland` / `wayland-protocols`, C++20 (`g++` or `clang++`), CMake 3.25+, Ninja, and Python 3.11+.

## Build & Test Rules

- **Build and test ONLY through `tools/build.sh`** (`build`, `test`, `install`, `all`). It runs in a memory-capped, idle-priority systemd user scope (falling back to `nice`/`ionice` when systemd is unavailable) with capped parallelism and a shared lock across worktrees so builds do not starve the desktop.
- Do not run unbounded `cmake --build` or `ctest -j` directly against the main build tree. Tune via `OMAROOM_BUILD_JOBS`, `OMAROOM_TEST_JOBS`, `OMAROOM_BUILD_MEM`, and `OMAROOM_BUILD_DIR` if needed.
- Any SDK-linked Qt process or test must run with `QT_NO_GLIB=1` so Qt's GLib dispatcher does not claim the default `GMainContext` needed by the Zoom SDK (`tools/build.sh test` sets this automatically).

## Zoom Meeting SDK & Fake Backend

- The Zoom Meeting SDK for Linux is proprietary and downloaded by the user from Zoom Marketplace into `sdk/` (gitignored) or `ZC_SDK_DIR`. **Never copy or commit SDK headers, libraries, or image assets into git.**
- Keep all SDK usage strictly isolated inside `core/` behind `core/include/zc/` (`ui/` must never include SDK headers). Maintain the fake implementation (`core/src/fake_client.cpp` + `core/src/zoom_stub.cpp`) so the project compiles and passes offline tests both with and without the SDK.
- Official public SDK references:
  - Class reference: <https://marketplacefront.zoom.us/sdk/meeting/linux/>
  - Developer docs: <https://developers.zoom.us/docs/meeting-sdk/linux/>
  - Official MIT samples: `github.com/zoom/meetingsdk-headless-linux-sample` and `github.com/zoom/meetingsdk-linux-raw-recording-sample`

## Secrets & Privacy

- **Never commit, log, or print secrets** (SDK client ID/secret, OAuth client ID, access/refresh tokens, ZAKs, or local-recording join tokens).
- Runtime credentials live in `~/.config/omaroom/credentials.toml` (mode `0600`) and OAuth tokens in `~/.config/omaroom/oauth.json` (mode `0600`), or in `ZC_CLIENT_ID` / `ZC_CLIENT_SECRET` / `ZC_OAUTH_CLIENT_ID` environment variables.
- Agents may check file existence and permissions (`stat`, `ls -la`), but must never read or display credential/token contents.

## UI & Desktop Invariants

- **Single Wayland toplevel:** Keep the entire UI in exactly one Wayland toplevel window. No Qt popups, secondary windows, or floating overlays; render dialogs, pickers, sheets, and menus inline inside the main window.
- **Off-limits paths:** Do not modify `~/.config/hypr` or `~/.config/omarchy` from this repository.

## Documentation

- Record lasting architectural or contract decisions in [docs/DECISIONS.md](docs/DECISIONS.md), and keep [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/SETUP.md](docs/SETUP.md) in sync with code changes.
- Keep documentation free of personal data, real meeting IDs, hardware serials/MAC addresses, and machine-specific paths.
