import QtQuick

Rectangle {
    required property var theme
    property bool checked: false
    width: 18; height: 18
    radius: theme.rounded ? 3 : 0
    color: theme.tone("inputFocused", theme.control)
    border.width: 0.5
    border.color: checked ? theme.accent : theme.faint
    Text {
        anchors.centerIn: parent
        text: parent.checked ? "\uE73E" : ""
        font.family: "Segoe Fluent Icons"
        font.pixelSize: 14
        color: parent.theme.accent
    }
}
