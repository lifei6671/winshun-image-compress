import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "imageToolWindow"
    width: 800
    height: 688
    minimumWidth: 680
    minimumHeight: 588
    visible: false
    flags: Qt.Window | Qt.FramelessWindowHint
    title: "图片压缩与格式转换"
    UiTheme { id: uiTheme; appearance: backend.appearance }
    readonly property var look: uiTheme.look
    readonly property bool darkMode: uiTheme.darkMode
    readonly property int sizeStep: uiTheme.sizeStep
    readonly property int bodySize: uiTheme.bodySize
    readonly property int captionSize: uiTheme.captionSize
    readonly property int displaySize: uiTheme.displaySize
    readonly property int controlHeight: uiTheme.controlHeight
    readonly property bool tactile: uiTheme.tactile
    readonly property bool rounded: uiTheme.rounded
    readonly property real controlRadius: uiTheme.controlRadius
    readonly property real cardRadius: uiTheme.cardRadius
    readonly property color page: uiTheme.page
    readonly property color surface: uiTheme.surface
    readonly property color control: uiTheme.control
    readonly property color hover: uiTheme.hover
    readonly property color line: uiTheme.line
    readonly property color controlEdge: uiTheme.controlEdge
    readonly property color ink: uiTheme.ink
    readonly property color muted: uiTheme.muted
    readonly property color faint: uiTheme.faint
    readonly property color accent: uiTheme.accent
    readonly property color accentFill: uiTheme.accentFill
    readonly property color accentText: uiTheme.accentText
    readonly property color textSelection: uiTheme.textSelection
    readonly property color danger: uiTheme.danger
    readonly property color success: uiTheme.success
    readonly property real disabledOpacity: uiTheme.disabledOpacity
    readonly property int menuItemHeight: uiTheme.menuItemHeight
    readonly property int menuPadding: uiTheme.menuPadding
    readonly property real menuRadius: uiTheme.menuRadius
    readonly property real menuItemRadius: uiTheme.menuItemRadius
    readonly property color menuBackground: uiTheme.menuBackground
    readonly property color menuHover: uiTheme.menuHover
    readonly property color menuEdge: uiTheme.menuEdge
    function tone(name, fallback) { return uiTheme.tone(name, fallback) }
    readonly property color error: danger
    color: page
    font.pixelSize: bodySize
    palette.window: page
    palette.windowText: ink
    palette.button: control
    palette.buttonText: ink
    palette.base: surface
    palette.text: ink
    palette.highlight: accent
    palette.highlightedText: darkMode ? "#202020" : "#ffffff"
    palette.mid: line
    palette.dark: line
    onClosing: function(event) {
        if (!backend.canClose) {
            event.accepted = false
            Qt.callLater(() => backend.close())
        }
    }

    WindowChrome {
        id: windowChrome
        anchors.fill: parent
        z: 10
        targetWindow: win
        foreground: win.ink
        fontFamily: win.font.family
        fontSize: win.captionSize
    }
    ImageViewer { id: pictureViewer; theme: win }
    Connections {
        target: backend
        function onImagePreviewRequested(source, title) { pictureViewer.showImage(source, title) }
    }

    readonly property string operation: backend.converting ? "转换" : "压缩"
    component OperationTab: TabButton {
        id: tab
        implicitHeight: win.controlHeight - 2 * tabs.padding
        hoverEnabled: true
        contentItem: Text {
            text: tab.text
            font.pixelSize: win.bodySize
            font.weight: tab.checked ? Font.DemiBold : Font.Normal
            color: tab.checked || tab.hovered ? win.ink : win.muted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: win.controlRadius
            color: tab.checked ? (win.darkMode ? "#484848" : "#ffffff")
                               : tab.hovered ? win.hover : "transparent"
            border.width: tab.checked || tab.visualFocus ? 0.5 : 0
            border.color: tab.visualFocus ? win.accent : win.darkMode ? "#606060" : "#d9d9d9"
        }
    }

    component ActionButton: AppButton { theme: win }

    component FieldCombo: AppComboBox { theme: win }
    component SvgDimension: TextField {
        Layout.preferredWidth: 110
        implicitHeight: win.controlHeight
        placeholderText: "自动"
        placeholderTextColor: win.muted
        color: win.ink
        font.pixelSize: win.bodySize
        horizontalAlignment: Text.AlignHCenter
        selectByMouse: true
        selectionColor: win.textSelection
        selectedTextColor: win.ink
        validator: IntValidator { bottom: 1; top: 32768 }
        inputMethodHints: Qt.ImhDigitsOnly
        onTextEdited: svgSize.updateSize()
        background: AppFieldSurface { theme: win; focused: parent.activeFocus; hovered: parent.hovered }
    }

    ColumnLayout {
        objectName: "mainContent"
        anchors.fill: parent
        anchors.margins: 20
        anchors.topMargin: windowChrome.titleBarHeight + 20
        spacing: win.height < 640 ? 10 : 14
        Label { text: "图片工具"; font.pixelSize: win.displaySize; font.weight: Font.Bold; color: win.ink }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TabBar {
                id: tabs
                objectName: "operationTabs"
                Layout.preferredWidth: 12 * win.bodySize + 8
                Layout.preferredHeight: win.controlHeight
                padding: 3
                spacing: 2
                currentIndex: backend.converting ? 1 : 0
                onCurrentIndexChanged: if (currentIndex >= 0) backend.converting = currentIndex === 1
                background: Rectangle {
                    radius: win.rounded ? win.controlRadius + tabs.padding : 0
                    color: win.darkMode ? "#191919" : "#e8e8e8"
                    border.width: 0.5
                    border.color: win.darkMode ? "#313131" : "#d9d9d9"
                }
                OperationTab { objectName: "compressTab"; text: "图片压缩" }
                OperationTab { objectName: "convertTab"; text: "格式转换" }
            }
            Item { Layout.fillWidth: true }
            ActionButton { objectName: "addImages"; text: "添加图片"; onClicked: backend.pickFiles() }
            ActionButton { objectName: "addFolder"; text: "添加文件夹"; onClicked: backend.pickFolder() }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: svgSize.visible || win.height < 640 ? 44 : 68
            radius: 6
            color: imageDrop.containsDrag ? win.hover : win.surface
            border.width: imageDrop.containsDrag ? 0.5 : 0
            border.color: win.accent
            Label {
                anchors.centerIn: parent
                text: imageDrop.containsDrag ? "松开即可添加" : backend.autoDrop ? "拖入图片，自动" + win.operation : "拖入图片以添加"
                font.pixelSize: win.bodySize
                color: imageDrop.containsDrag ? win.accent : win.muted
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            ColumnLayout {
                visible: !backend.converting
                Layout.fillWidth: true
                spacing: 6
                Label { text: "压缩方式"; color: win.muted; font.pixelSize: win.captionSize }
                FieldCombo {
                    objectName: "compressionMode"
                    Layout.fillWidth: true
                    property var codes: ["smart", "lossless", "high", "extreme", "lossy"]
                    model: ["智能压缩", "严格无损", "高清压缩", "极限压缩", "自定义质量"]
                    currentIndex: codes.indexOf(backend.mode)
                    onActivated: backend.mode = codes[currentIndex]
                    Accessible.name: "压缩方式"
                }
            }
            ColumnLayout {
                visible: backend.converting
                Layout.fillWidth: true
                spacing: 6
                Label { text: "输出格式"; color: win.muted; font.pixelSize: win.captionSize }
                FieldCombo {
                    objectName: "outputFormat"
                    Layout.fillWidth: true
                    property var codes: ["png", "jpg", "webp", "gif", "avif", "heic", "tiff"]
                    model: ["PNG", "JPG", "WebP", "GIF", "AVIF", "HEIC", "TIFF"]
                    currentIndex: codes.indexOf(backend.outputFormat)
                    onActivated: backend.outputFormat = codes[currentIndex]
                    Accessible.name: "输出格式"
                }
            }
            ColumnLayout {
                visible: backend.converting
                Layout.fillWidth: true
                spacing: 6
                Label { text: "画质"; color: win.muted; font.pixelSize: win.captionSize }
                FieldCombo {
                    objectName: "conversionQuality"
                    Layout.fillWidth: true
                    property var codes: ["smart", "lossless", "high", "extreme", "lossy"]
                    model: [backend.outputFormat === "jpg" ? "高质量 JPEG" : "自动", "严格无损", "高清", "较小体积", "自定义"]
                    currentIndex: codes.indexOf(backend.mode)
                    onActivated: backend.mode = codes[currentIndex]
                    Accessible.name: "画质"
                }
            }
            ColumnLayout {
                visible: !backend.converting || backend.mode === "lossy"
                Layout.preferredWidth: 150
                spacing: 6
                Label { text: "输出质量"; color: win.muted; font.pixelSize: win.captionSize }
                SpinBox {
                    id: qualitySpin
                    objectName: "outputQuality"
                    Layout.fillWidth: true
                    implicitHeight: win.controlHeight
                    from: 1
                    to: 95
                    value: backend.quality
                    enabled: backend.mode === "lossy"
                    opacity: enabled ? 1 : win.disabledOpacity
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
                    font.pixelSize: win.bodySize
                    leftPadding: down.indicator.width
                    rightPadding: up.indicator.width
                    contentItem: TextInput {
                        text: qualitySpin.displayText
                        font: qualitySpin.font
                        color: win.ink
                        selectionColor: win.textSelection
                        selectedTextColor: win.ink
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        readOnly: !qualitySpin.editable
                        validator: qualitySpin.validator
                        inputMethodHints: qualitySpin.inputMethodHints
                        clip: true
                    }
                    up.indicator: Rectangle {
                        objectName: "qualityIncrease"
                        x: qualitySpin.width - width
                        implicitWidth: 30; implicitHeight: win.controlHeight
                        height: qualitySpin.height
                        radius: win.controlRadius
                        color: qualitySpin.up.pressed ? win.control : qualitySpin.up.hovered ? win.hover : "transparent"
                        Text { anchors.centerIn: parent; text: "+"; font: qualitySpin.font; color: parent.enabled ? win.ink : win.faint }
                    }
                    down.indicator: Rectangle {
                        objectName: "qualityDecrease"
                        implicitWidth: 30; implicitHeight: win.controlHeight
                        height: qualitySpin.height
                        radius: win.controlRadius
                        color: qualitySpin.down.pressed ? win.control : qualitySpin.down.hovered ? win.hover : "transparent"
                        Text { anchors.centerIn: parent; text: "−"; font: qualitySpin.font; color: parent.enabled ? win.ink : win.faint }
                    }
                    background: AppFieldSurface { theme: win; focused: qualitySpin.activeFocus; hovered: qualitySpin.hovered }
                    Accessible.name: "输出质量"
                }
            }
        }
        RowLayout {
            id: svgSize
            objectName: "svgSize"
            visible: backend.hasSvgInput && backend.outputFormat !== "auto"
            Layout.fillWidth: true
            spacing: 10
            readonly property bool custom: svgPreset.currentIndex === 3
            function updateSize() {
                if (custom)
                    backend.setSvgSize(1, svgWidth.text === "" ? 0 : Number(svgWidth.text) || -1,
                                         svgHeight.text === "" ? 0 : Number(svgHeight.text) || -1)
                else
                    backend.setSvgSize(svgPreset.currentIndex + 1, 0, 0)
            }
            Label { text: "SVG 转换尺寸"; color: win.muted; font.pixelSize: win.captionSize }
            FieldCombo {
                id: svgPreset
                objectName: "svgPreset"
                Layout.preferredWidth: 132
                model: ["原尺寸", "2 倍", "3 倍", "自定义"]
                onActivated: svgSize.updateSize()
                Accessible.name: "SVG 转换尺寸"
            }
            RowLayout {
                visible: svgSize.custom
                spacing: 8
                Label { text: "宽"; color: win.muted; font.pixelSize: win.captionSize }
                SvgDimension { id: svgWidth; objectName: "svgWidth"; Accessible.name: "SVG 宽度（像素）" }
                Label { text: "高"; color: win.muted; font.pixelSize: win.captionSize }
                SvgDimension { id: svgHeight; objectName: "svgHeight"; Accessible.name: "SVG 高度（像素）" }
                Label { text: "px"; color: win.muted; font.pixelSize: win.captionSize }
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            TextField {
                id: outputFolder
                objectName: "outputFolder"
                Layout.fillWidth: true
                implicitHeight: win.controlHeight
                text: backend.outputDir
                placeholderText: "保存到原图所在目录，文件名加后缀"
                color: win.ink
                placeholderTextColor: win.tactile ? win.faint : win.muted
                selectByMouse: true
                selectionColor: win.textSelection
                selectedTextColor: win.ink
                opacity: enabled ? 1 : win.disabledOpacity
                font.pixelSize: win.bodySize
                leftPadding: 12
                onTextEdited: backend.outputDir = text
                background: AppFieldSurface { theme: win; focused: outputFolder.activeFocus; hovered: outputFolder.hovered }
                Accessible.name: "输出文件夹"
            }
            ActionButton { objectName: "pickOutput"; text: "选择位置…"; onClicked: backend.pickOutput() }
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
                Rectangle {
                    objectName: "imageTableHeader"
                    Layout.fillWidth: true
                    Layout.minimumHeight: win.controlHeight + 8
                    Layout.preferredHeight: win.controlHeight + 8
                    color: win.menuBackground
                    radius: win.rounded ? 6 : 0
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 12
                        Label { text: "图片"; color: win.ink; font.pixelSize: win.bodySize; font.weight: Font.Bold; Layout.fillWidth: true }
                        Label { text: "原始大小"; color: win.ink; font.pixelSize: win.bodySize; font.weight: Font.Bold; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                        Label { text: "处理后"; color: win.ink; font.pixelSize: win.bodySize; font.weight: Font.Bold; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                        Label { text: "状态"; color: win.ink; font.pixelSize: win.bodySize; font.weight: Font.Bold; Layout.preferredWidth: 112; horizontalAlignment: Text.AlignRight }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 0.5; color: win.line }
                }
                ListView {
                    id: images
                    objectName: "imageList"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.imageModel
                    focus: true
                    ScrollBar.vertical: AppScrollBar { theme: win }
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
                        height: 44 + (row.failed ? failureReason.implicitHeight : 0)
                        color: backend.selectedIds.indexOf(rowId) >= 0 ? win.hover : mouse.containsMouse ? win.control : "transparent"
                        RowLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: row.failed ? 36 : 44
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Label { text: row.fileName; color: win.ink; elide: Text.ElideMiddle; font.pixelSize: win.bodySize; Layout.fillWidth: true }
                            Label { text: row.beforeSize; color: win.muted; font.pixelSize: win.bodySize; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                            Label { text: row.afterSize; color: win.ink; font.pixelSize: win.bodySize; Layout.preferredWidth: 82; horizontalAlignment: Text.AlignRight }
                            Label { text: row.stateText; color: row.failed ? win.error : row.finished ? win.success : win.muted; elide: Text.ElideRight; font.pixelSize: win.captionSize; Layout.preferredWidth: 112; horizontalAlignment: Text.AlignRight }
                        }
                        Label {
                            id: failureReason
                            objectName: "failureReason"
                            visible: row.failed
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.margins: 12
                            y: 36
                            text: row.failed ? row.detailText.trim() : ""
                            textFormat: Text.PlainText
                            color: win.error
                            font.pixelSize: win.captionSize
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                        MouseArea {
                            id: mouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: function(event) { images.currentIndex = row.index; images.forceActiveFocus(); backend.select(row.rowId, (event.modifiers & Qt.ControlModifier) !== 0) }
                            onDoubleClicked: backend.openImage(row.rowId)
                        }
                        AppToolTip { theme: win; visible: mouse.containsMouse; delay: 700; text: row.detailText }
                    }
                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Down || event.key === Qt.Key_Up) {
                            currentIndex = Math.max(0, Math.min(count - 1, currentIndex + (event.key === Qt.Key_Down ? 1 : -1)))
                            if (currentItem) backend.select(currentItem.rowId, false)
                            event.accepted = true
                        }
                    }
                    Keys.onReturnPressed: if (currentItem) backend.openImage(currentItem.rowId)
                    Label {
                        anchors.centerIn: parent
                        visible: images.count === 0
                        text: "尚未添加图片"
                        font.pixelSize: win.bodySize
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
            font.pixelSize: win.captionSize
        }
        Label {
            Layout.fillWidth: true
            visible: backend.notice.length > 0
            text: backend.notice
            color: win.muted
            font.pixelSize: win.captionSize
            elide: Text.ElideMiddle
            AppToolTip { theme: win; visible: noticeHover.hovered; text: backend.notice }
            HoverHandler { id: noticeHover }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            CheckBox {
                id: autoCompress
                text: "拖入后自动" + win.operation
                checked: backend.autoDrop
                onToggled: backend.autoDrop = checked
                font.pixelSize: win.captionSize
                spacing: 8
                leftPadding: 0
                indicator: AppCheckIndicator {
                    theme: win
                    checked: autoCompress.checked
                    x: autoCompress.leftPadding
                    y: (autoCompress.height - height) / 2
                }
                contentItem: Text {
                    text: autoCompress.text
                    font: autoCompress.font
                    color: autoCompress.enabled ? win.ink : win.faint
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: autoCompress.indicator.width + autoCompress.spacing
                }
            }
            Item { Layout.fillWidth: true }
            ActionButton { objectName: "clearImages"; text: "清空"; enabled: backend.count > 0 && !backend.busy; onClicked: backend.clear() }
            ActionButton { text: "打开文件夹"; enabled: backend.count > 0; onClicked: backend.openFolder() }
            ActionButton { text: "停止"; visible: backend.busy; onClicked: backend.stop() }
            ActionButton { objectName: "startProcessing"; text: backend.busy ? "处理中…" : "开始" + win.operation; primary: true; enabled: backend.count > 0 && !backend.busy; onClicked: backend.start() }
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
