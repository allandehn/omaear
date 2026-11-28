import QtQuick

// Inline Tier 2/3 loading indicator: monospace Braille spinner with an optional
// 200 ms delay (so fast cached transitions never flash) and static frame under
// reduceMotion. Starts no timer unless visible and active.
Item {
    id: root
    property bool active: false
    property string label: ""
    property int delayMs: 0
    property color glyphColor: theme.accent
    property color labelColor: theme.dim
    property int pixelSize: theme.body

    property bool shown: false
    property int frame: 0
    readonly property var frames: ["\u280b", "\u2819", "\u2839", "\u2838", "\u283c", "\u2834", "\u2826", "\u2827", "\u2807", "\u280f"]

    visible: shown
    implicitWidth: row.implicitWidth
    implicitHeight: row.implicitHeight
    Accessible.role: Accessible.Indicator
    Accessible.name: root.label.length > 0 ? root.label : "Loading"

    function syncDelay() {
        if (!active) {
            delayTimer.stop()
            shown = false
            frame = 0
        } else if (delayMs <= 0) {
            shown = true
        } else if (!shown) {
            delayTimer.restart()
        }
    }

    onActiveChanged: syncDelay()
    onDelayMsChanged: syncDelay()
    Component.onCompleted: syncDelay()

    Timer {
        id: delayTimer
        interval: Math.max(1, root.delayMs)
        repeat: false
        onTriggered: if (root.active) root.shown = true
    }

    Timer {
        id: stepTimer
        interval: 110
        repeat: true
        running: root.visible && root.active && !theme.reduceMotion
        onTriggered: root.frame = (root.frame + 1) % root.frames.length
    }

    Row {
        id: row
        spacing: root.label.length > 0 ? 6 : 0
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: theme.reduceMotion ? root.frames[0] : root.frames[root.frame]
            font.family: "monospace"
            font.pixelSize: root.pixelSize
            font.weight: Font.Normal
            color: root.glyphColor
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: root.label.length > 0
            text: root.label
            font.family: "monospace"
            font.pixelSize: theme.caption
            font.weight: Font.Normal
            color: root.labelColor
        }
    }
}
