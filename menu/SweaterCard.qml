import QtQuick
import Quickshell.Io

// The knitted card, laid under the menu's (or app grid's) own card: omarchy-sweaters
// knits it at the card's size in the theme's colours (fabric in the menu's
// background, a sweater in the accent) and prints where the PNG is. Until it
// has, or while the sweaters are paused or not installed, `ready` stays false
// and the menu keeps its own background.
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
  readonly property bool ready: path !== "" && image.status === Image.Ready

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

  function knit() {
    if (!active || card.width < 1 || card.height < 1) return
    if (knitter.running) { again = true; return }
    knitter.command = ["@BIN@", "knit-card"].concat(request.split(" "))
    knitter.running = true
  }
  onRequestChanged: knit()
  // On every open too: the sweater settings may have changed since.
  onActiveChanged: knit()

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
      } else {
        root.path = ""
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
