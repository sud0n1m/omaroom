#!/usr/bin/env bash
# Local installation only; no root privileges or SDK redistribution.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
prefix="$HOME/.local"
isolated=false
action=install
handler=
while (($#)); do
  arg=$1; shift
  case "$arg" in
    --prefix) [[ $# -gt 0 && $1 = /* ]] || { echo "--prefix requires an absolute path" >&2; exit 2; }; prefix=$1; shift; isolated=true ;;
    --uninstall) action=uninstall ;;
    --set-handler|--unset-handler)
      [[ -z $handler ]] || { echo 'Choose only one handler flag.' >&2; exit 2; }
      handler=$arg ;;
    -h|--help)
      echo 'Usage: packaging/install.sh [--prefix /absolute/path] [--uninstall] [--set-handler|--unset-handler]'
      echo '--unset-handler restores native Zoom (Zoom.desktop).'
      echo 'ZC_SDK_DIR overrides SDK detection; CMAKE_BUILD_PARALLEL_LEVEL controls jobs.'
      exit 0 ;;
    *) echo "Unknown argument: $arg" >&2; exit 2 ;;
  esac
done
[[ $action != uninstall || $handler != --set-handler ]] || { echo 'Cannot set handler while uninstalling.' >&2; exit 2; }
# Explicit prefixes isolate all integration files and MIME changes.
config=${XDG_CONFIG_HOME:-$HOME/.config}
state=${XDG_STATE_HOME:-$HOME/.local/state}
if $isolated; then
  config="$prefix/etc"; state="$prefix/state"
  export XDG_CONFIG_HOME="$config" XDG_DATA_HOME="$prefix/share" XDG_DATA_DIRS="$prefix/share"
fi
theme="$state/omarchy/current/theme"
template="$config/omarchy/themed/omaroom.svg.tpl"
hook="$config/omarchy/hooks/theme-set.d/omaroom-icon"
icons="$prefix/share/icons/hicolor"
cleanup_legacy() {
  local found=false file
  local files=("$prefix/bin/omazoom" "$prefix/share/applications/omazoom.desktop"
    "$icons/scalable/apps/omazoom.svg" "$icons/scalable/apps/omazoom-symbolic.svg"
    "$config/omarchy/themed/omazoom.svg.tpl" "$config/omarchy/hooks/theme-set.d/omazoom-icon" "$theme/omazoom.svg")
  for size in 16 32 48 64 128 256 512; do files+=("$icons/${size}x${size}/apps/omazoom.png"); done
  for file in "${files[@]}"; do
    if [[ -e $file || -L $file ]]; then rm -- "$file"; found=true; fi
  done
  # Remove obsolete registrations, preserving every other application/default.
  python3 - "$config" "$prefix/share/applications" "$action" <<'PYMIME'
import pathlib, sys
obsolete = {"omazoom.desktop"}
if sys.argv[3] == "uninstall": obsolete.add("omaroom.desktop")
for base in map(pathlib.Path, sys.argv[1:3]):
    for path in base.glob('*mimeapps.list'):
        text = path.read_text()
        lines = []
        for line in text.splitlines(keepends=True):
            if '=' in line and not line.lstrip().startswith(('#', ';')):
                key, values = line.rstrip('\n').split('=', 1)
                entries = values.split(';')
                if obsolete.intersection(entries):
                    line = key + '=' + ';'.join(v for v in entries if v not in obsolete) + '\n'
            lines.append(line)
        updated = ''.join(lines)
        if updated != text:
            path.write_text(updated)
            print('Removed obsolete application handler registration.')
PYMIME
  $found && echo 'Removed legacy Omazoom installation files.'
  return 0
}
refresh() {
  if command -v update-desktop-database >/dev/null; then
    update-desktop-database "$prefix/share/applications"
    echo 'Refreshed user desktop database.'
  else
    echo 'update-desktop-database unavailable; install desktop-file-utils to refresh it.'
  fi
}
if [[ $action == uninstall ]]; then
  cleanup_legacy
  files=("$prefix/bin/omaroom" "$prefix/share/applications/omaroom.desktop"
    "$icons/scalable/apps/omaroom.svg" "$icons/scalable/apps/omaroom-symbolic.svg"
    "$template" "$hook" "$theme/omaroom.svg")
  for size in 16 32 48 64 128 256 512; do files+=("$icons/${size}x${size}/apps/omaroom.png"); done
  for file in "${files[@]}"; do
    if [[ -e $file || -L $file ]]; then rm -- "$file"; echo "Removed $file"; fi
  done
  if command -v gtk-update-icon-cache >/dev/null && [[ -d $icons ]]; then
    gtk-update-icon-cache -q -t "$icons"
  fi
  [[ ! -d $prefix/share/applications ]] || refresh
  echo 'Uninstalled Omaroom; credentials and application state preserved.'
else
  for tool in cmake ninja python3; do
    command -v "$tool" >/dev/null || { echo "Required tool missing: $tool" >&2; exit 1; }
  done
  sdk=${ZC_SDK_DIR:-}
  if [[ -z $sdk ]]; then
    sdk="$root/sdk"
    if [[ ! -f $sdk/h/zoom_sdk.h ]]; then
      common=$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)
      sdk="$(dirname "$common")/sdk"
    fi
  fi
  [[ -f $sdk/h/zoom_sdk.h && -f $sdk/libmeetingsdk.so ]] || {
    echo 'Zoom SDK missing: extract the Linux SDK into sdk/ or set ZC_SDK_DIR.' >&2; exit 1;
  }
  sdk=$(cd -- "$sdk" && pwd)
  echo "Building with SDK: $sdk"
  cmake -S "$root" -B "$root/build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DZC_SDK_DIR="$sdk" -DZC_BUILD_UI=ON
  cmake --build "$root/build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
  cmake --install "$root/build" --prefix "$prefix"
  cleanup_legacy
  install -Dm644 "$root/packaging/omarchy/omaroom.svg.tpl" "$template"
  install -Dm755 "$root/packaging/omarchy/hooks/theme-set.d/omaroom-icon" "$hook"
  if [[ -f $theme/colors.toml ]]; then
    python3 - "$theme/colors.toml" "$template" "$theme/omaroom.svg" <<'PY'
import pathlib, re, sys, tomllib
colors = tomllib.loads(pathlib.Path(sys.argv[1]).read_text())
svg = pathlib.Path(sys.argv[2]).read_text()
for key in ('accent', 'background'):
    value = colors.get(key, '')
    if not isinstance(value, str) or not re.fullmatch(r'#[0-9a-fA-F]{6}', value):
        sys.exit(f'Invalid or missing theme color: {key} (expected #RRGGBB)')
    svg = svg.replace('{{ ' + key + ' }}', value)
pathlib.Path(sys.argv[3]).write_text(svg)
PY
    OMAROOM_ICON_PREFIX="$prefix" OMAROOM_THEME_DIR="$theme" "$hook"
    echo 'Rendered and installed current-theme icon.'
  else
    echo 'No current Omarchy colors.toml; installed bundled icons (hook will update on theme switch).'
  fi
  refresh
  echo "Installed Omaroom to $prefix; installed Omarchy template and executable theme hook."
  echo 'Keep the SDK and build/core/sdk-runtime in place: the installed binary uses them.'
fi
if [[ -n $handler ]]; then
  desktop=omaroom.desktop
  [[ $handler != --unset-handler ]] || desktop=Zoom.desktop
  for scheme in zoommtg zoomus; do
    echo "xdg-mime default $desktop x-scheme-handler/$scheme"
    xdg-mime default "$desktop" "x-scheme-handler/$scheme"
  done
else
  echo 'No new URL handler selected. Opt in with --set-handler; restore native Zoom with --unset-handler.'
  echo 'Commands: xdg-mime default omaroom.desktop x-scheme-handler/{zoommtg,zoomus}'
fi
