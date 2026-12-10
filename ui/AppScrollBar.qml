import QtQuick
import QtQuick.Controls.Basic

ScrollBar {
    id: bar
    required property var theme
    implicitWidth: 14
    implicitHeight: 14
    padding: 0
    minimumSize: 0.08
    contentItem: Item {
        implicitWidth: 14; implicitHeight: 14
        Rectangle {
            anchors.centerIn: parent
            width: bar.orientation === Qt.Vertical ? bar.pressed || bar.hovered ? 6 : 3 : parent.width
            height: bar.orientation === Qt.Horizontal ? bar.pressed || bar.hovered ? 6 : 3 : parent.height
            radius: bar.theme.rounded ? 3 : 0
            color: bar.pressed || bar.hovered ? bar.theme.muted : Qt.rgba(bar.theme.faint.r, bar.theme.faint.g, bar.theme.faint.b, 0.45)
            opacity: bar.size < 1 ? 1 : 0
        }
    }
    background: Item { }
}
