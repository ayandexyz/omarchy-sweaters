import QtQuick
import Quickshell
import Quickshell.Io

// The knitted card, laid under the menu's (or app grid's) own card: omarchy-sweaters
// knits it at the card's size in the theme's colours (fabric in the menu's
// background, a sweater in the accent) and prints where the PNG is. Until it
// has, or while the sweaters are paused or not installed, `ready` stays false
// and the menu keeps its own background.
//
// The card is knitted ahead: a change of settings or theme re-knits it while
// it is closed, so it opens already in the new look. A picture knitted for
// an older look is never shown, not even for the moment a re-knit takes;
// the menu's own card shows instead. (Showing the old one first was the
// jump, from the last pattern or theme to the new, on the first open after
// a change.)
//
// Installed by omarchy-sweaters' scripts/install-menu.sh into its clone of
// the Omarchy menu or dock; @BIN@ is the installed program.
Item {
  id: root

  required property Item card
  property color yarn
  property color fabric
  property real radius: 0
  property bool active: false

  property string path: ""
  property real band: 0
  // Bumped each time settings.conf changes: the pattern, width and colour
  // source live there, and none of them is in `request`.
  property int settingsStamp: 0
  // The look the card wants now and the one `path` was knitted for. Size is
  // left out: while the card resizes the old picture stretches to it, as
  // before, rather than blinking out.
  readonly property string look: [hex(yarn), hex(fabric), settingsStamp].join(" ")
  property string knittedLook: ""
  property string pendingLook: ""
  readonly property bool ready: path !== "" && image.status === Image.Ready
                                && knittedLook === look

  x: card.x - band
  y: card.y - band
  width: card.width + 2 * band
  height: card.height + 2 * band
  visible: ready
  // The app grid fades its card out while an app is dragged to the dock.
  opacity: card.opacity

  function hex(c) {
    function two(v) { return ("0" + Math.round(v * 255).toString(16)).slice(-2) }
    return "#" + two(c.r) + two(c.g) + two(c.b)
  }

  // Everything the picture depends on; a change knits a new one. Sizes are
  // whole logical pixels, so a card that settles on a size is knitted once.
  readonly property string request: [Math.round(card.width), Math.round(card.height),
    Screen.devicePixelRatio, Math.round(radius), hex(yarn), hex(fabric)].join(" ")
  property bool again: false

  // Open or closed: the card keeps its size while hidden, so a closed menu
  // is knitted ahead and opens without waiting.
  function knit() {
    if (card.width < 1 || card.height < 1) return
    if (knitter.running) { again = true; return }
    pendingLook = look
    knitter.command = ["@BIN@", "knit-card"].concat(request.split(" "))
    knitter.running = true
  }
  onRequestChanged: knit()
  onLookChanged: knit()
  // On every open too, in case a change slipped by. Unchanged, it is a
  // lookup of a file already knitted and returns the same picture.
  onActiveChanged: if (active) knit()

  readonly property string settingsPath:
    (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config")
    + "/omarchy-sweaters/settings.conf"

  // Only a change signal; omarchy-sweaters reads the file itself.
  FileView {
    path: root.settingsPath
    preload: false
    watchChanges: true
    printErrors: false
    onFileChanged: root.settingsStamp++
  }

  Process {
    id: knitter
    stdout: StdioCollector {
      id: out
      waitForEnd: true
    }
    onExited: function(exitCode) {
      // "PATH BAND" from our own program, checked before it is used anyway.
      var m = exitCode === 0 ? /^(\/[^\s]+\.png) ([0-9.]+)\s*$/.exec(String(out.text || "")) : null
      if (m) {
        root.band = Number(m[2])
        root.path = m[1]
        root.knittedLook = root.pendingLook
      } else {
        root.path = ""
        root.knittedLook = ""
      }
      if (root.again) { root.again = false; root.knit() }
    }
  }

  Image {
    id: image
    anchors.fill: parent
    source: root.path !== "" ? "file://" + root.path : ""
    // Each size is its own file, and every one is read once.
    cache: false
    smooth: true
  }
}
