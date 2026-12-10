import QtQuick
import QtQuick.Controls.Basic

Button {
    required property var theme
    property bool primary: false
    readonly property color primaryFill: theme.accentFill
    id: button
    property bool subtle: false
    implicitHeight: theme.controlHeight
    horizontalPadding: 12
    font.family: theme.font.family
    font.pixelSize: theme.bodySize
    font.weight: Font.Normal
    opacity: theme.tactile || enabled ? 1 : 0.45
    readonly property bool bare: subtle && !hovered && !down
    readonly property real contentOffsetY: theme.tactile && !bare && enabled ? (down ? 1 : -1) : 0
    readonly property color foreground: theme.tactile
        ? !enabled ? theme.faint : primary ? theme.accentText : down || hovered ? theme.ink : theme.darkMode ? "#d8d3cc" : theme.muted
        : primary && enabled ? theme.accentText : theme.ink
    readonly property color faceTop: !enabled ? (theme.darkMode ? "#38383b" : "#f1ede7")
        : primary ? down ? Qt.darker(primaryFill, 1.12) : Qt.lighter(primaryFill, 1.05)
        : down ? (theme.darkMode ? "#2f2f32" : "#ece7e0") : theme.control
    readonly property color faceBottom: !enabled ? faceTop : primary ? primaryFill
        : down ? (theme.darkMode ? "#343437" : "#f1ede7") : theme.darkMode ? "#4a4a4f" : "#f6f3ee"
    background: Item {
        // Geometry and state colours follow Win顺's tactile KeySurface.
        Rectangle {
            visible: theme.tactile && !button.bare && button.enabled && !button.down
            x: theme.controlRadius * 0.6
            y: parent.height
            width: parent.width - 2 * x
            height: 0.5
            color: theme.darkMode ? "#8c000000" : "#4d463019"
            opacity: 0.1
        }
        Rectangle {
            visible: theme.tactile && !button.bare
            anchors.fill: parent
            radius: theme.controlRadius
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.tint(button.faceTop, theme.controlEdge) }
                GradientStop { position: 1; color: Qt.tint(button.faceBottom, button.down || !button.enabled ? theme.controlEdge : theme.darkMode ? "#91000000" : "#39463019") }
            }
        }
        Rectangle {
            visible: theme.tactile && !button.bare
            x: 0.5; y: 0.5
            width: parent.width - 1; height: parent.height - 1
            radius: Math.max(0, theme.controlRadius - 0.5)
            color: !button.enabled ? button.faceTop : theme.darkMode ? "#2a2a2d" : "#dfd8cd"
        }
        Rectangle {
            visible: theme.tactile && !button.bare && button.enabled
            x: 0.5; y: 0.5
            width: parent.width - 1; height: parent.height - 1 - (button.down ? 0 : 2)
            radius: Math.max(0, theme.controlRadius - 0.5)
            color: button.down ? Qt.tint(button.faceTop, theme.darkMode ? "#38000000" : "#16463019")
                : Qt.tint(button.faceTop, theme.darkMode ? "#2bffffff" : "#ffffff")
        }
        Rectangle {
            visible: theme.tactile && !button.bare
            x: 0.5; y: !button.enabled ? 0.5 : button.down ? 2.5 : 1
            width: parent.width - 1
            height: parent.height - 1 - (button.enabled ? 2 + (button.down ? 0 : 0.5) : 0)
            radius: Math.max(0, theme.controlRadius - 0.5)
            gradient: Gradient {
                GradientStop { position: 0; color: button.faceTop }
                GradientStop { position: 1; color: button.faceBottom }
            }
        }
        Rectangle {
            visible: !theme.tactile
            anchors.fill: parent
            radius: theme.controlRadius
            color: button.subtle ? (button.down ? theme.tone("pressed", theme.hover) : button.hovered ? theme.tone("hover", theme.hover) : "transparent")
                : button.primary && button.enabled ? (button.down ? Qt.darker(button.primaryFill, 1.12) : button.hovered ? Qt.lighter(button.primaryFill, 1.05) : button.primaryFill)
                : button.down ? theme.tone("controlPressed", theme.darkMode ? "#323232" : "#f0f0f0") : button.hovered ? theme.hover : theme.control
            border.width: button.subtle ? 0 : 0.5
            border.color: theme.controlEdge
        }
        Rectangle {
            visible: button.activeFocus
            anchors.fill: parent
            anchors.margins: -2
            radius: theme.rounded ? theme.controlRadius + 2 : 0
            color: "transparent"
            border.width: 0.5
            border.color: theme.ink
        }
    }
    contentItem: Item {
        implicitWidth: buttonLabel.implicitWidth
        implicitHeight: buttonLabel.implicitHeight
        Text {
            id: buttonLabel
            objectName: "actionButtonLabel"
            anchors.centerIn: parent
            anchors.verticalCenterOffset: button.contentOffsetY
            text: button.text
            font: button.font
            color: button.foreground
        }
    }
}
