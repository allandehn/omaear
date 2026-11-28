import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Button {
    id: control
    property string tip: ""
    property string caption: ""
    property color glyph: enabled ? theme.foreground : theme.muted
    // Small notice dot at the top-right of the icon (e.g. an update on Info).
    property bool dot: false
    // Tier 3 in-button busy state: replaces icon/caption with BusyMark and absorbs clicks.
    property bool busy: false
    readonly property var busyMarkItem: busyMark
    // Keyboard navigation ring (shelf top bar / player bar). Set by Main.qml.
    property bool kbdFocus: false

    // Arrow/Tab navigation is driven by Main.qml; buttons never take Qt focus.
    focusPolicy: Qt.NoFocus
    onVisibleChanged: if (!visible) kbdFocus = false
    onBusyChanged: if (contentItem) contentItem.visible = !busy
    Component.onCompleted: if (contentItem) contentItem.visible = !busy

    flat: true
    hoverEnabled: true
    text: caption
    display: caption.length > 0 && (icon.name.length > 0 || icon.source.toString().length > 0) ? AbstractButton.TextBesideIcon
           : caption.length > 0 ? AbstractButton.TextOnly
           : AbstractButton.IconOnly
    font.family: "monospace"
    font.pixelSize: theme.body
    font.weight: Font.Normal
    font.capitalization: Font.MixedCase
    icon.color: glyph
    Material.foreground: glyph
    icon.width: 18 * theme.textScale
    icon.height: 18 * theme.textScale
    spacing: 4
    leftPadding: caption.length > 0 ? 8 : 6
    rightPadding: leftPadding
    topPadding: 6
    bottomPadding: 6
    implicitWidth: Math.max(36 * theme.textScale, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: 36 * theme.textScale

    background: Rectangle {
        radius: theme.rButton
        color: !control.enabled ? "transparent"
             : control.down ? Qt.rgba(theme.selection.r, theme.selection.g, theme.selection.b, 0.65)
             : control.hovered || control.kbdFocus ? Qt.rgba(theme.selection.r, theme.selection.g, theme.selection.b, 0.45)
             : "transparent"
        border.width: control.kbdFocus ? 1 : 0
        border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.55)
    }

    HoverHandler {
        enabled: control.enabled
        cursorShape: Qt.PointingHandCursor
    }

    Rectangle {
        visible: control.dot
        width: Math.round(7 * theme.textScale)
        height: width
        radius: width / 2
        color: theme.accent
        border.color: theme.background
        border.width: 1
        x: control.width / 2 + control.icon.width / 2 - width * 0.6
        y: control.height / 2 - control.icon.height / 2 - height * 0.4
    }

    BusyMark {
        id: busyMark
        anchors.centerIn: parent
        active: control.busy
        glyphColor: theme.accent
        pixelSize: Math.max(theme.body, Math.round(control.icon.height))
    }

    MouseArea {
        anchors.fill: parent
        visible: control.busy
        enabled: control.busy
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        cursorShape: Qt.WaitCursor
        onPressed: function(mouse) { mouse.accepted = true }
        onClicked: function(mouse) { mouse.accepted = true }
    }

    AppTip {
        visible: control.hovered && !control.down && !control.busy && control.tip.length > 0
                 && (typeof win === "undefined" || !win || win.active)
        text: control.tip
    }
}
