#!/usr/bin/env bash
# Phase 6 gate, the offline half: install and uninstall on a fresh account.
#
# A temporary $HOME stands in for a new user, and stub `systemctl` and
# `omarchy` commands record what the scripts ask of them, so nothing touches
# the real session, the real bar, or the real ~/.config. Checks that install
# puts exactly the expected files in place and that uninstall (and --purge)
# leaves no file or link behind. Empty standard folders (~/.local/bin,
# ~/.config/systemd/user) may remain, as they would for any program.

set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
ID="io.github.ayandexyz.omarchy-sweaters"
T=$(mktemp -d /tmp/sweaters-install-XXXXXX)
trap 'rm -rf "$T"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

export HOME="$T/home"
mkdir -p "$HOME" "$T/stubs" "$T/run"
unset XDG_CONFIG_HOME XDG_DATA_HOME
export XDG_RUNTIME_DIR="$T/run"
export SW_SYSTEMCTL="$T/stubs/systemctl" SW_OMARCHY="$T/stubs/omarchy" SW_PKILL="$T/stubs/pkill"
export SW_OMARCHY_SHELL="$T/stubs/omarchy-shell"
LOG="$T/calls"
# pkill especially: the real one would stop a daemon running on this machine.
for stub in systemctl omarchy omarchy-shell pkill; do
  cat >"$T/stubs/$stub" <<EOF
#!/usr/bin/env bash
echo "$stub \$*" >>"$LOG"
EOF
  chmod +x "$T/stubs/$stub"
done

files() { (cd "$HOME" && find . \( -type f -o -type l \) | sort); }

# ---- install --------------------------------------------------------------------
"$ROOT/scripts/install.sh" >"$T/install.out"
expected=$(printf '%s\n' \
  "./.config/omarchy/plugins/$ID/BarWidget.qml" \
  "./.config/omarchy/plugins/$ID/i18n/en.json" \
  "./.config/omarchy/plugins/$ID/manifest.json" \
  "./.config/systemd/user/omarchy-sweaters.service" \
  "./.local/bin/omarchy-sweaters" | sort)
[[ $(files) == "$expected" ]] || fail "installed files differ:$(echo; diff <(echo "$expected") <(files))"

diff -r "$ROOT/plugin" "$HOME/.config/omarchy/plugins/$ID" >/dev/null || fail "widget differs from plugin/"
unit="$HOME/.config/systemd/user/omarchy-sweaters.service"
grep -qx "ExecStart=$HOME/.local/bin/omarchy-sweaters" "$unit" || fail "unit ExecStart is wrong"
grep -qx "WantedBy=graphical-session.target" "$unit" || fail "unit is not tied to the session"
cmp -s "$ROOT/build/omarchy-sweaters" "$HOME/.local/bin/omarchy-sweaters" || fail "binary differs from the build"

expected_calls=$(printf '%s\n' \
  "systemctl --user daemon-reload" \
  "systemctl --user enable omarchy-sweaters.service" \
  "systemctl --user restart omarchy-sweaters.service" \
  "omarchy-shell shell rescanPlugins" \
  "omarchy plugin enable $ID")
[[ $(cat "$LOG") == "$expected_calls" ]] || fail "install calls:$(echo; cat "$LOG")"
echo "PASS: install puts the binary, the session unit and the widget in place"

# The installed binary works from its new home, and makes the config folder.
"$HOME/.local/bin/omarchy-sweaters" width 14 >/dev/null
grep -q "width = 14" "$HOME/.config/omarchy-sweaters/settings.conf" || fail "installed binary cannot save settings"

# Installing again is an upgrade: same files, daemon restarted, no error.
"$ROOT/scripts/install.sh" >/dev/null
[[ $(files | grep -v omarchy-sweaters/settings.conf | grep -v omarchy-sweaters/apps.conf) == "$expected" ]] \
  || fail "reinstall changed the file set"
echo "PASS: the installed binary runs; installing twice is a clean upgrade"

# A knitted bar: uninstall must hand the bar its own background back. The
# omarchy stub answers `bar background` with glassy, like a stock bar.
cat >>"$T/stubs/omarchy" <<'STUB'
if [[ "$*" == "bar background" ]]; then echo glassy; fi
STUB
"$HOME/.local/bin/omarchy-sweaters" bar on >/dev/null
grep -q "bar-restore = glassy" "$HOME/.config/omarchy-sweaters/settings.conf" || fail "bar on did not remember"

# ---- uninstall ----------------------------------------------------------------------
: >"$LOG"
touch "$XDG_RUNTIME_DIR/omarchy-sweaters.lock"    # as a daemon would have left it
"$ROOT/scripts/uninstall.sh" >"$T/uninstall.out"
left=$(files)
[[ $left == "./.config/omarchy-sweaters/settings.conf" ]] || fail "uninstall left:$(echo; echo "$left")"
[[ ! -e $XDG_RUNTIME_DIR/omarchy-sweaters.lock ]] || fail "lock file left"
grep -q "Kept your settings" "$T/uninstall.out" || fail "uninstall did not mention the kept settings"
grep -qx "omarchy bar background glassy" "$LOG" || fail "uninstall did not restore the bar's background"
grep -qx "bar = off" "$HOME/.config/omarchy-sweaters/settings.conf" || fail "kept settings still knit the bar"
grep -q "systemctl --user disable --now omarchy-sweaters.service" "$LOG" || fail "daemon not stopped"
grep -q "omarchy plugin disable $ID" "$LOG" || fail "widget not unloaded from the shell"
grep -q "omarchy-shell shell rescanPlugins" "$LOG" || fail "shell not told the widget is gone"
echo "PASS: uninstall removes everything but your settings, and stops the daemon"

"$ROOT/scripts/uninstall.sh" --purge >/dev/null
[[ -z $(files) ]] || fail "--purge left:$(echo; files)"
# Running it again on a clean account is harmless.
"$ROOT/scripts/uninstall.sh" --purge >/dev/null
echo "PASS: --purge leaves no file behind; uninstalling twice is harmless"

# ---- someone else's folder under our id is never touched ----------------------------
mkdir -p "$HOME/.config/omarchy/plugins/$ID"
echo '{"id": "someone.else"}' >"$HOME/.config/omarchy/plugins/$ID/manifest.json"
"$ROOT/scripts/install.sh" --no-autostart 2>"$T/err" >/dev/null
grep -q "is not ours" "$T/err" || fail "install did not refuse a foreign folder"
"$ROOT/scripts/uninstall.sh" --purge >/dev/null
[[ -f $HOME/.config/omarchy/plugins/$ID/manifest.json ]] || fail "uninstall deleted a foreign folder"
rm -rf "$HOME/.config/omarchy/plugins/$ID"
[[ -z $(files) ]] || fail "foreign-folder case left:$(echo; files)"
echo "PASS: a folder that is not ours is neither replaced nor deleted"

# ---- the widget from the marketplace, a checkout `omarchy plugin` keeps -----------------
widget="$HOME/.config/omarchy/plugins/$ID"
mkdir -p "$widget/.git"
cp -r "$ROOT/plugin/." "$widget/"
echo local >"$widget/BarWidget.qml"
"$ROOT/scripts/install.sh" --no-autostart >"$T/out"
grep -q "managed by omarchy plugin" "$T/out" || fail "install did not say it left the checkout"
[[ $(cat "$widget/BarWidget.qml") == local && -d $widget/.git ]] || fail "install replaced the marketplace checkout"
"$ROOT/scripts/uninstall.sh" --purge 2>"$T/err" >/dev/null
grep -q "omarchy plugin remove $ID" "$T/err" || fail "uninstall did not point at omarchy plugin remove"
[[ -d $widget/.git ]] || fail "uninstall deleted the marketplace checkout"
rm -rf "$widget"
[[ -z $(files) ]] || fail "marketplace case left:$(echo; files)"
echo "PASS: a widget added with omarchy plugin is left to omarchy plugin"

# ---- options ----------------------------------------------------------------------------
: >"$LOG"
"$ROOT/scripts/install.sh" --no-autostart --no-widget >/dev/null
[[ $(files) == "./.local/bin/omarchy-sweaters" ]] || fail "--no-autostart --no-widget installed:$(echo; files)"
[[ ! -s $LOG ]] || fail "--no-autostart --no-widget still called:$(echo; cat "$LOG")"
"$ROOT/scripts/uninstall.sh" --purge >/dev/null
grep -qF "pkill -INT -x -f ([^ ]*/)?omarchy-sweaters" "$LOG" || fail "a hand-started daemon would not be stopped"
[[ -z $(files) ]] || fail "uninstall after a minimal install left files"
echo "PASS: --no-autostart and --no-widget install only the program"

# ---- the knitted menu and app grid, against the Omarchy on this machine ---------------
omarchy=${OMARCHY_PATH:-/usr/share/omarchy}
if [[ -f $omarchy/shell/plugins/dock/AppGrid.qml && -f $omarchy/shell/plugins/menu/Menu.qml ]]; then
  "$ROOT/scripts/install.sh" --no-autostart --no-widget >/dev/null
  plugins="$HOME/.config/omarchy/plugins"
  for card in menu:menu:Menu.qml apps:dock:AppGrid.qml; do
    IFS=: read -r what plugin file <<<"$card"
    "$ROOT/scripts/install-menu.sh" "$what" >/dev/null || fail "install-menu.sh $what failed"
    clone="$plugins/io.github.ayandexyz.knitted-$plugin"
    grep -q "SweaterCard {" "$clone/$file" || fail "$file is not knitted"
    grep -q "\"clonedFrom\": \"omarchy.$plugin\"" "$clone/manifest.json" || fail "$plugin clone does not name its source"
    grep -q "$HOME/.local/bin/omarchy-sweaters" "$clone/SweaterCard.qml" || fail "$plugin clone does not know the program"
    grep -qx "omarchy plugin enable io.github.ayandexyz.knitted-$plugin" "$LOG" || fail "$plugin clone not enabled"
  done
  [[ -f $clone/DockHost.qml && -f $clone/AppLibrary.qml ]] || fail "the dock clone lacks its host"

  # An Omarchy whose dock no longer fits the edits: refused, clone untouched.
  before=$(cat "$clone"/* | cksum)
  mkdir -p "$T/omarchy/shell/plugins"
  cp -rL "$omarchy/shell/plugins/dock" "$T/omarchy/shell/plugins/"
  cp -rL "$omarchy/shell/services" "$T/omarchy/shell/"
  sed -i 's/id: card$/id: renamed/' "$T/omarchy/shell/plugins/dock/AppGrid.qml"
  if OMARCHY_PATH="$T/omarchy" "$ROOT/scripts/install-menu.sh" apps >/dev/null 2>&1; then
    fail "a changed dock was knitted anyway"
  fi
  [[ $(cat "$clone"/* | cksum) == "$before" ]] || fail "a refused install changed the clone"

  "$ROOT/scripts/uninstall.sh" --purge >/dev/null
  [[ -z $(files) ]] || fail "uninstalling the knitted cards left:$(echo; files)"
  echo "PASS: the menu and app grid are knitted, refused when Omarchy changed, and removed"
else
  echo "SKIP: no Omarchy here to knit the menu and app grid of"
fi

# ---- the knitted pointer ----------------------------------------------------------------
if [[ -d /usr/share/icons/Adwaita/cursors ]]; then
  export SW_HYPRCTL="$T/stubs/hyprctl" SW_GSETTINGS="$T/stubs/gsettings"
  unset XDG_STATE_HOME
  echo Bibata >"$T/pointer"
  cat >"$SW_HYPRCTL" <<EOF
#!/bin/sh
echo "hyprctl \$*" >>"$LOG"
EOF
  cat >"$SW_GSETTINGS" <<EOF
#!/bin/sh
case "\$1 \$3" in
  "get cursor-theme") echo "'\$(cat "$T/pointer")'" ;;
  "get cursor-size") echo 32 ;;
  "set cursor-theme") echo "\$4" >"$T/pointer" ;;
esac
EOF
  chmod +x "$SW_HYPRCTL" "$SW_GSETTINGS"
  colours="$T/home/.local/state/omarchy/current/theme/colors.toml"
  mkdir -p "$(dirname "$colours")"
  printf 'accent = "#f38d70"\nbackground = "#2c2525"\nforeground = "#e6d9db"\n' >"$colours"
  hook="$HOME/.config/omarchy/hooks/theme-set.d/omarchy-sweaters-cursor"
  icons="$HOME/.local/share/icons"
  mkdir -p "$icons/omarchy-sweaters-notours"      # no marker: not ours to delete
  echo keep >"$icons/omarchy-sweaters-notours/file"

  "$ROOT/scripts/install-cursor.sh" >/dev/null
  first=$(cat "$T/pointer")
  [[ $first == omarchy-sweaters-* && -s $icons/$first/cursors/default ]] || fail "pointer not knitted"
  [[ $(readlink "$icons/$first/cursors/left_ptr") == default ]] || fail "pointer aliases lost"
  grep -qx "hyprctl setcursor $first 32" "$LOG" || fail "Hyprland not told of the pointer"
  sed -i 's/f38d70/81a1c1/' "$colours"
  bash "$hook" nord
  second=$(cat "$T/pointer")
  [[ $second != "$first" && -d $icons/$second && ! -e $icons/$first ]] || fail "theme switch did not re-knit the pointer"
  grep -qx "Inherits=$second" "$icons/default/index.theme" || fail "default pointer not updated"
  echo Other >"$T/pointer"
  bash "$hook" nord
  [[ $(cat "$T/pointer") == Other ]] || fail "a pointer the user picked was replaced"
  echo "$second" >"$T/pointer"
  "$ROOT/scripts/uninstall.sh" --purge >/dev/null
  [[ $(cat "$T/pointer") == Bibata ]] || fail "uninstall did not restore the pointer"
  [[ -f $icons/omarchy-sweaters-notours/file ]] || fail "a folder without our marker was deleted"
  rm "$icons/omarchy-sweaters-notours/file" "$colours"
  [[ -z $(files) ]] || fail "uninstalling the pointer left:$(echo; files)"
  echo "PASS: the pointer is knitted, follows the theme, yields to another, and is restored"
else
  echo "SKIP: no Adwaita pointers here to knit"
fi
echo "Install tests passed."
