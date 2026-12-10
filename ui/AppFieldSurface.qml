import QtQuick

Item {
    id: field
    required property var theme
    property bool focused: false
    property bool hovered: false
    readonly property color fieldTone: !enabled && theme.tactile ? theme.page
        : theme.tactile ? (focused || hovered ? Qt.tint(theme.tone("inputFocused", theme.control), theme.darkMode ? "#05ffffff" : "#59ffffff") : theme.tone("inputFocused", theme.control))
        : focused ? theme.tone("inputFocused", theme.control) : hovered ? theme.hover : theme.control
    Rectangle {
        visible: field.theme.tactile
        y: 0.5; width: parent.width; height: parent.height
        radius: field.theme.controlRadius
        color: field.theme.darkMode ? "#0bffffff" : "#bfffffff"
    }
    Rectangle {
        anchors.fill: parent
        radius: field.theme.controlRadius
        color: field.theme.tactile && field.enabled ? Qt.tint(field.fieldTone, field.theme.darkMode ? "#57000000" : "#1d463019") : field.fieldTone
    }
    Rectangle {
        visible: field.theme.tactile
        y: 0.5; width: parent.width; height: parent.height - 0.5
        radius: field.theme.controlRadius
        gradient: Gradient {
            GradientStop { position: 0; color: field.enabled ? Qt.tint(field.fieldTone, field.theme.darkMode ? "#1a000000" : "#06463019") : field.fieldTone }
            GradientStop { position: 4 / Math.max(8, field.height - 0.5); color: field.fieldTone }
            GradientStop { position: 1; color: field.fieldTone }
        }
    }
    Rectangle {
        anchors.fill: parent
        radius: field.theme.controlRadius
        color: "transparent"
        border.width: 0.5
        border.color: field.focused && field.enabled && field.theme.tactile
            ? Qt.rgba(field.theme.faint.r, field.theme.faint.g, field.theme.faint.b, 0.6)
            : field.theme.controlEdge
    }
    Rectangle {
        visible: field.focused && field.enabled && !field.theme.tactile
        anchors.bottom: parent.bottom
        x: 0.5; width: parent.width - 1; height: 2
        color: field.theme.accent
    }
}
