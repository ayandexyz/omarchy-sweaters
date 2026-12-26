import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons as Commons
import qs.Ui

// Bar control for Omarchy Sweaters. The daemon is a separate program; this
// widget only edits its settings through the `omarchy-sweaters` command, and
// the daemon applies each change the moment the file is saved.
//
// State comes from settings.conf itself, watched, so the icon follows a
// change made anywhere (the command line, a hand edit) and nothing polls.
// `omarchy-sweaters status` runs only when the card opens, to learn whether
// the daemon runs and which app is focused.
//
// Both reads are capped in bytes by `head` before the shell buffers them, and
// killed with everything they started by `timeout`, so a huge or never-ending
// file (a FIFO, say) or a stuck program cannot hold memory or the bar.
BarWidget {
  id: root
  moduleName: "io.github.ayandexyz.omarchy-sweaters"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  // From settings.conf. Named so as not to shadow Item's own `enabled`.
  property bool knitting: true
  property string widthValue: "12"
  property string patternValue: "atelier-slack"
  property string coloursValue: "theme"
  property string inactiveValue: "colour"
  property bool barKnitted: false
  property bool titlebarsKnitted: true

  // From `omarchy-sweaters status`, refreshed whenever the card opens.
  // installed is false when the command printed nothing it recognised.
  property bool installed: true
  property bool daemonRunning: true
  property string focusedClass: ""
  property bool focusedOn: true

  // Every chart `omarchy-sweaters pattern` lists, read when "All patterns"
  // opens: the collection and the user's own PNGs.
  property bool allOpen: false
  property var allPatterns: []

  property bool popupOpen: false
  function close() { popupOpen = false; allOpen = false }

  readonly property string settingsPath:
    (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config")
    + "/omarchy-sweaters/settings.conf"

  // Ceilings, each read as limit + 1 bytes so an overflow is seen and
  // refused rather than parsed truncated. The real files are ~1.2 KiB and
  // ~250 bytes.
  readonly property int maxSettingsBytes: 16384
  readonly property int maxStatusBytes: 4096
  readonly property int maxPatternsBytes: 16384
  readonly property int maxPatterns: 256
  property bool settingsStale: false

  // Bytes, not UTF-16 units, so a multibyte file cannot slip one past.
  function byteLength(text) {
    return unescape(encodeURIComponent(String(text || ""))).length
  }

  function loadSettings() {
    if (settingsProcess.running) root.settingsStale = true
    else settingsProcess.running = true
  }

  // The commands' own vocabularies. A value only ever reaches a shell
  // command after matching one of these, never from a file or another process.
  readonly property var widths: ["6", "8", "12", "14", "18", "28"]
  readonly property var patterns: ["by-app", "zigzag", "plus", "none"]
  readonly property var colourSources: ["theme", "app"]
  readonly property var looks: ["colour", "dim", "grey"]

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  function sweaters(args) {
    root.bar.run("omarchy-sweaters " + args)
  }

  // A chart name is the stem of a PNG the user may have dropped in, so it is
  // held to a plain shape, must be one the program just listed, and goes as
  // its own argument with no shell reading it.
  readonly property var chartName: /^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/
  function setPattern(name) {
    if (!root.chartName.test(name) || root.allPatterns.indexOf(name) < 0) return
    Commons.Util.execArgv(["omarchy-sweaters", "pattern", name])
  }

  // `omarchy-sweaters pattern` prints "  name   note" lines, the current one
  // starred. by-app and none have their own buttons above.
  function readPatterns(text) {
    if (root.byteLength(text) > root.maxPatternsBytes) return
    const names = []
    for (const line of String(text || "").split("\n")) {
      const name = line.replace(/^[*\s]+/, "").split(/\s+/)[0]
      if (!name || name === "by-app" || name === "none") continue
      if (root.chartName.test(name) && names.indexOf(name) < 0) names.push(name)
      if (names.length >= root.maxPatterns) break
    }
    root.allPatterns = names
  }

  // atelier-claude reads "Claude", candy-stripe "Candy stripe"; brands whose
  // spelling a capital letter cannot guess are named outright.
  readonly property var brandNames: ({
    "vscode": "VS Code", "chatgpt": "ChatGPT", "powerpoint": "PowerPoint",
    "whatsapp": "WhatsApp"
  })
  function patternLabel(name) {
    const stem = name.replace(/^atelier-/, "")
    if (root.brandNames[stem]) return root.brandNames[stem]
    const words = stem.replace(/[-_.]+/g, " ")
    return words.charAt(0).toUpperCase() + words.slice(1)
  }
  function isAppSweater(name) { return name.indexOf("atelier-") === 0 }

  onAllOpenChanged: if (allOpen && !patternsProcess.running) patternsProcess.running = true

  // settings.conf is `key = value` with # comments; missing keys keep the
  // daemon's defaults, so start from those on every read.
  function readSettings(text) {
    let knitting = true, width = "12", pattern = "atelier-slack", colours = "theme", look = "colour", bar = false,
        titlebar = true
    for (const raw of String(text || "").split("\n")) {
      const line = raw.replace(/#.*/, "").trim()
      const eq = line.indexOf("=")
      if (eq < 0) continue
      const key = line.slice(0, eq).trim().toLowerCase()
      const value = line.slice(eq + 1).trim()
      if (key === "enabled") knitting = !/^(no|false|off|0)$/i.test(value)
      else if (key === "width" && isFinite(Number(value))) width = String(Number(value))
      else if (key === "pattern") pattern = value
      else if (key === "colours" || key === "colors") colours = value.toLowerCase()
      else if (key === "inactive") look = value.toLowerCase().replace("gray", "grey").replace("color", "colour")
      else if (key === "bar") bar = /^(yes|true|on|1)$/i.test(value)
      else if (key === "titlebar") titlebar = !/^(no|false|off|0)$/i.test(value)
    }
    root.knitting = knitting
    root.widthValue = width
    root.patternValue = pattern
    root.coloursValue = colours
    root.inactiveValue = look
    root.barKnitted = bar
    root.titlebarsKnitted = titlebar
  }

  // Only two lines matter: "daemon: running" and "focused: on <class>".
  // No "daemon:" line at all means the command is missing or failed.
  function readStatus(text) {
    let known = false, running = false, cls = "", on = true
    if (root.byteLength(text) > root.maxStatusBytes) text = ""
    for (const line of String(text || "").split("\n")) {
      const daemon = line.match(/^daemon:\s+(.*)$/)
      if (daemon) {
        known = true
        running = daemon[1].trim() === "running"
      }
      const focused = line.match(/^focused:\s+(on|off)\s+(.+)$/)
      if (focused) {
        on = focused[1] === "on"
        cls = focused[2].trim().slice(0, 128)
      }
    }
    root.installed = known
    root.daemonRunning = running
    root.focusedClass = cls
    root.focusedOn = on
  }

  onPopupOpenChanged: {
    if (!popupOpen) allOpen = false
    else if (!statusProcess.running) statusProcess.running = true
  }

  Component.onCompleted: root.loadSettings()

  // Only a change signal: preload off, so the file itself is read by the
  // capped process below, never whole into the shell.
  FileView {
    path: root.settingsPath
    preload: false
    watchChanges: true
    printErrors: false
    onFileChanged: root.loadSettings()
  }

  // No shell: the path is one argument. stderr is not collected.
  Process {
    id: settingsProcess
    running: false
    command: ["timeout", "-k", "1", "2", "head", "-c", String(root.maxSettingsBytes + 1), "--", root.settingsPath]
    stdout: StdioCollector {
      waitForEnd: true
      // Too big: keep what is shown rather than guess from part of it.
      onStreamFinished: if (root.byteLength(text) <= root.maxSettingsBytes) root.readSettings(text)
    }
    onExited: if (root.settingsStale) {
      root.settingsStale = false
      root.loadSettings()
    }
  }

  // A fixed script, nothing interpolated; stderr goes nowhere.
  Process {
    id: statusProcess
    running: false
    command: ["timeout", "-k", "1", "3", "sh", "-c",
              "omarchy-sweaters status 2>/dev/null | head -c " + (root.maxStatusBytes + 1)]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.readStatus(text)
    }
  }

  // Capped and fixed like the status read above.
  Process {
    id: patternsProcess
    running: false
    command: ["timeout", "-k", "1", "3", "sh", "-c",
              "omarchy-sweaters pattern 2>/dev/null | head -c " + (root.maxPatternsBytes + 1)]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.readPatterns(text)
    }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    // nf-md-tshirt_crew when knitting, its outline when paused.
    text: root.knitting ? "\u{F0A7B}" : "\u{F053F}"
    tooltipText: root.knitting ? strings.t("tooltip.on") : strings.t("tooltip.paused")
    onPressed: function(mouseButton) {
      // Right click pauses or resumes straight from the bar.
      if (mouseButton === Qt.RightButton) root.sweaters("toggle")
      else root.popupOpen = !root.popupOpen
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Commons.Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Commons.Style.space(8)

      Item {
        width: parent.width
        height: Math.max(title.implicitHeight, knitSwitch.implicitHeight)

        Text {
          id: title
          anchors.left: parent.left
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: strings.t("title")
          color: Commons.Color.popups.text
          font.family: Commons.Style.font.family
          font.pixelSize: Commons.Style.font.subtitle
          font.bold: true
        }
        ToggleSwitch {
          id: knitSwitch
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          checked: root.knitting
          foreground: Commons.Color.popups.text
          onToggled: root.sweaters(root.knitting ? "pause" : "resume")
        }
      }

      Text {
        width: parent.width
        visible: !root.daemonRunning
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        text: root.installed ? strings.t("notRunning") : strings.t("notInstalled")
        color: Commons.Color.popups.text
        opacity: 0.75
        font.family: Commons.Style.font.family
        font.pixelSize: Commons.Style.font.bodySmall
      }

      Item {
        width: parent.width
        height: Math.max(appLabel.implicitHeight, appSwitch.implicitHeight)
        visible: root.focusedClass !== ""

        Text {
          id: appLabel
          anchors.left: parent.left
          anchors.right: appSwitch.left
          anchors.rightMargin: Commons.Style.space(8)
          anchors.verticalCenter: parent.verticalCenter
          elide: Text.ElideRight
          // The class comes from another program: plain text only.
          textFormat: Text.PlainText
          text: strings.t("thisApp").arg(root.focusedClass)
          color: Commons.Color.popups.text
          font.family: Commons.Style.font.family
          font.pixelSize: Commons.Style.font.body
        }
        ToggleSwitch {
          id: appSwitch
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          checked: root.focusedOn
          foreground: Commons.Color.popups.text
          onToggled: {
            // The command acts on the focused window, which the bar never
            // takes focus from, so the class is not passed to a shell.
            root.sweaters("app " + (root.focusedOn ? "off" : "on"))
            root.focusedOn = !root.focusedOn
          }
        }
      }

      Item {
        width: parent.width
        height: Math.max(barLabel.implicitHeight, barSwitch.implicitHeight)

        Text {
          id: barLabel
          anchors.left: parent.left
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: strings.t("knitBar")
          color: Commons.Color.popups.text
          font.family: Commons.Style.font.family
          font.pixelSize: Commons.Style.font.body
        }
        ToggleSwitch {
          id: barSwitch
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          checked: root.barKnitted
          foreground: Commons.Color.popups.text
          // `bar on` also makes this bar's background transparent so the
          // wool shows through; `bar off` puts the old background back.
          onToggled: root.sweaters(root.barKnitted ? "bar off" : "bar on")
        }
      }

      // Floating windows' titlebars, buttons redrawn on the wool.
      Item {
        width: parent.width
        height: Math.max(titlebarLabel.implicitHeight, titlebarSwitch.implicitHeight)

        Text {
          id: titlebarLabel
          anchors.left: parent.left
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: strings.t("knitTitlebars")
          color: Commons.Color.popups.text
          font.family: Commons.Style.font.family
          font.pixelSize: Commons.Style.font.body
        }
        ToggleSwitch {
          id: titlebarSwitch
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          checked: root.titlebarsKnitted
          foreground: Commons.Color.popups.text
          onToggled: root.sweaters(root.titlebarsKnitted ? "titlebar off" : "titlebar on")
        }
      }

      PanelSectionHeader {
        text: strings.t("width")
        foreground: Commons.Color.popups.text
      }
      ButtonGroup {
        options: root.widths
        value: root.widthValue
        foreground: Commons.Color.popups.text
        onChanged: function(v) { if (root.widths.indexOf(v) >= 0) root.sweaters("width " + v) }
      }

      PanelSectionHeader {
        text: strings.t("pattern")
        foreground: Commons.Color.popups.text
      }
      ButtonGroup {
        options: [
          { value: "by-app", label: strings.t("pattern.byApp") },
          { value: "zigzag", label: strings.t("pattern.zigzag") },
          { value: "plus", label: strings.t("pattern.plus") },
          { value: "none", label: strings.t("pattern.none") }
        ]
        value: root.patternValue
        foreground: Commons.Color.popups.text
        onChanged: function(v) { if (root.patterns.indexOf(v) >= 0) root.sweaters("pattern " + v) }
      }

      // The rest of the collection, and the user's own charts. Names the
      // quick row does not show are named here, so the choice stays visible.
      Button {
        width: parent.width
        bordered: true
        leftAlign: true
        foreground: Commons.Color.popups.text
        selected: root.allOpen
        text: (root.allOpen ? "▾ " : "▸ ") + strings.t("pattern.all")
              + (root.patterns.indexOf(root.patternValue) < 0
                 ? " · " + root.patternLabel(root.patternValue) : "")
        onClicked: root.allOpen = !root.allOpen
      }

      Flickable {
        id: allList
        width: parent.width
        visible: root.allOpen
        height: visible ? Math.min(allColumn.implicitHeight, Commons.Style.space(240)) : 0
        contentHeight: allColumn.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
          id: allColumn
          width: allList.width
          spacing: Commons.Style.space(6)

          Repeater {
            // Two shelves: plain patterns, then a sweater for each app.
            model: [
              { title: strings.t("pattern.patterns"), apps: false },
              { title: strings.t("pattern.apps"), apps: true }
            ]
            delegate: Column {
              id: shelf
              required property var modelData
              width: allColumn.width
              spacing: Commons.Style.space(4)
              readonly property var names:
                root.allPatterns.filter(n => root.isAppSweater(n) === shelf.modelData.apps)
              visible: names.length > 0

              PanelSectionHeader {
                text: shelf.modelData.title
                foreground: Commons.Color.popups.text
              }
              Flow {
                width: parent.width
                spacing: Commons.Style.space(4)
                Repeater {
                  model: shelf.names
                  delegate: Button {
                    required property string modelData
                    bordered: true
                    foreground: Commons.Color.popups.text
                    fontSize: Commons.Style.font.bodySmall
                    text: root.patternLabel(modelData)
                    selected: modelData === root.patternValue
                    onClicked: root.setPattern(modelData)
                  }
                }
              }
            }
          }
        }
      }

      PanelSectionHeader {
        text: strings.t("colours")
        foreground: Commons.Color.popups.text
      }
      ButtonGroup {
        options: [
          { value: "theme", label: strings.t("colours.theme") },
          { value: "app", label: strings.t("colours.app") }
        ]
        value: root.coloursValue
        foreground: Commons.Color.popups.text
        onChanged: function(v) { if (root.colourSources.indexOf(v) >= 0) root.sweaters("colours " + v) }
      }

      PanelSectionHeader {
        text: strings.t("inactive")
        foreground: Commons.Color.popups.text
      }
      ButtonGroup {
        options: [
          { value: "colour", label: strings.t("inactive.colour") },
          { value: "dim", label: strings.t("inactive.dim") },
          { value: "grey", label: strings.t("inactive.grey") }
        ]
        value: root.inactiveValue
        foreground: Commons.Color.popups.text
        onChanged: function(v) { if (root.looks.indexOf(v) >= 0) root.sweaters("inactive " + v) }
      }
    }
  }
}
