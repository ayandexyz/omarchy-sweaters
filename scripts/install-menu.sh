#!/usr/bin/env bash
# Knit the Omarchy menu's card (Super + Space): a sweater around it and
# knitted fabric inside, in the theme's colours.
#
#   scripts/install-menu.sh
#
# Clones Omarchy's own menu plugin into
# ~/.config/omarchy/plugins/io.github.ayandexyz.knitted-menu/, adds
# menu/SweaterCard.qml and two small edits to Menu.qml, and switches the shell
# to it. The clone is of the Omarchy installed now: run this again after an
# Omarchy update, so the menu keeps up with it. If the edits no longer fit
# Omarchy's menu, nothing is changed. scripts/uninstall.sh removes the clone,
# and the shell goes back to Omarchy's menu by itself.
#
# Needs the program installed first (make install): the menu runs
# ~/.local/bin/omarchy-sweaters knit-card to knit each card.

set -euo pipefail

ID="io.github.ayandexyz.knitted-menu"
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SOURCE="${OMARCHY_PATH:-/usr/share/omarchy}/shell/plugins/menu"
PLUGINS="${XDG_CONFIG_HOME:-$HOME/.config}/omarchy/plugins"
TARGET="$PLUGINS/$ID"
BIN="$HOME/.local/bin/omarchy-sweaters"

case "${1:-}" in
  "") ;;
  -h | --help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  *) echo "install-menu.sh: unknown option '$1'" >&2; exit 2 ;;
esac

fail() { echo "install-menu.sh: $*" >&2; exit 1; }
[[ -x $BIN ]] || fail "install the program first: make install"
[[ -f $SOURCE/Menu.qml && -f $SOURCE/manifest.json ]] || fail "no Omarchy menu in $SOURCE"
for cmd in jq python3 omarchy omarchy-shell; do
  command -v "$cmd" >/dev/null || fail "needs $cmd"
done

# Someone else's clone of the menu wins: two clones would fight over it.
for manifest in "$PLUGINS"/*/manifest.json; do
  [[ -f $manifest && $manifest != "$TARGET/manifest.json" ]] || continue
  if [[ $(jq -r '.omarchy.clonedFrom // empty' "$manifest") == omarchy.menu ]]; then
    fail "$(dirname "$manifest") is already a clone of the menu; leaving the menu alone"
  fi
done
if [[ -e $TARGET ]] && [[ $(jq -r '.id // empty' "$TARGET/manifest.json" 2>/dev/null) != "$ID" ]]; then
  fail "$TARGET exists and is not ours; leaving it"
fi

mkdir -p "$PLUGINS"
stage=$(mktemp -d "$PLUGINS/.knitted-menu.XXXXXX")
trap 'rm -rf "$stage"' EXIT
cp -aL "$SOURCE/." "$stage/"
# The shell routes the built-in menu's IPC to a plugin that says it was
# cloned from it, as `omarchy plugin clone` sets up.
jq --arg id "$ID" '
    .id = $id | .name = "Knitted menu" | .author = "omarchy-sweaters" |
    if (.barWidget | type) == "object" then .barWidget.displayName = "Knitted menu" else . end |
    .omarchy = ((if (.omarchy | type) == "object" then .omarchy else {} end) + { clonedFrom: "omarchy.menu" }) |
    del(.omarchy.clonePaths)
  ' "$SOURCE/manifest.json" >"$stage/manifest.json"
sed "s|@BIN@|$BIN|g" "$ROOT/menu/SweaterCard.qml" >"$stage/SweaterCard.qml"

python3 -I - "$stage/Menu.qml" <<'PY' || fail "Omarchy's menu has changed; this version cannot knit it, so it is left as it is"
import sys
path = sys.argv[1]
text = open(path).read()
edits = [
    # The knitted card goes under the menu's card...
    ("    BorderSurface {\n      id: card\n",
     "    SweaterCard {\n"
     "      id: sweater\n"
     "      card: card\n"
     "      active: panel.shown\n"
     "      yarn: Commons.Color.accent\n"
     "      fabric: root.background\n"
     "      radius: root.cornerRadius\n"
     "    }\n\n"
     "    BorderSurface {\n      id: card\n"),
    # ...which lets it show through once it is knitted.
    ("      y: panel.effectiveCardTop\n      color: root.background\n",
     "      y: panel.effectiveCardTop\n      color: sweater.ready ? \"transparent\" : root.background\n"),
]
for old, new in edits:
    if text.count(old) != 1:
        sys.exit(1)
    text = text.replace(old, new)
open(path, "w").write(text)
PY

# Replace an earlier install of ours whole.
if [[ -e $TARGET ]]; then
  omarchy plugin disable "$ID" >/dev/null 2>&1 || true
  rm -rf "$TARGET"
fi
mv "$stage" "$TARGET"
trap - EXIT
echo "  $TARGET/"

# A new plugin needs a rescan before it can be enabled, and the rescan
# finishes on its own time.
omarchy-shell shell rescanPlugins >/dev/null 2>&1 || true
for _ in $(seq 40); do
  if omarchy plugin enable "$ID" >/dev/null 2>&1; then
    echo "  in use: Super + Space opens the knitted menu"
    exit 0
  fi
  sleep 0.05
done
fail "the shell did not pick up $ID; try: omarchy plugin enable $ID"
