#!/usr/bin/env bash
# Remove everything scripts/install.sh put in place.
#
#   scripts/uninstall.sh [--purge]
#
# Your settings in ~/.config/omarchy-sweaters/ (settings.conf, apps.conf,
# charts/) are kept unless you pass --purge, so a reinstall picks them up.
#
# SW_SYSTEMCTL, SW_OMARCHY, SW_OMARCHY_SHELL and SW_PKILL replace those
# commands, for tests.

set -euo pipefail

ID="io.github.ayandexyz.omarchy-sweaters"
UNIT="omarchy-sweaters.service"
SYSTEMCTL=${SW_SYSTEMCTL:-systemctl}
OMARCHY=${SW_OMARCHY:-omarchy}
PKILL=${SW_PKILL:-pkill}

CONFIG=${XDG_CONFIG_HOME:-$HOME/.config}
BINDIR="$HOME/.local/bin"
UNITDIR="$CONFIG/systemd/user"
PLUGINS="$CONFIG/omarchy/plugins"

purge=0
for arg in "$@"; do
  case "$arg" in
    --purge) purge=1 ;;
    -h | --help) sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "uninstall.sh: unknown option '$arg'" >&2; exit 2 ;;
  esac
done

say() { printf '  %s\n' "$*"; }
gone() { [[ -e $1 || -L $1 ]] || return 1; rm -rf "$1"; say "removed $1"; }

echo "Removing"
# A knitted bar had its own background made transparent; put it back while
# the program that remembers the old one is still here. Also leaves the kept
# settings saying `bar = off`, so a reinstall starts consistent.
if [[ -x $BINDIR/omarchy-sweaters ]] \
   && grep -qsE '^bar *= *(on|yes|true|1)\b' "$CONFIG/omarchy-sweaters/settings.conf"; then
  "$BINDIR/omarchy-sweaters" bar off >/dev/null && say "restored the bar's own background"
fi
if [[ -f $UNITDIR/$UNIT ]]; then
  # Stopping takes the sweaters off screen at once.
  "$SYSTEMCTL" --user disable --now "$UNIT" >/dev/null 2>&1 || true
  gone "$UNITDIR/$UNIT"
  "$SYSTEMCTL" --user daemon-reload
  "$SYSTEMCTL" --user reset-failed "$UNIT" >/dev/null 2>&1 || true
else
  # Not autostarted, but maybe running by hand: stop that too. Matched on the
  # whole command line (the kernel truncates names to 15 characters, one short
  # of omarchy-sweaters), and only in its daemon form, never `... status`.
  "$PKILL" -INT -x -f '([^ ]*/)?omarchy-sweaters( (-w|--width) [^ ]+)?' 2>/dev/null \
    && say "stopped the running daemon" || true
fi

# What `omarchy plugin remove` does, minus the backup copy it keeps of a
# plain folder: unload the widget, delete it, let the shell forget it. Only a
# folder whose manifest is ours is ever deleted.
target="$PLUGINS/$ID"
if [[ -e $target/.git ]]; then
  # Added with `omarchy plugin add`: that is Omarchy's to remove.
  echo "uninstall.sh: the bar widget was added with omarchy plugin; remove it with: omarchy plugin remove $ID" >&2
elif [[ -d $target && ! -L $target ]] && grep -qs "\"id\": \"$ID\"" "$target/manifest.json"; then
  if command -v "$OMARCHY" >/dev/null; then
    "$OMARCHY" plugin disable "$ID" >/dev/null 2>&1 || true
  fi
  rm -rf "$target"
  "${SW_OMARCHY_SHELL:-omarchy-shell}" shell rescanPlugins >/dev/null 2>&1 || true
  say "removed the bar widget"
fi
# Earlier builds of install.sh linked the widget to ~/.local/share instead.
if [[ -L $target && $(readlink "$target") == */omarchy-sweaters/plugin ]]; then
  rm -f "$target"
fi
# The knitted menu and app grid (scripts/install-menu.sh). Disabling and
# deleting a clone is all it takes: the shell goes back to Omarchy's own.
for card in menu dock; do
  id="io.github.ayandexyz.knitted-$card"
  if [[ -d $PLUGINS/$id ]] && grep -qs "\"id\": \"$id\"" "$PLUGINS/$id/manifest.json"; then
    if command -v "$OMARCHY" >/dev/null; then
      "$OMARCHY" plugin disable "$id" >/dev/null 2>&1 || true
    fi
    rm -rf "${PLUGINS:?}/$id"
    "${SW_OMARCHY_SHELL:-omarchy-shell}" shell rescanPlugins >/dev/null 2>&1 || true
    say "removed the knitted $card"
  fi
done
rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/omarchy-sweaters"

# The knitted icon set (scripts/install-icons.sh), only if it is ours; while
# in use, Papercraft goes back first so no app is left without an icon.
icons="$CONFIG/omarchy/icons/knitted"
if [[ -e $icons/.omarchy-sweaters ]]; then
  if command -v "$OMARCHY" >/dev/null && [[ $("$OMARCHY" icons current --id 2>/dev/null) == knitted ]]; then
    "$OMARCHY" icons set papercraft >/dev/null 2>&1 || true
  fi
  rm -rf "$icons"
  say "removed the knitted icons"
fi
# The knitted pointer (scripts/install-cursor.sh): the old one goes back first.
cursor="${XDG_DATA_HOME:-$HOME/.local/share}/omarchy-sweaters/cursor/apply.sh"
if [[ -f $cursor ]]; then
  bash "$cursor" --remove && say "removed the knitted pointer"
fi
gone "${XDG_DATA_HOME:-$HOME/.local/share}/omarchy-sweaters" || true
gone "$BINDIR/omarchy-sweaters" || true
[[ -n ${XDG_RUNTIME_DIR:-} ]] && { gone "$XDG_RUNTIME_DIR/omarchy-sweaters.lock" || true; }

if (( purge )); then
  gone "$CONFIG/omarchy-sweaters" || true
elif [[ -d $CONFIG/omarchy-sweaters ]]; then
  echo "Kept your settings in $CONFIG/omarchy-sweaters (--purge removes them)."
fi
echo "Done."
