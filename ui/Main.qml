import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "imageToolWindow"
    width: 800
    height: 640
    minimumWidth: 680
    minimumHeight: 540
    visible: false
    title: "图片压缩与格式转换"
    readonly property bool darkMode: backend.dark
    readonly property color page: darkMode ? "#191919" : "#f9f9f9"
    readonly property color surface: darkMode ? "#222222" : "#ffffff"
    readonly property color control: darkMode ? "#2a2a2a" : "#f0f0f0"
    readonly property color hover: darkMode ? "#313131" : "#e8e8e8"
    readonly property color line: darkMode ? "#3a3a3a" : "#d9d9d9"
    readonly property color ink: darkMode ? "#eeeeee" : "#202020"
    readonly property color muted: darkMode ? "#b4b4b4" : "#646464"
    readonly property color accent: "#f76b15"
    readonly property color success: darkMode ? "#3dd68c" : "#218358"
    readonly property color error: darkMode ? "#ff9592" : "#ce2c31"
    color: page
    font.pixelSize: 14
    palette.window: page
    palette.windowText: ink
    palette.button: control
    palette.buttonText: ink
    palette.base: surface
    palette.text: ink
    palette.highlight: accent
    palette.highlightedText: "#ffffff"
    palette.mid: line
    palette.dark: line
    onClosing: function(event) {
        if (!backend.canClose) {
            event.accepted = false
            backend.close()
        }
    }

    component ActionButton: Button {
        id: button
        property bool primary: false
        implicitHeight: 34
        horizontalPadding: 14
        font.pixelSize: 14
        background: Rectangle {
            radius: 4
            color: !button.enabled ? win.control : button.primary ? win.accent : button.hovered ? win.hover : win.control
            border.width: button.activeFocus ? 0.5 : 0
            border.color: win.accent
            opacity: button.enabled ? 1 : 0.55
        }
        contentItem: Text {
            text: button.text
            font: button.font
            color: button.enabled ? (button.primary ? "#ffffff" : win.ink) : win.muted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component FieldCombo: ComboBox {
        id: combo
        implicitHeight: 36
        font.pixelSize: 14
        palette.light: win.hover
        palette.midlight: win.control
        palette.highlightedText: win.ink
        leftPadding: 12
        rightPadding: 30
        indicator: Text {
            x: combo.width - width - 12
            y: (combo.height - height) / 2
            text: "▾"
            font.pixelSize: 14
            color: win.muted
        }
        background: Rectangle {
            radius: 4
            color: combo.hovered ? win.hover : win.control
            opacity: combo.enabled ? 1 : 0.55
            border.width: combo.activeFocus ? 0.5 : 0
            border.color: win.accent
        }
        contentItem: Text {
            text: combo.displayText
            font: combo.font
            color: combo.enabled ? win.ink : win.muted
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 16
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Label { text: "图片压缩"; font.pixelSize: 18; font.weight: Font.DemiBold; color: win.ink }
            Item { Layout.fillWidth: true }
            ActionButton { text: "添加图片"; onClicked: backend.pickFiles() }
            ActionButton { text: "添加文件夹"; onClicked: backend.pickFolder() }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 76
            radius: 6
            color: imageDrop.containsDrag ? win.hover : win.surface
            border.width: imageDrop.containsDrag ? 0.5 : 0
            border.color: win.accent
            Label {
                anchors.centerIn: parent
                text: imageDrop.containsDrag ? "松开即可添加" : backend.autoDrop ? "拖入图片，自动压缩" : "拖入图片以添加"
                font.pixelSize: 14
                color: imageDrop.containsDrag ? win.accent : win.muted
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            ColumnLayout {
                Layout.preferredWidth: 160
                spacing: 6
                Label { text: "压缩方式"; color: win.muted; font.pixelSize: 12 }
                FieldCombo {
                    objectName: "compressionMode"
                    Layout.fillWidth: true
                    property var codes: ["smart", "lossless", "jpeg", "high", "extreme", "lossy"]
                    model: ["智能压缩", "严格无损", "高质量 JPEG", "高清压缩", "极限压缩", "自定义质量"]
                    currentIndex: codes.indexOf(backend.mode)
                    onActivated: backend.mode = codes[currentIndex]
                    Accessible.name: "压缩方式"
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Label { text: "输出格式"; color: win.muted; font.pixelSize: 12 }
                FieldCombo {
                    objectName: "outputFormat"
                    Layout.fillWidth: true
                    enabled: backend.mode !== "jpeg"
                    property var codes: ["auto", "png", "jpg", "webp", "avif", "heic", "tiff"]
                    model: ["原格式", "PNG", "JPG", "WebP", "AVIF", "HEIC", "TIFF"]
                    currentIndex: codes.indexOf(backend.outputFormat)
                    onActivated: backend.outputFormat = codes[currentIndex]
                    Accessible.name: "输出格式"
                }
            }
            ColumnLayout {
                Layout.preferredWidth: 116
                spacing: 6
                Label { text: "输出质量"; color: win.muted; font.pixelSize: 12 }
                SpinBox {
                    id: qualitySpin
                    objectName: "outputQuality"
                    Layout.fillWidth: true
                    implicitHeight: 36
                    from: 1
                    to: 95
                    value: backend.quality
                    enabled: backend.mode === "lossy" || backend.mode === "jpeg"
                    Binding {
                        target: qualitySpin.contentItem
                        property: "visible"
                        value: qualitySpin.enabled
                    }
                    Label {
                        objectName: "automaticQualityLabel"
                        anchors.fill: qualitySpin.contentItem
                        visible: !qualitySpin.enabled
                        text: backend.mode === "lossless" ? "—" : "自动"
                        font: qualitySpin.font
                        color: win.muted
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    editable: enabled
                    onValueModified: backend.quality = value
                    font.pixelSize: 14
                    background: Rectangle { radius: 4; color: win.control; opacity: parent.enabled ? 1 : 0.5 }
                    Accessible.name: "输出质量"
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            TextField {
                objectName: "outputFolder"
                Layout.fillWidth: true
                implicitHeight: 36
                text: backend.outputDir
                placeholderText: "保存到原图所在目录，文件名加后缀"
                color: win.ink
                placeholderTextColor: win.muted
                font.pixelSize: 14
                leftPadding: 12
                onTextEdited: backend.outputDir = text
                background: Rectangle {
                    radius: 4
                    color: win.control
                    border.width: parent.activeFocus ? 0.5 : 0
                    border.color: win.accent
                }
                Accessible.name: "输出文件夹"
            }
            ActionButton { text: "选择位置…"; onClicked: backend.pickOutput() }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 100
            radius: 6
            color: win.surface
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    implicitHeight: 34
                    spacing: 12
                    Label { text: "图片"; color: win.muted; font.pixelSize: 12; Layout.fillWidth: true }
                    Label { text: "原始大小"; color: win.muted; font.pixelSize: 12; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                    Label { text: "处理后"; color: win.muted; font.pixelSize: 12; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                    Label { text: "状态"; color: win.muted; font.pixelSize: 12; Layout.preferredWidth: 112; horizontalAlignment: Text.AlignRight }
                }
                ListView {
                    id: images
                    objectName: "imageList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.imageModel
                    focus: true
                    ScrollBar.vertical: ScrollBar { width: 6 }
                    delegate: Rectangle {
                        id: row
                        required property string rowId
                        required property string fileName
                        required property string sourcePath
                        required property string beforeSize
                        required property string afterSize
                        required property string stateText
                        required property string detailText
                        required property bool failed
                        required property bool finished
                        required property int index
                        width: images.width
                        height: 44
                        color: backend.selectedIds.indexOf(rowId) >= 0 ? win.hover : mouse.containsMouse ? win.control : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Label { text: row.fileName; color: win.ink; elide: Text.ElideMiddle; font.pixelSize: 14; Layout.fillWidth: true }
                            Label { text: row.beforeSize; color: win.muted; font.pixelSize: 14; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                            Label { text: row.afterSize; color: win.ink; font.pixelSize: 14; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                            Label { text: row.stateText; color: row.failed ? win.error : row.finished ? win.success : win.muted; elide: Text.ElideRight; font.pixelSize: 12; Layout.preferredWidth: 112; horizontalAlignment: Text.AlignRight }
                        }
                        MouseArea {
                            id: mouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: function(event) { images.currentIndex = row.index; images.forceActiveFocus(); backend.select(row.rowId, (event.modifiers & Qt.ControlModifier) !== 0) }
                            onDoubleClicked: backend.openFolder()
                        }
                        ToolTip.visible: mouse.containsMouse
                        ToolTip.delay: 700
                        ToolTip.text: row.detailText
                    }
                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Down || event.key === Qt.Key_Up) {
                            currentIndex = Math.max(0, Math.min(count - 1, currentIndex + (event.key === Qt.Key_Down ? 1 : -1)))
                            if (currentItem) backend.select(currentItem.rowId, false)
                            event.accepted = true
                        }
                    }
                    Keys.onReturnPressed: backend.openFolder()
                    Label {
                        anchors.centerIn: parent
                        visible: images.count === 0
                        text: "尚未添加图片"
                        font.pixelSize: 14
                        color: win.muted
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: backend.count > 0
            text: backend.summary
            color: win.muted
            font.pixelSize: 12
        }
        Label {
            Layout.fillWidth: true
            visible: backend.notice.length > 0
            text: backend.notice
            color: win.muted
            font.pixelSize: 12
            elide: Text.ElideMiddle
            ToolTip.visible: noticeHover.hovered
            ToolTip.text: backend.notice
            HoverHandler { id: noticeHover }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            CheckBox {
                id: autoCompress
                text: "拖入后自动压缩"
                checked: backend.autoDrop
                onToggled: backend.autoDrop = checked
                font.pixelSize: 12
                spacing: 8
                leftPadding: 0
                indicator: Rectangle {
                    implicitWidth: 16
                    implicitHeight: 16
                    x: autoCompress.leftPadding
                    y: (autoCompress.height - height) / 2
                    radius: 3
                    color: autoCompress.checked ? win.accent : win.control
                    border.width: 0.5
                    border.color: autoCompress.activeFocus ? win.accent : autoCompress.checked ? win.accent : win.line
                    Text {
                        anchors.centerIn: parent
                        text: autoCompress.checked ? "✓" : ""
                        font.pixelSize: 14
                        color: "#ffffff"
                    }
                }
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: "清空"; enabled: backend.count > 0 && !backend.busy; onClicked: backend.clear() }
            ActionButton { text: "打开文件夹"; enabled: backend.count > 0; onClicked: backend.openFolder() }
            ActionButton { text: "停止"; visible: backend.busy; onClicked: backend.stop() }
            ActionButton { text: backend.busy ? "处理中…" : "开始处理"; primary: true; enabled: backend.count > 0 && !backend.busy; onClicked: backend.start() }
        }
    }
    DropArea {
        id: imageDrop
        objectName: "imageDropArea"
        anchors.fill: parent
        onEntered: function(event) { event.accepted = event.hasUrls }
        onDropped: function(event) {
            if (event.hasUrls) {
                backend.dropUrls(event.urls)
                event.acceptProposedAction()
            }
        }
    }
}
