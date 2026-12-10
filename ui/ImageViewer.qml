import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: viewer
    objectName: "imagePreviewWindow"
    required property var theme
    width: 900; height: 680
    minimumWidth: 600; minimumHeight: 440
    flags: Qt.Window | Qt.FramelessWindowHint
    visible: false
    color: theme.page
    font.family: theme.font.family
    font.pixelSize: theme.bodySize
    property bool fitting: true
    property real zoom: 1
    readonly property real pixelRatio: Screen.devicePixelRatio
    readonly property real fitScale: Math.min(1, viewport.width * pixelRatio / Math.max(1, picture.implicitWidth), viewport.height * pixelRatio / Math.max(1, picture.implicitHeight))
    readonly property real imageScale: fitting ? fitScale : zoom
    readonly property bool imageReady: picture.status === Image.Ready
    function showImage(url, name) {
        title = "图片预览 - " + name
        fitting = true
        zoom = 1
        picture.source = url
        showNormal()
        raise()
        requestActivate()
    }
    function zoomBy(factor) {
        if (!imageReady) return
        const centreX = (viewport.contentX + viewport.width / 2 - picture.x) / imageScale
        const centreY = (viewport.contentY + viewport.height / 2 - picture.y) / imageScale
        zoom = Math.max(0.05, Math.min(16, imageScale * factor))
        fitting = false
        Qt.callLater(() => {
            viewport.contentX = Math.max(0, Math.min(viewport.contentWidth - viewport.width, picture.x + centreX * zoom - viewport.width / 2))
            viewport.contentY = Math.max(0, Math.min(viewport.contentHeight - viewport.height, picture.y + centreY * zoom - viewport.height / 2))
        })
    }
    onClosing: picture.source = ""
    Shortcut { sequence: "Escape"; onActivated: viewer.close() }
    WindowChrome {
        id: chrome
        anchors.fill: parent
        z: 10
        targetWindow: viewer
        foreground: viewer.theme.ink
        fontFamily: viewer.font.family
        fontSize: viewer.theme.captionSize
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        anchors.topMargin: chrome.titleBarHeight + 8
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Label { text: viewer.imageReady ? picture.implicitWidth + " × " + picture.implicitHeight : ""; color: viewer.theme.muted; font.pixelSize: viewer.theme.captionSize }
            Item { Layout.fillWidth: true }
            AppButton { theme: viewer.theme; text: "适应窗口"; enabled: viewer.imageReady; onClicked: viewer.fitting = true }
            AppButton { theme: viewer.theme; text: "100%"; enabled: viewer.imageReady; onClicked: { viewer.zoom = 1; viewer.fitting = false } }
            AppButton { objectName: "previewZoomOut"; theme: viewer.theme; text: "−"; enabled: viewer.imageReady && viewer.imageScale > 0.05; onClicked: viewer.zoomBy(0.8) }
            Label { text: viewer.imageReady ? Math.round(viewer.imageScale * 100) + "%" : ""; color: viewer.theme.ink; font.pixelSize: viewer.theme.captionSize; Layout.preferredWidth: 48; horizontalAlignment: Text.AlignHCenter }
            AppButton { objectName: "previewZoomIn"; theme: viewer.theme; text: "+"; enabled: viewer.imageReady && viewer.imageScale < 16; onClicked: viewer.zoomBy(1.25) }
        }
        Flickable {
            id: viewport
            objectName: "previewViewport"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentWidth: Math.max(width, picture.width)
            contentHeight: Math.max(height, picture.height)
            ScrollBar.vertical: AppScrollBar { theme: viewer.theme }
            ScrollBar.horizontal: AppScrollBar { theme: viewer.theme }
            Image {
                id: picture
                objectName: "previewImage"
                asynchronous: true
                cache: false
                x: Math.max(0, (viewport.width - width) / 2)
                y: Math.max(0, (viewport.height - height) / 2)
                width: implicitWidth * viewer.imageScale / viewer.pixelRatio
                height: implicitHeight * viewer.imageScale / viewer.pixelRatio
                smooth: viewer.imageScale < 1
                MouseArea {
                    anchors.fill: parent
                    cursorShape: viewport.dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    onDoubleClicked: { viewer.zoom = 1; viewer.fitting = !viewer.fitting }
                }
            }
            WheelHandler {
                target: null
                onWheel: event => { viewer.zoomBy(Math.pow(1.25, event.angleDelta.y / 120)); event.accepted = true }
            }
        }
    }
    Label {
        anchors.centerIn: parent
        visible: picture.status === Image.Loading || picture.status === Image.Error
        text: picture.status === Image.Error ? "无法预览此图片" : "正在加载…"
        font.pixelSize: viewer.theme.bodySize
        color: viewer.theme.muted
    }
}
