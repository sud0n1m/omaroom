#!/bin/sh
# Regenerate the hicolor PNGs from omaroom.svg, and optionally a preview
# sheet. Needs rsvg-convert; the preview also needs ImageMagick (magick).
#   ui/assets/render-icons.sh [preview.png]
set -eu
here=$(cd "$(dirname "$0")" && pwd)
sizes="16 32 48 64 128 256 512"
# The template is the source of truth; these are the bundled Last Horizon colors.
sed -e 's/{{ accent }}/#b59790/g' -e 's/{{ background }}/#0c0b0c/g' \
  "$here/../../packaging/omarchy/omaroom.svg.tpl" > "$here/omaroom.svg"

for s in $sizes; do
  out="$here/icons/hicolor/${s}x${s}/apps"
  mkdir -p "$out"
  rsvg-convert -w "$s" -h "$s" "$here/omaroom.svg" -o "$out/omaroom.png"
done

[ $# -ge 1 ] || exit 0
preview=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# One row per background: every size at 1:1, then the symbolic glyph at
# 16, 24 and 32 px tinted with that background's foreground.
row() { # name bg fg
  set -- "$1" "$2" "$3"
  files=""
  for s in $sizes; do
    files="$files $here/icons/hicolor/${s}x${s}/apps/omaroom.png"
  done
  for s in 16 24 32; do
    sed "s/currentColor/$3/g" "$here/omaroom-symbolic.svg" > "$tmp/sym.svg"
    rsvg-convert -w "$s" -h "$s" "$tmp/sym.svg" -o "$tmp/sym$s-$1.png"
    files="$files $tmp/sym$s-$1.png"
  done
  # shellcheck disable=SC2086
  magick -background "$2" -bordercolor "$2" $files -border 16 \
    -gravity center +append -extent x560 -border 8 "$tmp/row-$1.png"
}
row dark '#0c0b0c' '#FAFCFB'
row light '#f4f1ec' '#1c191a'
magick "$tmp/row-dark.png" "$tmp/row-light.png" -append "$preview"
