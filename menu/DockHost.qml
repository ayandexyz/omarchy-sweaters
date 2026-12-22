import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons

// What the dock takes from Omarchy's shell that the shell does not hand to a
// cloned plugin: the application library and the dock's settings. The library
// is a copy of Omarchy's own AppLibrary.qml; the settings are read from the
// same files the shell reads, and `omarchy dock` still writes them.
//
// Installed by omarchy-sweaters' scripts/install-menu.sh into its clone of
// the Omarchy dock.
Item {
  id: root

  // The shell as plugins see it; it has the bar.
  property var shell: null

  readonly property alias appLibrary: library
  readonly property var defaultDockConfig: (parse(defaultsFile.content) || {}).dock || ({})
  // As in the shell: a valid user file replaces the defaults, never merges.
  readonly property var dockConfig: {
    var user = parse(userFile.content)
    return user ? (user.dock || ({})) : defaultDockConfig
  }

  function parse(text) {
    try {
      var config = JSON.parse(text)
      return Util.isPlainObject(config) && config.version === 1 ? config : null
    } catch (e) {
      return null
    }
  }

  AppLibrary {
    id: library
    // Its "Launching..." message is another plugin's, which a clone may only
    // reach over IPC.
    shell: QtObject {
      readonly property var bar: root.shell ? root.shell.bar : null
      function summon(id, payload) { Util.execArgv(["omarchy-shell", "-q", "shell", "summon", id, payload]) }
      function hide(id) { Util.execArgv(["omarchy-shell", "-q", "shell", "hide", id]) }
    }
  }

  FileView {
    id: defaultsFile
    property string content: ""
    path: Quickshell.env("OMARCHY_PATH") + "/config/omarchy/shell.json"
    blockLoading: true
    watchChanges: true
    printErrors: false
    onFileChanged: reload()
    onLoaded: content = text()
  }

  FileView {
    id: userFile
    property string content: ""
    path: Quickshell.env("HOME") + "/.config/omarchy/shell.json"
    blockLoading: true
    watchChanges: true
    printErrors: false
    onFileChanged: reload()
    onLoaded: content = text()
    onLoadFailed: content = ""
  }
}
