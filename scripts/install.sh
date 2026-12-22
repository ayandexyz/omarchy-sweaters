#!/usr/bin/env bash
# Install Omarchy Sweaters for the current user. No sudo.
#
#   scripts/install.sh [--no-autostart] [--no-widget]
#
# Puts, and only puts:
#   ~/.local/bin/omarchy-sweaters                        the program
#   ~/.config/systemd/user/omarchy-sweaters.service      autostart with the session
#   ~/.config/omarchy/plugins/io.github.ayandexyz.omarchy-sweaters/   the bar widget
#
# The daemon creates ~/.config/omarchy-sweaters/ for your settings on first
# run. scripts/uninstall.sh takes everything above away again.
#
# SW_SYSTEMCTL, SW_OMARCHY and SW_OMARCHY_SHELL replace `systemctl`, `omarchy`
# and `omarchy-shell`, for tests.

set -euo pipefail

ID="io.github.ayandexyz.omarchy-sweaters"
UNIT="omarchy-sweaters.service"
SYSTEMCTL=${SW_SYSTEMCTL:-systemctl}
OMARCHY=${SW_OMARCHY:-omarchy}

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
CONFIG=${XDG_CONFIG_HOME:-$HOME/.config}
BINDIR="$HOME/.local/bin"
UNITDIR="$CONFIG/systemd/user"
PLUGINS="$CONFIG/omarchy/plugins"

autostart=1
widget=1
for arg in "$@"; do
  case "$arg" in
    --no-autostart) autostart=0 ;;
    --no-widget) widget=0 ;;
    -h | --help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "install.sh: unknown option '$arg'" >&2; exit 2 ;;
  esac
done

say() { printf '  %s\n' "$*"; }

echo "Building"
make -C "$ROOT" --no-print-directory -s build/omarchy-sweaters

echo "Installing"
install -Dm755 "$ROOT/build/omarchy-sweaters" "$BINDIR/omarchy-sweaters"
say "$BINDIR/omarchy-sweaters"

if (( autostart )); then
  mkdir -p "$UNITDIR"
  sed "s|@BINDIR@|$BINDIR|g" "$ROOT/packaging/omarchy-sweaters.service.in" >"$UNITDIR/$UNIT"
  say "$UNITDIR/$UNIT"
  "$SYSTEMCTL" --user daemon-reload
  # restart, not start: an upgrade must replace a daemon that is already up.
  "$SYSTEMCTL" --user enable "$UNIT" >/dev/null 2>&1
  "$SYSTEMCTL" --user restart "$UNIT"
  say "started, and starts with every session"
fi

if (( widget )); then
  # A real folder, not a link: Quickshell warns about plugin modules that
  # resolve outside its config folder. Replaced whole on upgrade, but only if
  # what is there is ours; a link from an earlier install of this script is.
  target="$PLUGINS/$ID"
  if [[ -L $target && $(readlink "$target") == */omarchy-sweaters/plugin ]]; then
    rm -f "$target"
    rm -rf "${XDG_DATA_HOME:-$HOME/.local/share}/omarchy-sweaters"
  fi
  if [[ -L $target ]] || { [[ -e $target ]] && ! grep -qs "\"id\": \"$ID\"" "$target/manifest.json"; }; then
    echo "install.sh: $target exists and is not ours; leaving it" >&2
    widget=0
  elif [[ -e $target/.git ]]; then
    # Added with `omarchy plugin add` (the marketplace listing): Omarchy
    # keeps that checkout up to date, so it is left exactly as it is.
    say "$target/ (managed by omarchy plugin; left as is)"
    widget=0
  fi
  if (( widget )); then
    mkdir -p "$PLUGINS"
    rm -rf "$target.new"
    cp -r "$ROOT/plugin" "$target.new"
    rm -rf "$target"
    mv "$target.new" "$target"
    say "$target/"
    if command -v "$OMARCHY" >/dev/null; then
      # The shell only knows plugins it has scanned; a new link needs a rescan
      # before it can be enabled.
      "${SW_OMARCHY_SHELL:-omarchy-shell}" shell rescanPlugins >/dev/null 2>&1 || true
      if "$OMARCHY" plugin enable "$ID" >/dev/null 2>&1; then
        say "on the bar (left click: options, right click: pause)"
      else
        echo "install.sh: could not put the widget on the bar; try: omarchy plugin enable $ID" >&2
      fi
    fi
  fi
fi

case ":$PATH:" in
  *":$BINDIR:"*) ;;
  *) echo "Note: $BINDIR is not on your PATH; commands need the full path." ;;
esac
echo "Done. Try: omarchy-sweaters status"
