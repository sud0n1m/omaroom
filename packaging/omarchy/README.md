# Omarchy integration

- `omaroom.svg.tpl`: install to `~/.config/omarchy/themed/` so Omarchy renders
  the app icon with each theme's `accent` and `background`.
- `hooks/theme-set.d/omaroom-icon`: install (mode 755) to
  `~/.config/omarchy/hooks/theme-set.d/` to copy the rendered icon into
  `~/.local/share/icons/hicolor` and refresh the cache after a theme switch.
The shipped `ui/assets/omaroom.svg` is the Last Horizon rendering of the same template.

Run `packaging/install.sh` from any directory to build/reuse `build/` and install
under `~/.local`. Requires CMake, Ninja, Python 3.11+ (TOML parsing), and the
build dependencies listed in the root README. `rsvg-convert` (librsvg) renders
PNG variants; without it the themed SVG and bundled PNGs are installed.
`update-desktop-database` (desktop-file-utils) refreshes desktop metadata.
SDK detection checks `ZC_SDK_DIR`, then this checkout's `sdk/`, then the main
checkout's `sdk/` for a Git worktree. Keep the SDK and build runtime links in
place after installing. No SDK files are copied into the install prefix.

`--uninstall` removes the named Omaroom binary, desktop entry, icons,
rendered current-theme icon, template and hook. It preserves credentials,
application state, other icons, shared caches and directories. Repeating either
operation is safe. Install and uninstall also remove legacy product artifacts
and obsolete handler registrations; uninstall removes Omaroom registrations
as well, preserving other applications. `--set-handler` opts into
both Zoom URL schemes; `--unset-handler` hands both back to `Zoom.desktop`
(the native Zoom client must be installed). These flags print and execute the
`xdg-mime default` commands; otherwise commands are only printed as guidance.

`--prefix /absolute/path` isolates binaries, icons, theme integration (`etc/`
and `state/`) and MIME configuration under that prefix. This is the supported
way to verify packaging without changing the live installation.
