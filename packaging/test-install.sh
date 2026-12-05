#!/usr/bin/env bash
# Isolated integration test: no app launch, credentials, or live MIME changes.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
prefix="$stage/prefix"
mkdir -p "$prefix/state/omarchy/current/theme" "$prefix/etc/zoom-client" "$prefix/state/omaroom"
printf 'accent = "#123456"\nbackground = "#abcdef"\n' > "$prefix/state/omarchy/current/theme/colors.toml"
printf 'sentinel\n' > "$prefix/etc/zoom-client/credentials.toml"
printf 'sentinel\n' > "$prefix/state/omaroom/keep"
for iteration in 1 2; do
  "$root/packaging/install.sh" --prefix "$prefix" > "$stage/install.log" 2>&1 || { cat "$stage/install.log"; exit 1; }
  test -x "$prefix/bin/omaroom"
  test "$(stat -c %a "$prefix/etc/omarchy/hooks/theme-set.d/omaroom-icon")" = 755
  cmp "$root/ui/omaroom.desktop" "$prefix/share/applications/omaroom.desktop"
  grep -q '#123456' "$prefix/share/icons/hicolor/scalable/apps/omaroom.svg"
  grep -q '#abcdef' "$prefix/share/icons/hicolor/scalable/apps/omaroom.svg"
  for size in 16 32 48 64 128 256 512; do
    test -s "$prefix/share/icons/hicolor/${size}x${size}/apps/omaroom.png"
  done
  test -z "$(find "$prefix" -name '*omazoom*' -print)"
  echo "PASS install $iteration: renamed binary, desktop, themed SVG, seven PNGs, executable hook"
done
# Legacy uninstall fixtures: files and handler registrations must disappear.
for file in bin/omazoom share/applications/omazoom.desktop share/icons/hicolor/scalable/apps/omazoom.svg etc/omarchy/themed/omazoom.svg.tpl etc/omarchy/hooks/theme-set.d/omazoom-icon state/omarchy/current/theme/omazoom.svg; do
  mkdir -p "$(dirname "$prefix/$file")"; touch "$prefix/$file"
done
for size in 16 32 48 64 128 256 512; do touch "$prefix/share/icons/hicolor/${size}x${size}/apps/omazoom.png"; done
printf '[Default Applications]\nx-scheme-handler/zoommtg=omazoom.desktop;Zoom.desktop;\n[Added Associations]\nx-scheme-handler/zoomus=omazoom.desktop;other.desktop;\n' > "$prefix/etc/mimeapps.list"
for iteration in 1 2; do
  "$root/packaging/install.sh" --prefix "$prefix" --uninstall > "$stage/uninstall.log" 2>&1 || { cat "$stage/uninstall.log"; exit 1; }
  test -z "$(find "$prefix/bin" "$prefix/share/icons" "$prefix/etc/omarchy" -type f \( -name '*omaroom*' -o -name '*omazoom*' \) -print)"
  test ! -e "$prefix/share/applications/omaroom.desktop"
  test ! -e "$prefix/share/applications/omazoom.desktop"
  ! grep -q omazoom "$prefix/etc/mimeapps.list"
  grep -q 'Zoom.desktop;' "$prefix/etc/mimeapps.list"
  grep -q 'other.desktop;' "$prefix/etc/mimeapps.list"
  for file in "$prefix/etc/zoom-client/credentials.toml" "$prefix/state/omaroom/keep"; do test "$(cat "$file")" = sentinel; done
  echo "PASS uninstall $iteration: current/legacy artifacts and legacy handlers removed; state preserved"
done
# Validate handler commands without invoking desktop integration on this machine.
mkdir -p "$stage/stubs"
cat > "$stage/stubs/xdg-mime" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >> "$OMAROOM_TEST_MIME_LOG"
STUB
chmod +x "$stage/stubs/xdg-mime"
export OMAROOM_TEST_MIME_LOG="$stage/mime.log"
PATH="$stage/stubs:$PATH" "$root/packaging/install.sh" --prefix "$prefix" --set-handler > "$stage/handler.log" 2>&1
PATH="$stage/stubs:$PATH" "$root/packaging/install.sh" --prefix "$prefix" --uninstall --unset-handler >> "$stage/handler.log" 2>&1
grep -q 'default omaroom.desktop x-scheme-handler/zoommtg' "$stage/mime.log"
grep -q 'default omaroom.desktop x-scheme-handler/zoomus' "$stage/mime.log"
grep -q 'default Zoom.desktop x-scheme-handler/zoommtg' "$stage/mime.log"
grep -q 'default Zoom.desktop x-scheme-handler/zoomus' "$stage/mime.log"
echo 'PASS set/unset handler commands (stubbed); no live installation modified'
