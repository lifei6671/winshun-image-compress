import QtQuick
import QtQuick.Controls.Basic

ToolTip {
    id: tip
    required property var theme
    font.family: theme.font.family
    font.pixelSize: theme.captionSize
    horizontalPadding: 10
    verticalPadding: 6
    width: Math.min(440, theme.width - 24, contentItem.implicitWidth + leftPadding + rightPadding)
    contentItem: Text { text: tip.text; font: tip.font; color: tip.theme.ink; wrapMode: Text.Wrap }
    background: Rectangle { color: tip.theme.menuBackground; radius: tip.theme.menuRadius; border.width: 0.5; border.color: tip.theme.menuEdge }
}
