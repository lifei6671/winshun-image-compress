import QtQuick
import QtQuick.Controls.Basic

Item {
    id: chrome
    objectName: "windowChrome"
    required property var targetWindow
    required property color foreground
    required property string fontFamily
    required property int fontSize
    property string title: targetWindow.title
    property string titleObjectName: "windowTitle"
    readonly property int titleBarHeight: 48
    function toggleMaximized() {
        targetWindow.visibility === Window.Maximized ? targetWindow.showNormal() : targetWindow.showMaximized()
    }

    Item {
        objectName: "windowTitleBar"
        width: parent.width
        height: chrome.titleBarHeight
        MouseArea {
            width: Math.max(0, parent.width - captionButtons.width)
            height: parent.height
            onPressed: chrome.targetWindow.startSystemMove()
            onDoubleClicked: chrome.toggleMaximized()
        }
        Image {
            x: 16; y: 16; width: 16; height: 16
            source: "../assets/image-compress.png"
            smooth: false
        }
        Text {
            objectName: chrome.titleObjectName
            x: 48
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, parent.width - x - captionButtons.width - 12)
            text: chrome.title
            color: chrome.foreground
            opacity: chrome.targetWindow.active ? 1 : 0.4
            font.family: chrome.fontFamily
            font.pixelSize: chrome.fontSize
            elide: Text.ElideRight
        }
        Row {
            id: captionButtons
            anchors.right: parent.right
            component CaptionButton: Button {
                id: caption
                property bool closes: false
                width: 46; height: chrome.titleBarHeight
                font.family: "Segoe Fluent Icons"
                font.pixelSize: 10
                background: Rectangle {
                    color: caption.closes && (caption.hovered || caption.down) ? (caption.down ? "#e6c42b1c" : "#c42b1c")
                        : caption.down ? Qt.rgba(chrome.foreground.r, chrome.foreground.g, chrome.foreground.b, 0.04)
                        : caption.hovered ? Qt.rgba(chrome.foreground.r, chrome.foreground.g, chrome.foreground.b, 0.06) : "transparent"
                }
                contentItem: Text {
                    text: caption.text
                    font: caption.font
                    color: caption.closes && caption.hovered ? "#ffffff" : chrome.foreground
                    opacity: chrome.targetWindow.active ? 1 : 0.4
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
            CaptionButton { objectName: "captionMinimize"; text: "\uE921"; Accessible.name: "最小化"; onClicked: chrome.targetWindow.showMinimized() }
            CaptionButton {
                objectName: "captionMaximize"
                text: chrome.targetWindow.visibility === Window.Maximized ? "\uE923" : "\uE922"
                Accessible.name: chrome.targetWindow.visibility === Window.Maximized ? "还原" : "最大化"
                onClicked: chrome.toggleMaximized()
            }
            CaptionButton { objectName: "captionClose"; text: "\uE8BB"; closes: true; Accessible.name: "关闭窗口"; onClicked: chrome.targetWindow.close() }
        }
    }

    Repeater {
        model: [Qt.TopEdge, Qt.BottomEdge, Qt.LeftEdge, Qt.RightEdge,
                Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge,
                Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
        delegate: MouseArea {
            required property int modelData
            readonly property bool edgeLeft: (modelData & Qt.LeftEdge) !== 0
            readonly property bool edgeRight: (modelData & Qt.RightEdge) !== 0
            readonly property bool edgeTop: (modelData & Qt.TopEdge) !== 0
            readonly property bool edgeBottom: (modelData & Qt.BottomEdge) !== 0
            readonly property bool corner: (edgeLeft || edgeRight) && (edgeTop || edgeBottom)
            width: edgeLeft || edgeRight ? 6 : chrome.width - 12
            height: edgeTop || edgeBottom ? 6 : chrome.height - 12
            x: edgeLeft ? 0 : edgeRight ? chrome.width - width : 6
            y: edgeTop ? 0 : edgeBottom ? chrome.height - height : 6
            z: 10
            enabled: chrome.targetWindow.visibility !== Window.Maximized
            cursorShape: corner ? (edgeLeft === edgeTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                : edgeLeft || edgeRight ? Qt.SizeHorCursor : Qt.SizeVerCursor
            onPressed: chrome.targetWindow.startSystemResize(modelData)
        }
    }
}
