import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: control
    required property var theme
    implicitHeight: theme.controlHeight
    font.family: theme.font.family
    font.pixelSize: theme.bodySize
    opacity: enabled ? 1 : theme.disabledOpacity
    flat: true
    leftPadding: 12
    rightPadding: 34
    background: AppFieldSurface { theme: control.theme; focused: control.activeFocus || control.popup.visible; hovered: control.hovered }
    contentItem: Text {
        text: control.displayText
        font: control.font
        color: control.enabled || !control.theme.tactile ? control.theme.ink : control.theme.faint
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    indicator: Text {
        x: control.mirrored ? 12 : control.width - width - 12
        y: (control.height - height) / 2
        text: "\uE70D"
        font.family: "Segoe Fluent Icons"
        font.pixelSize: 14
        color: control.enabled ? control.theme.muted : control.theme.faint
    }
    delegate: ItemDelegate {
        id: option
        required property int index
        width: ListView.view ? ListView.view.width : control.width
        height: control.theme.menuItemHeight
        text: control.textAt(index)
        highlighted: control.highlightedIndex === index
        hoverEnabled: true
        font.family: control.font.family
        font.pixelSize: control.theme.bodySize
        font.weight: control.currentIndex === index ? Font.DemiBold : Font.Normal
        contentItem: Text { text: option.text; font: option.font; color: control.theme.ink; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight }
        background: Rectangle {
            color: option.highlighted || option.hovered ? control.theme.menuHover : "transparent"
            radius: control.theme.menuItemRadius
            border.width: option.visualFocus ? 0.5 : 0
            border.color: control.theme.tone("accentLine", control.theme.accent)
        }
    }
    popup: Popup {
        y: control.height + 4
        width: control.width
        height: Math.min(280, contentItem.implicitHeight + topPadding + bottomPadding)
        topMargin: 6; bottomMargin: 6
        padding: control.theme.menuPadding
        font: control.font
        contentItem: ListView {
            implicitHeight: contentHeight
            clip: true
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { theme: control.theme }
        }
        background: Rectangle {
            color: control.theme.menuBackground
            radius: control.theme.menuRadius
            border.width: 0.5
            border.color: control.theme.menuEdge
        }
    }
}
