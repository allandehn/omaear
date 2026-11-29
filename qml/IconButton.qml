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
    // Tier 3 in-button busy state. Icon-only buttons keep their normal glyph
    // (one Braille frame at icon size reads as a blob). Non-clickable busy
    // buttons are dimmed like a disabled control; busyClickable ones (e.g.
    // Play/Pause while buffering) stay bright and keep receiving clicks.
    // Text buttons may hide the label and show BusyMark.
    property bool busy: false
    property bool busyClickable: false
    readonly property bool iconOnly: caption.length === 0
    readonly property color effectiveGlyph: (!enabled || (busy && iconOnly && !busyClickable)) ? theme.muted : glyph
    readonly property var busyMarkItem: busyMark
    readonly property var tipItem: buttonTip
    // Keyboard navigation ring (shelf top bar / player bar). Set by Main.qml.
    property bool kbdFocus: false

    // Arrow/Tab navigation is driven by Main.qml; buttons never take Qt focus.
    focusPolicy: Qt.NoFocus
    onVisibleChanged: if (!visible) kbdFocus = false
    function syncContent() {
        if (contentItem)
            contentItem.visible = !(busy && !iconOnly)
    }
    onBusyChanged: syncContent()
    onCaptionChanged: syncContent()
    Component.onCompleted: syncContent()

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
    icon.color: effectiveGlyph
    Material.foreground: effectiveGlyph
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
        color: !control.enabled || (control.busy && !control.busyClickable) ? "transparent"
             : control.down ? Qt.rgba(theme.selection.r, theme.selection.g, theme.selection.b, 0.65)
             : control.hovered || control.kbdFocus ? Qt.rgba(theme.selection.r, theme.selection.g, theme.selection.b, 0.45)
             : "transparent"
        border.width: control.kbdFocus ? 1 : 0
        border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.55)
    }

    HoverHandler {
        enabled: control.enabled && (!control.busy || control.busyClickable)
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
        // Braille is for text buttons only; icon-only keeps the dimmed glyph.
        active: control.busy && !control.iconOnly
        glyphColor: theme.accent
        pixelSize: Math.max(theme.body, Math.round(control.icon.height))
    }

    MouseArea {
        anchors.fill: parent
        visible: control.busy && !control.busyClickable
        enabled: visible
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        cursorShape: Qt.WaitCursor
        onPressed: function(mouse) { mouse.accepted = true }
        onClicked: function(mouse) { mouse.accepted = true }
    }

    AppTip {
        id: buttonTip
        visible: control.hovered && !control.down && (!control.busy || control.busyClickable) && control.tip.length > 0
                 && (typeof win === "undefined" || !win || win.active)
        text: control.tip
    }
}
