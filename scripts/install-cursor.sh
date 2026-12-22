#!/usr/bin/env bash
# Knit the mouse pointer in the Omarchy theme's colours, and keep it in step
# with every theme switch.
#
#   scripts/install-cursor.sh
#
# Puts the knitting in ~/.local/share/omarchy-sweaters/cursor/, links to it in
# ~/.config/omarchy/hooks/{theme-set,post-boot}.d/, and the pointers themselves
# in ~/.local/share/icons/. scripts/uninstall.sh takes it all away again and
# puts the old pointer back.

set -euo pipefail

case "${1:-}" in
  "") ;;
  -h | --help) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  *) echo "install-cursor.sh: unknown option '$1'" >&2; exit 2 ;;
esac

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
TARGET="${XDG_DATA_HOME:-$HOME/.local/share}/omarchy-sweaters/cursor"
HOOKS="$HOME/.config/omarchy/hooks"

fail() { echo "install-cursor.sh: $*" >&2; exit 1; }
command -v python3 >/dev/null || fail "needs python3"
[[ -d /usr/share/icons/Adwaita/cursors ]] || fail "needs the Adwaita pointers (adwaita-cursors)"

install -Dm755 "$ROOT/scripts/cursor-apply.sh" "$TARGET/apply.sh"
install -Dm755 "$ROOT/scripts/knit-cursors.py" "$TARGET/knit-cursors.py"
bash "$TARGET/apply.sh" --first || fail "could not knit the pointer"
for hook in theme-set post-boot; do
  mkdir -p "$HOOKS/$hook.d"
  ln -sfn "$TARGET/apply.sh" "$HOOKS/$hook.d/omarchy-sweaters-cursor"
done
echo "  in use: the knitted pointer, re-knitted on every theme switch"
