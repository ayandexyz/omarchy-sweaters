#!/usr/bin/env bash
# Knit Omarchy's Papercraft app icons into an icon set of your own and use it.
#
#   scripts/install-icons.sh [--no-switch]
#
# Writes ~/.config/omarchy/icons/knitted/, one knitted template per Papercraft
# icon, and runs `omarchy icons set knitted`. The templates keep the theme's
# colour roles, so Omarchy recolours them on every theme switch. Run it again
# after an Omarchy update to knit icons it has added. scripts/uninstall.sh
# removes the set and puts Papercraft back.

set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SOURCE="${OMARCHY_PATH:-/usr/share/omarchy}/icons/papercraft"
SETS="${XDG_CONFIG_HOME:-$HOME/.config}/omarchy/icons"
TARGET="$SETS/knitted"
MARK=".omarchy-sweaters"   # says the set is ours, for upgrades and uninstall

switch=1
case "${1:-}" in
  "") ;;
  --no-switch) switch=0 ;;
  -h | --help) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  *) echo "install-icons.sh: unknown option '$1'" >&2; exit 2 ;;
esac

for cmd in rsvg-convert magick python3; do
  command -v "$cmd" >/dev/null || { echo "install-icons.sh: needs $cmd" >&2; exit 1; }
done
templates=("$SOURCE"/*.svg.tpl)
[[ -e ${templates[0]} ]] || { echo "install-icons.sh: no icon templates in $SOURCE" >&2; exit 1; }
if [[ -e $TARGET && ! -e $TARGET/$MARK ]]; then
  echo "install-icons.sh: $TARGET exists and is not ours; leaving it" >&2
  exit 1
fi

echo "Knitting ${#templates[@]} icons"
mkdir -p "$SETS"
next=$(mktemp -d "$SETS/.knitted.XXXXXX")
trap 'rm -rf "$next"' EXIT
python3 -I "$ROOT/scripts/knit-icons.py" "$next" "${templates[@]}"
touch "$next/$MARK"
rm -rf "$TARGET"
mv "$next" "$TARGET"
trap - EXIT
echo "  $TARGET/"

if (( switch )); then
  omarchy icons set knitted
  echo "  in use (back to the flat ones: omarchy icons set papercraft)"
fi
