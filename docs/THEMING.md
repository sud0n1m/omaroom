# Omaroom theming: follow the Omarchy theme (decided 2026-09-25)

Omaroom has no palette of its own. It reads the live Omarchy theme and
re-reads it when the theme changes, so it always matches the bar, the
terminal, and Hyprland borders.

## Sources (all rendered by Omarchy, never edited by us)

- `~/.local/state/omarchy/current/theme/colors.toml`: foundational palette.
  Keys used: `mode`, `background`, `dark_background`, `darker_background`,
  `lighter_background`, `foreground`, `light_foreground`, `bright_foreground`,
  `dark_foreground`, `muted`, `selection`, `accent`, `red`, `green`, `yellow`,
  `blue`, `cyan`, `magenta`, `hyprland_active_border`.
- `~/.local/state/omarchy/current/theme/shell.toml`: per-surface tokens the
  shell uses. Keys used: `[font] base-size`, `[controls] normal-*`,
  `hover-cursor-*`, `[popups] background`, `background-alpha`.
  Values may be a hex color, a role name (`foreground`, `accent`, `urgent`,
  `muted`, `background`), or a Hyprland gradient (`rgba(...) rgba(...) 45deg`);
  for a gradient, color-only consumers take the first stop.
- `~/.local/state/omarchy/current/theme.name`: watched for changes.
- Font: `omarchy font current` (currently "JetBrainsMono Nerd Font"). Use it
  for labels, hints, and chips. Body text may use the same family.

Fallbacks when any file is missing: the built-in dark defaults in the code.

## Live reload

Watch the theme directory and `theme.name` with a QFileSystemWatcher.
`omarchy theme set` replaces the directory wholesale (rm + mv), so re-add
the watch path after each change and debounce ~150 ms before re-reading.
Also install a user hook so a theme switch pokes running instances:
`~/.config/omarchy/hooks/theme-set.d/omaroom` running `pkill -USR1 -x omaroom`
is optional; the watcher alone is sufficient.

## Role mapping

| Omaroom role | Source |
|---|---|
| Window background | `background` |
| Stage (behind tiles) | `dark_background` |
| Tile placeholder / empty tile | `darker_background` |
| Cards, panes, pre-join form | `lighter_background` with 1px border `controls.normal-border` at `normal-border-alpha` |
| Hovered / focused control | `controls.hover-cursor-*` |
| Primary text | `foreground` |
| Secondary text | `light_foreground` |
| Key hints, disabled | `muted` |
| Selection, active tab | `selection` |
| Talking ring, focus ring, active toggle, selected device | `accent` |
| Mic muted chip, Leave, urgent | `red` |
| Mic live chip, permission granted, AI on | `green` |
| Warnings: needs permission, requested, reconnecting | `yellow` |
| Info: AI requested/unavailable, toasts | `cyan` |
| Host / co-host tags | `blue` |
| Raised hand | `magenta` |
| Window focus edge (optional) | first stop of `hyprland_active_border` |

Current Last Horizon values for reference: background #0c0b0c, dark
#090809, darker #060606, lighter #0c0b0c, foreground #FAFCFB, light
#cfd3cd, muted #584e51, selection #584e51, accent #b59790, red #c38b7b,
green #87a9b0, yellow #6B5E73, blue #b59790, cyan #a5a0b6, magenta #c4d8e2.

## Shape

Square corners everywhere (radius 0), matching Omarchy's default Hyprland
`rounding = 0`. Cards, inputs, buttons, tiles, tags and
toasts all use `Theme.radius`, which is 0.
