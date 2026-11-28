import QtQuick
import QtQuick.Controls

ToolTip {
    id: tip
    property bool followPointer: false
    property bool targetActive: false
    property real anchorX: 0
    property real anchorY: 0
    property real pinnedX: 0
    property real pinnedY: 0
    property bool pinnedReady: false
    property real lastMoveX: -1
    property real lastMoveY: -1
    property real pointerOffsetY: 22

    margins: 8
    delay: followPointer ? 0 : 400
    enabled: false
    font.family: "monospace"
    font.pixelSize: theme.bodySmall
    font.weight: Font.Normal
    leftPadding: 10
    rightPadding: 10
    topPadding: 6
    bottomPadding: 6
    x: {
        if (!parent)
            return 0
        var desired = followPointer ? Math.round(pinnedX - width / 2)
                                    : Math.round((parent.width - width) / 2)
        if (typeof win === "undefined" || !win || !tip.visible)
            return desired
        var px = parent.mapToItem(null, desired, 0).x
        var clamped = Math.max(8, Math.min(px, win.width - width - 8))
        return desired + (clamped - px)
    }
    y: {
        if (!parent || typeof win === "undefined" || !win || !tip.visible)
            return followPointer ? Math.round(pinnedY + pointerOffsetY) : -implicitHeight - 8
        if (followPointer) {
            var pointerSceneY = parent.mapToItem(null, 0, pinnedY).y
            var desiredBelow = Math.round(pinnedY + pointerOffsetY)
            var desired = (pointerSceneY + pointerOffsetY + implicitHeight > win.height - 8)
                ? Math.round(pinnedY - implicitHeight - 12)
                : desiredBelow
            var wy = pointerSceneY + (desired - pinnedY)
            var clampedY = Math.max(8, Math.min(wy, win.height - implicitHeight - 8))
            return desired + (clampedY - wy)
        }
        var py = parent.mapToItem(null, 0, 0).y
        var d = py < implicitHeight + 16 ? parent.height + 8 : -implicitHeight - 8
        var wy2 = py + d
        var clamped2 = Math.max(8, Math.min(wy2, win.height - implicitHeight - 8))
        return d + (clamped2 - wy2)
    }

    property Transition enterAnim: Transition {
        NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: 80; easing.type: Easing.OutCubic }
    }
    property Transition exitAnim: Transition {
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: 100; easing.type: Easing.OutCubic }
    }

    enter: theme.reduceMotion ? null : enterAnim
    exit: theme.reduceMotion ? null : exitAnim

    Timer {
        id: dwellTimer
        interval: 400
        repeat: false
        onTriggered: {
            if (!tip.followPointer || !tip.targetActive || tip.text.length === 0)
                return
            tip.pinnedX = tip.anchorX
            tip.pinnedY = tip.anchorY
            tip.pinnedReady = true
            tip.open()
        }
    }

    function hideNow() {
        dwellTimer.stop()
        exit = null
        if (visible) {
            close()
            if (visible)
                opacity = 0
        }
        exit = Qt.binding(function() { return theme.reduceMotion ? null : exitAnim })
    }

    function onPointerMoved() {
        if (!followPointer || !targetActive || visible)
            return
        if (Math.abs(anchorX - lastMoveX) > 3 || Math.abs(anchorY - lastMoveY) > 3) {
            lastMoveX = anchorX
            lastMoveY = anchorY
            dwellTimer.restart()
        }
    }

    onTargetActiveChanged: {
        if (!followPointer)
            return
        if (targetActive && text.length > 0) {
            lastMoveX = anchorX
            lastMoveY = anchorY
            dwellTimer.restart()
        } else {
            dwellTimer.stop()
            if (visible)
                close()
        }
    }
    onTextChanged: {
        if (followPointer && text.length === 0) {
            dwellTimer.stop()
            if (visible)
                close()
        }
    }
    onAnchorXChanged: onPointerMoved()
    onAnchorYChanged: onPointerMoved()

    onAboutToShow: {
        tip.opacity = 1
        if (followPointer && !pinnedReady) {
            pinnedX = anchorX
            pinnedY = anchorY
            pinnedReady = true
        }
        if (typeof win !== "undefined" && win && win.claimTip)
            win.claimTip(tip)
    }
    onClosed: {
        pinnedReady = false
        if (typeof win !== "undefined" && win && win.clearTipClosed)
            win.clearTipClosed(tip)
    }

    Connections {
        target: typeof win !== "undefined" ? win : null
        function onActiveChanged() {
            if (win && !win.active)
                tip.hideNow()
        }
    }

    // Long text (e.g. a full episode title or explore summary) wraps inside the window.
    width: Math.min(implicitWidth, (typeof win !== "undefined" && win ? win.width : 600) - 24)

    contentItem: Text {
        wrapMode: Text.Wrap
        text: tip.text
        font: tip.font
        color: theme.tooltipFg
    }

    background: Rectangle {
        color: theme.tooltipBg
        border.color: theme.tooltipBorder
        border.width: 1
        radius: Math.min(theme.rounding, Math.floor(height / 2))
    }
}
