#!/usr/bin/env bash
# Knit a card of the Omarchy shell: a sweater around it and knitted fabric
# inside, in the theme's colours.
#
#   scripts/install-menu.sh [menu]    the Omarchy menu (Super + Space)
#   scripts/install-menu.sh apps      the app grid (Super + Alt + Space)
#
# Clones Omarchy's own plugin (the menu; or the dock, which owns the app grid)
# into ~/.config/omarchy/plugins/io.github.ayandexyz.knitted-{menu,dock}/, adds
# menu/SweaterCard.qml and a few small edits, and switches the shell to it.
# The clone is of the Omarchy installed now: run this again after an Omarchy
# update, so it keeps up. If the edits no longer fit Omarchy's plugin, nothing
# is changed. scripts/uninstall.sh removes the clones, and the shell goes back
# to Omarchy's own by itself.
#
# Needs the program installed first (make install): each card is knitted by
# ~/.local/bin/omarchy-sweaters knit-card.
#
# SW_OMARCHY and SW_OMARCHY_SHELL replace `omarchy` and `omarchy-shell`, for
# tests.

set -euo pipefail

what=${1:-menu}
case "$what" in
  menu) plugin=menu name="Knitted menu" shows="Super + Space opens the knitted menu" ;;
  apps) plugin=dock name="Knitted dock" shows="Super + Alt + Space opens the knitted app grid" ;;
  -h | --help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  *) echo "install-menu.sh: unknown card '$what'; menu or apps" >&2; exit 2 ;;
esac

ID="io.github.ayandexyz.knitted-$plugin"
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SHELL_DIR="${OMARCHY_PATH:-/usr/share/omarchy}/shell"
SOURCE="$SHELL_DIR/plugins/$plugin"
PLUGINS="${XDG_CONFIG_HOME:-$HOME/.config}/omarchy/plugins"
TARGET="$PLUGINS/$ID"
BIN="$HOME/.local/bin/omarchy-sweaters"
OMARCHY=${SW_OMARCHY:-omarchy}
OMARCHY_SHELL=${SW_OMARCHY_SHELL:-omarchy-shell}

fail() { echo "install-menu.sh: $*" >&2; exit 1; }
[[ -x $BIN ]] || fail "install the program first: make install"
[[ -f $SOURCE/manifest.json ]] || fail "no Omarchy $plugin in $SOURCE"
for cmd in jq python3 "$OMARCHY" "$OMARCHY_SHELL"; do
  command -v "$cmd" >/dev/null || fail "needs $cmd"
done

# Someone else's clone wins: two clones would fight over it.
for manifest in "$PLUGINS"/*/manifest.json; do
  [[ -f $manifest && $manifest != "$TARGET/manifest.json" ]] || continue
  if [[ $(jq -r '.omarchy.clonedFrom // empty' "$manifest") == "omarchy.$plugin" ]]; then
    fail "$(dirname "$manifest") is already a clone of the $plugin; leaving the $plugin alone"
  fi
done
if [[ -e $TARGET ]] && [[ $(jq -r '.id // empty' "$TARGET/manifest.json" 2>/dev/null) != "$ID" ]]; then
  fail "$TARGET exists and is not ours; leaving it"
fi

mkdir -p "$PLUGINS"
stage=$(mktemp -d "$PLUGINS/.knitted-$plugin.XXXXXX")
trap 'rm -rf "$stage"' EXIT
cp -aL "$SOURCE/." "$stage/"
# The shell routes the built-in plugin's IPC to one that says it was cloned
# from it, as `omarchy plugin clone` sets up.
jq --arg id "$ID" --arg name "$name" --arg source "omarchy.$plugin" '
    .id = $id | .name = $name | .author = "omarchy-sweaters" |
    if (.barWidget | type) == "object" then .barWidget.displayName = $name else . end |
    .omarchy = ((if (.omarchy | type) == "object" then .omarchy else {} end) + { clonedFrom: $source }) |
    del(.omarchy.clonePaths)
  ' "$SOURCE/manifest.json" >"$stage/manifest.json"
sed "s|@BIN@|$BIN|g" "$ROOT/menu/SweaterCard.qml" >"$stage/SweaterCard.qml"
if [[ $what == apps ]]; then
  # The shell gives a cloned dock no app list and no settings: DockHost does.
  cp "$ROOT/menu/DockHost.qml" "$stage/"
  cp -L "$SHELL_DIR/services/AppLibrary.qml" "$SHELL_DIR/services/AppSearch.js" "$stage/" \
    || fail "Omarchy's app library has moved; the dock is left as it is"
fi

python3 -I - "$what" "$stage" <<'PY' || fail "Omarchy's $plugin has changed; this version cannot knit it, so it is left as it is"
import sys
what, stage = sys.argv[1:]

# The knitted card goes under the plugin's card...
def sweater(active, fabric, radius):
    return ("    BorderSurface {\n      id: card\n",
            "    SweaterCard {\n"
            "      id: sweater\n"
            "      card: card\n"
            f"      active: {active}\n"
            "      yarn: Commons.Color.accent\n"
            f"      fabric: {fabric}\n"
            f"      radius: {radius}\n"
            "    }\n\n"
            "    BorderSurface {\n      id: card\n")

# ...which lets it show through once it is knitted.
def clear(before, fabric, after=""):
    return (f"{before}      color: {fabric}\n{after}",
            f"{before}      color: sweater.ready ? \"transparent\" : {fabric}\n{after}")

edits = {
    "menu": {"Menu.qml": [
        sweater("panel.shown", "root.background", "root.cornerRadius"),
        clear("      y: panel.effectiveCardTop\n", "root.background"),
    ]},
    "apps": {
        "AppGrid.qml": [
            sweater("panel.shown", "Commons.Color.menu.background", "Style.cornerRadius"),
            clear("      radius: Style.cornerRadius\n", "Commons.Color.menu.background",
                  "      borderSpec: Border.surfaceSpec(\"menu\""),
        ],
        "Dock.qml": [
            ("  readonly property var appLibrary: shell ? shell.appLibrary : null\n",
             "  DockHost { id: host; shell: root.shell }\n"
             "  readonly property var appLibrary: host.appLibrary\n"),
            ("  readonly property var dockConfig: shell && shell.shellConfig && shell.shellConfig.dock"
             " ? shell.shellConfig.dock : ({})\n",
             "  readonly property var dockConfig: host.dockConfig\n"),
            ("  readonly property var defaultDockConfig: shell && shell.defaultsConfig && shell.defaultsConfig.dock"
             " ? shell.defaultsConfig.dock : ({})\n",
             "  readonly property var defaultDockConfig: host.defaultDockConfig\n"),
        ],
    },
}
for name, pairs in edits[what].items():
    path = f"{stage}/{name}"
    text = open(path).read()
    for old, new in pairs:
        if text.count(old) != 1:
            sys.exit(1)
        text = text.replace(old, new)
    open(path, "w").write(text)
PY

# Replace an earlier install of ours whole.
if [[ -e $TARGET ]]; then
  "$OMARCHY" plugin disable "$ID" >/dev/null 2>&1 || true
  rm -rf "$TARGET"
fi
mv "$stage" "$TARGET"
trap - EXIT
echo "  $TARGET/"

# A new plugin needs a rescan before it can be enabled, and the rescan
# finishes on its own time.
"$OMARCHY_SHELL" shell rescanPlugins >/dev/null 2>&1 || true
for _ in $(seq 40); do
  if "$OMARCHY" plugin enable "$ID" >/dev/null 2>&1; then
    echo "  in use: $shows"
    exit 0
  fi
  sleep 0.05
done
fail "the shell did not pick up $ID; try: omarchy plugin enable $ID"
