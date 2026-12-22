#!/usr/bin/env bash
# Knit the mouse pointer in the current Omarchy theme's colours and use it.
#
# Installed by scripts/install-cursor.sh, and run by Omarchy's theme-set and
# post-boot hooks through links to it. --first takes over from the pointer in
# use, remembering it; without that, a pointer theme the user has since picked
# is left alone. --remove puts the old one back and deletes the knitted ones.
#
# Only folders holding our marker file are ever deleted, and never recursively.
#
# SW_HYPRCTL and SW_GSETTINGS replace `hyprctl` and `gsettings`, for tests.

set -euo pipefail

HERE=$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")
ICONS="${XDG_DATA_HOME:-${HOME:?}/.local/share}/icons"
HOOKS="${HOME:?}/.config/omarchy/hooks"
COLOURS="${XDG_STATE_HOME:-$HOME/.local/state}/omarchy/current/theme/colors.toml"
SOURCE=/usr/share/icons/Adwaita/cursors
PREFIX="omarchy-sweaters-"
MARK=".omarchy-sweaters"
HYPRCTL=${SW_HYPRCTL:-hyprctl}
GSETTINGS=${SW_GSETTINGS:-gsettings}
SCHEMA=org.gnome.desktop.interface

current=$("$GSETTINGS" get $SCHEMA cursor-theme 2>/dev/null | tr -d "'") || current=""
size=$("$GSETTINGS" get $SCHEMA cursor-size 2>/dev/null) || size=""
[[ $size =~ ^[1-9][0-9]*$ ]] || size=${XCURSOR_SIZE:-24}

use() {
  "$GSETTINGS" set $SCHEMA cursor-theme "$1" 2>/dev/null || true
  "$HYPRCTL" setcursor "$1" "$size" >/dev/null 2>&1 || true
}

# Deletes one pointer theme of ours, file by file; anything else is left.
drop() {
  [[ -f $1/$MARK ]] || return 0
  if [[ -d $1/cursors ]]; then
    find "$1/cursors" -maxdepth 1 \( -type f -o -type l \) -delete
    rmdir "$1/cursors"
  fi
  rm -f "$1/index.theme" "$1/$MARK"
  rmdir "$1"
}

drop_all_but() {
  local dir
  for dir in "$ICONS/$PREFIX"*/; do
    dir=${dir%/}
    [[ $dir == "$ICONS/$1" ]] || drop "$dir"
  done
}

if [[ ${1:-} == --remove ]]; then
  if [[ $current == "$PREFIX"* ]]; then
    use "$(cat "$HERE/restore" 2>/dev/null || echo default)"
  fi
  drop "$ICONS/default"
  drop_all_but ""
  rm -f "$HOOKS/theme-set.d/omarchy-sweaters-cursor" "$HOOKS/post-boot.d/omarchy-sweaters-cursor"
  exit 0
fi

if [[ $current != "$PREFIX"* ]]; then
  [[ ${1:-} == --first ]] || exit 0
  echo "${current:-default}" >"$HERE/restore"
fi

# Named after its colours: apps reload a pointer theme only when its name
# changes.
name="$PREFIX$(cat "$COLOURS" "$HERE/knit-cursors.py" | cksum | cut -d' ' -f1)"
if [[ ! -f $ICONS/$name/index.theme ]]; then
  drop "$ICONS/$name"                      # an earlier run that was cut short
  mkdir -p "$ICONS/$name"
  touch "$ICONS/$name/$MARK"
  python3 -I "$HERE/knit-cursors.py" "$SOURCE" "$ICONS/$name/cursors" "$COLOURS"
  printf '[Icon Theme]\nName=Knitted\nInherits=Adwaita\n' >"$ICONS/$name/index.theme"
fi

# `default` is what apps that are told no theme look up. Only ours is touched.
if [[ -f $ICONS/default/$MARK || ! -e $ICONS/default ]]; then
  mkdir -p "$ICONS/default"
  touch "$ICONS/default/$MARK"
  printf '[Icon Theme]\nInherits=%s\n' "$name" >"$ICONS/default/index.theme"
fi
use "$name"
drop_all_but "$name"
