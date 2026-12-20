import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "imageSettingsWindow"
    width: 720
    height: 700
    minimumWidth: 600
    minimumHeight: 480
    visible: false
    flags: Qt.Window | Qt.FramelessWindowHint
    title: "图片压缩设置"
    UiTheme { id: uiTheme; appearance: settings.appearance }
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
    function toggleMaximized() { windowChrome.toggleMaximized() }
    function cancelMenuDrag() { if (menuRows) menuRows.cancelDrag() }
    color: page
    font.family: settings.uiFont
    font.pixelSize: bodySize
    onClosing: { cancelMenuDrag(); settings.cancelRecording() }
    onActiveChanged: if (!active) cancelMenuDrag()
    onVisibleChanged: if (!visible) cancelMenuDrag()
    Shortcut {
        sequence: "Escape"
        enabled: !settings.recording
        onActivated: menuRows.pressedId.length > 0 ? win.cancelMenuDrag() : win.close()
    }

    component MenuSelectionBox: AppCheckIndicator { theme: win }

    component ActionButton: AppButton { theme: win }

    WindowChrome {
        id: windowChrome
        anchors.fill: parent
        z: 10
        targetWindow: win
        foreground: win.ink
        fontFamily: settings.uiFont
        fontSize: win.captionSize
        title: "图片压缩设置 - Win顺"
        titleObjectName: "settingsWindowTitle"
    }

    Flickable {
        id: scroll
        anchors.top: parent.top
        anchors.topMargin: windowChrome.titleBarHeight
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        contentWidth: width
        contentHeight: content.implicitHeight + 48
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar { theme: win; policy: ScrollBar.AsNeeded }
        ColumnLayout {
            id: content
            x: 24; y: 8
            width: parent.width - 48
            spacing: 24
            Label {
                objectName: "settingsHeading"
                text: "图片压缩"
                color: win.ink
                font.pixelSize: win.displaySize
                font.weight: Font.Bold
                Layout.bottomMargin: 4
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                Label { text: "快捷键"; color: win.ink; font.weight: Font.Bold }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: shortcutRow.implicitHeight + 28
                    radius: win.cardRadius
                    color: win.surface
                    border.width: 0.5
                    border.color: win.line
                    RowLayout {
                        id: shortcutRow
                        anchors.fill: parent
                        anchors.margins: 18
                        anchors.topMargin: 14
                        anchors.bottomMargin: 14
                        spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Label { objectName: "openToolLabel"; text: "打开图片工具"; color: win.ink; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label {
                                Layout.fillWidth: true
                                text: settings.shortcutStatus
                                color: settings.shortcutStatus.indexOf("失败") >= 0 || settings.shortcutStatus.indexOf("占用") >= 0 ? win.danger : win.muted
                                font.pixelSize: win.captionSize
                                wrapMode: Text.Wrap
                            }
                        }
                        ActionButton {
                            objectName: "clearShortcut"
                            text: "清除"
                            subtle: true
                            enabled: settings.shortcut.length > 0 || settings.recording
                            onClicked: settings.clearShortcut()
                        }
                        Rectangle {
                            id: recorder
                            objectName: "shortcutRecorder"
                            Layout.preferredWidth: Math.max(230, keycaps.implicitWidth + 24, recorderHint.width + 28)
                            Layout.preferredHeight: win.controlHeight
                            radius: win.controlRadius
                            property string partial: ""
                            property bool invalid: false
                            TextMetrics {
                                id: recorderHint
                                font.family: settings.uiFont
                                font.pixelSize: win.bodySize
                                font.weight: Font.Bold
                                text: "请同时按住 Ctrl、Alt 或 Win"
                            }
                            color: "transparent"
                            activeFocusOnTab: true
                            enabled: settings.hotkeysSupported
                            opacity: enabled ? 1 : win.disabledOpacity
                            AppFieldSurface {
                                anchors.fill: parent
                                theme: win
                                focused: settings.recording
                                hovered: recorderMouse.containsMouse
                            }
                            Accessible.role: Accessible.Button
                            Accessible.name: settings.recording ? "正在录制快捷键" : settings.shortcut || "录制快捷键"
                            Accessible.onPressAction: recorder.toggle()
                            function toggle() {
                                if (settings.recording) { settings.cancelRecording(); focus = false }
                                else { forceActiveFocus(); settings.beginRecording(); partial = ""; invalid = false }
                            }
                            function modifiers(mods) {
                                const parts = []
                                if (mods & Qt.MetaModifier) parts.push("Win")
                                if (mods & Qt.ControlModifier) parts.push("Ctrl")
                                if (mods & Qt.AltModifier) parts.push("Alt")
                                if (mods & Qt.ShiftModifier) parts.push("Shift")
                                return parts
                            }
                            onActiveFocusChanged: {
                                if (activeFocus) { partial = ""; invalid = false; settings.beginRecording() }
                                else settings.cancelRecording()
                            }
                            Connections {
                                target: settings
                                function onChanged() { if (!settings.recording && recorder.activeFocus) recorder.focus = false }
                            }
                            Keys.onPressed: function(event) {
                                if (!settings.recording) {
                                    if (event.key === Qt.Key_Return || event.key === Qt.Key_Space) { toggle(); event.accepted = true }
                                    return
                                }
                                if ((event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab)
                                    && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))) {
                                    event.accepted = false
                                    return
                                }
                                event.accepted = true
                                if (event.isAutoRepeat) return
                                const held = modifiers(event.modifiers)
                                if ([Qt.Key_Control, Qt.Key_Alt, Qt.Key_Shift, Qt.Key_Meta].indexOf(event.key) >= 0) {
                                    partial = held.join(" + ") + " + …"; invalid = false
                                } else {
                                    settings.recordKey(event.key, event.modifiers)
                                    if (settings.recording) { partial = "请同时按住 Ctrl、Alt 或 Win"; invalid = true }
                                }
                            }
                            Keys.onReleased: function(event) {
                                if (settings.recording && !invalid && modifiers(event.modifiers).length === 0) partial = ""
                            }
                            Text {
                                objectName: "shortcutPrompt"
                                anchors.centerIn: parent
                                text: recorder.partial || "请按下组合键…"
                                font.family: settings.uiFont
                                font.pixelSize: win.bodySize
                                font.weight: Font.Normal
                                color: recorder.invalid ? win.danger : win.ink
                                visible: settings.recording
                            }
                            Row {
                                anchors.centerIn: parent
                                spacing: 6
                                visible: !settings.recording && settings.shortcut.length === 0
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "\uE765"
                                    font.family: "Segoe Fluent Icons"
                                    font.pixelSize: 16
                                    color: recorderMouse.containsMouse ? win.accent : win.muted
                                }
                                Text {
                                    objectName: "shortcutPlaceholder"
                                    text: "点击设置快捷键"
                                    font.family: settings.uiFont
                                    font.pixelSize: win.captionSize
                                    color: recorderMouse.containsMouse ? win.accent : win.muted
                                }
                            }
                            Row {
                                id: keycaps
                                objectName: "shortcutCaps"
                                anchors.centerIn: parent
                                spacing: 4
                                visible: !settings.recording && settings.shortcut.length > 0
                                Repeater {
                                    model: settings.shortcut ? settings.shortcut.split("+") : []
                                    delegate: Row {
                                        required property int index
                                        required property string modelData
                                        spacing: 4
                                        Text {
                                            visible: index > 0
                                            text: "+"; color: win.muted
                                            anchors.verticalCenter: parent.verticalCenter
                                            font.family: settings.uiFont
                                            font.pixelSize: win.captionSize
                                        }
                                        Rectangle {
                                            objectName: "shortcutKeyCap"
                                            width: Math.max(24, keyText.implicitWidth + 12)
                                            height: 24
                                            radius: win.rounded ? (win.tactile ? 5 : win.controlRadius) : 0
                                            color: "transparent"
                                            border.width: 0.5
                                            border.color: win.tactile ? settings.dark ? "#29ffffff" : "#33463019" : settings.dark ? "#2bffffff" : "#24000000"
                                            Text {
                                                id: keyText
                                                objectName: "shortcutKeyText"
                                                anchors.centerIn: parent
                                                anchors.verticalCenterOffset: win.tactile ? -0.5 : 0
                                                text: modelData
                                                color: win.tactile ? win.faint : win.ink
                                                font.family: settings.uiFont
                                                font.pixelSize: win.captionSize
                                                font.weight: Font.Bold
                                            }
                                        }
                                    }
                                }
                            }
                            MouseArea {
                                id: recorderMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: recorder.toggle()
                            }
                        }
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                Label { text: "资源管理器右键菜单"; color: win.ink; font.weight: Font.Bold }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: menuColumn.implicitHeight + 36
                    radius: win.cardRadius
                    color: win.surface
                    border.width: 0.5
                    border.color: win.line
                    ColumnLayout {
                        id: menuColumn
                        anchors.fill: parent
                        anchors.margins: 18
                        spacing: 16
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 18
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 4
                                Label {
                                    Layout.fillWidth: true
                                    text: settings.canMaintainMenu && settings.menuDirty ? "有未应用的更改" : settings.menuStatus
                                    color: settings.menuDirty ? win.ink : win.muted
                                    font.pixelSize: win.captionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            ActionButton {
                                objectName: "installMenu"
                                text: settings.menuDirty ? "应用更改" : settings.menuState === "absent" ? "安装菜单" : "修复菜单"
                                enabled: settings.canMaintainMenu && (settings.menuDirty || settings.enabledMenuCount > 0)
                                onClicked: settings.installMenu()
                            }
                            ActionButton {
                                objectName: "uninstallMenu"
                                text: "移除菜单"
                                enabled: settings.canMaintainMenu && settings.menuState !== "absent"
                                onClicked: settings.uninstallMenu()
                            }
                        }
                        Rectangle {
                            objectName: "menuPreview"
                            Layout.fillWidth: true
                            implicitHeight: previewColumn.implicitHeight + 12
                            radius: win.rounded ? win.tone("menuRadius", 8) : 0
                            color: win.tone("menuBackground", win.surface)
                            border.width: 0.5
                            border.color: win.tone("menuEdge", win.controlEdge)
                            ColumnLayout {
                                id: previewColumn
                                anchors.fill: parent
                                anchors.margins: 6
                                spacing: 2
                                Item {
                                    id: menuRows
                                    objectName: "menuDragList"
                                    Layout.fillWidth: true
                                    implicitHeight: Math.max(naturalHeight, dragging ? dragHeight : 0)
                                    readonly property var entries: settings.menuItems
                                    readonly property real rowHeight: win.controlHeight + 2
                                    readonly property real submenuIndent: 24
                                    readonly property real topY: win.controlHeight
                                    readonly property real submenuHeaderY: topY + zoneHeight("top") + 6
                                    readonly property real submenuY: submenuHeaderY + win.controlHeight
                                    readonly property real convertHeaderY: submenuY + zoneHeight("submenu") + 6
                                    readonly property real convertY: convertHeaderY + win.controlHeight
                                    readonly property real naturalHeight: convertY + zoneHeight("convert")
                                    property string pressedId: ""
                                    property string sourcePlacement: ""
                                    property string targetPlacement: ""
                                    property int sourceIndex: -1
                                    property int targetIndex: -1
                                    property real sourceY: 0
                                    property real pressY: 0
                                    property real dragY: 0
                                    property real dragHeight: 0
                                    property bool dragging: false
                                    property string dragTitle: ""
                                    property bool dragEnabled: true
                                    onEntriesChanged: cancelDrag()
                                    onRowHeightChanged: cancelDrag()
                                    function countEntries(placement) {
                                        return entries.filter(item => item.placement === placement).length
                                    }
                                    function localIndex(index) {
                                        let result = 0
                                        for (let i = 0; i < index; ++i) if (entries[i].placement === entries[index].placement) ++result
                                        return result
                                    }
                                    function previewCount(placement) {
                                        return countEntries(placement) + (dragging ? (targetPlacement === placement ? 1 : 0) - (sourcePlacement === placement ? 1 : 0) : 0)
                                    }
                                    function zoneHeight(placement) { return Math.max(1, previewCount(placement)) * rowHeight + 4 }
                                    function areaY(placement) { return placement === "top" ? topY : placement === "convert" ? convertY : submenuY }
                                    function beginDrag(index, pointerY) {
                                        const item = entries[index]
                                        if (!item) return
                                        dragHeight = height
                                        sourceY = rowY(index)
                                        pressedId = item.id
                                        dragTitle = item.title
                                        dragEnabled = item.enabled
                                        sourcePlacement = item.placement
                                        targetPlacement = item.placement
                                        sourceIndex = localIndex(index)
                                        targetIndex = sourceIndex
                                        pressY = pointerY
                                        dragY = sourceY
                                        dragging = false
                                    }
                                    function updateDrag(pointerY, threshold) {
                                        if (pressedId.length === 0) return
                                        const delta = pointerY - pressY
                                        if (!dragging && Math.abs(delta) < threshold) return
                                        dragging = true
                                        const group = entries.find(item => item.id === pressedId).group
                                        const area = pointerY < submenuHeaderY ? "top" : pointerY < convertHeaderY ? "submenu" : "convert"
                                        targetPlacement = pointerY >= 0 && pointerY <= height && (area === "top" || area === group) ? area : ""
                                        dragY = Math.max(0, Math.min(height - rowHeight, sourceY + delta))
                                        const count = countEntries(targetPlacement) - (targetPlacement === sourcePlacement ? 1 : 0)
                                        const position = targetPlacement === sourcePlacement
                                            ? Math.round((dragY - areaY(targetPlacement) - 2) / rowHeight)
                                            : Math.round((pointerY - areaY(targetPlacement)) / rowHeight)
                                        targetIndex = Math.max(0, Math.min(count, position))
                                    }
                                    function finishDrag(pointerX, pointerY) {
                                        if (dragging) updateDrag(pointerY, 0)
                                        const id = pressedId
                                        const target = targetIndex
                                        const placement = targetPlacement
                                        const commit = dragging && placement.length > 0 && pointerX >= 0 && pointerX <= width && pointerY >= 0 && pointerY <= height
                                        cancelDrag()
                                        // Commit only after releasing the pointer, so its delegate stays alive during the gesture.
                                        if (commit) settings.placeMenuItem(id, placement, target)
                                    }
                                    function cancelDrag() {
                                        dragging = false
                                        pressedId = ""
                                        sourcePlacement = ""
                                        targetPlacement = ""
                                        sourceIndex = -1
                                        targetIndex = -1
                                    }
                                    function rowY(index) {
                                        const item = entries[index]
                                        let position = localIndex(index)
                                        if (dragging) {
                                            if (item.id === pressedId) return sourceY
                                            if (item.placement === sourcePlacement && position > sourceIndex) --position
                                            if (item.placement === targetPlacement && position >= targetIndex) ++position
                                        }
                                        return areaY(item.placement) + 2 + position * rowHeight
                                    }
                                    function keyboardMove(id, offset) {
                                        settings.moveMenuItem(id, offset)
                                        Qt.callLater(focusHandle, id)
                                    }
                                    function keyboardPlace(id, placement) {
                                        if (entries.some(item => item.id === id && item.placement === placement)) return
                                        const position = entries.filter(item => item.placement === placement && item.id !== id).length
                                        settings.placeMenuItem(id, placement, position)
                                        Qt.callLater(focusHandle, id)
                                    }
                                    function focusHandle(id) {
                                        if (!win.visible) return
                                        for (let i = 0; i < menuRepeater.count; ++i) {
                                            const row = menuRepeater.itemAt(i)
                                            if (row && row.modelData.id === id) { row.focusHandle(); return }
                                        }
                                    }
                                    Label {
                                        x: 10; y: 0; height: win.controlHeight
                                        text: "一级菜单"
                                        color: win.ink
                                        font.pixelSize: win.bodySize
                                        font.weight: Font.Bold
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    Repeater {
                                        model: ["submenu", "convert"]
                                        delegate: Row {
                                            required property string modelData
                                            x: 10; y: menuRows.areaY(modelData) - win.controlHeight
                                            height: win.controlHeight
                                            spacing: 8
                                            Image { anchors.verticalCenter: parent.verticalCenter; width: 16; height: 16; source: "../assets/image-compress.png" }
                                            Label { anchors.verticalCenter: parent.verticalCenter; text: modelData === "convert" ? "格式转换" : "图片压缩"; color: win.ink; font.weight: Font.Bold }
                                            Label { anchors.verticalCenter: parent.verticalCenter; text: "›"; color: win.muted }
                                        }
                                    }
                                    Repeater {
                                        model: ["top", "submenu", "convert"]
                                        delegate: Rectangle {
                                            required property string modelData
                                            objectName: "menuLevel-" + modelData
                                            x: modelData !== "top" ? menuRows.submenuIndent : 0
                                            y: menuRows.areaY(modelData)
                                            width: menuRows.width - x
                                            height: menuRows.zoneHeight(modelData)
                                            radius: win.rounded ? 4 : 0
                                            color: "transparent"
                                            border.width: 0.5
                                            border.color: menuRows.dragging && menuRows.targetPlacement === modelData ? win.accent : win.line
                                            Text {
                                                anchors.centerIn: parent
                                                visible: menuRows.previewCount(parent.modelData) === 0
                                                text: parent.modelData === "top" ? "拖到这里放到一级" : "拖到这里合并为二级"
                                                color: win.muted
                                                font.family: settings.uiFont
                                                font.pixelSize: win.captionSize
                                            }
                                        }
                                    }
                                    Repeater {
                                      id: menuRepeater
                                      model: menuRows.entries
                                      delegate: RowLayout {
                                        id: menuRow
                                        required property int index
                                        required property var modelData
                                        function focusHandle() { dragHandle.forceActiveFocus() }
                                        x: modelData.placement !== "top" ? menuRows.submenuIndent : 0
                                        width: menuRows.width - x
                                        height: win.controlHeight
                                        y: menuRows.rowY(index)
                                        opacity: menuRows.dragging && menuRows.pressedId === modelData.id ? 0 : 1
                                        spacing: 0
                                        Item {
                                            id: dragHandle
                                            objectName: "menuDrag-" + menuRow.modelData.id
                                            Layout.preferredWidth: 28
                                            Layout.fillHeight: true
                                            activeFocusOnTab: true
                                            Accessible.role: Accessible.Button
                                            Accessible.name: "拖动排序" + menuRow.modelData.title
                                            Accessible.onPressAction: forceActiveFocus()
                                            Keys.onPressed: function(event) {
                                                if ((event.modifiers & Qt.ControlModifier) && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                                                    event.accepted = true
                                                    menuRows.keyboardMove(menuRow.modelData.id, event.key === Qt.Key_Up ? -1 : 1)
                                                } else if ((event.modifiers & Qt.ControlModifier) && (event.key === Qt.Key_Left || event.key === Qt.Key_Right)) {
                                                    event.accepted = true
                                                    menuRows.keyboardPlace(menuRow.modelData.id, event.key === Qt.Key_Left ? "top" : menuRow.modelData.group)
                                                }
                                            }
                                            Text {
                                                anchors.centerIn: parent
                                                text: "\uE700"
                                                font.family: "Segoe Fluent Icons"
                                                font.pixelSize: 14
                                                color: handleMouse.containsMouse || dragHandle.activeFocus ? win.ink : win.muted
                                            }
                                            Rectangle {
                                                anchors.fill: parent
                                                color: "transparent"
                                                radius: win.rounded ? 4 : 0
                                                border.width: dragHandle.activeFocus ? 0.5 : 0
                                                border.color: win.ink
                                            }
                                            AppToolTip { theme: win; visible: handleMouse.containsMouse && !handleMouse.pressed; text: "拖动调整层级和顺序，Ctrl+← / → 切换层级" }
                                            MouseArea {
                                                id: handleMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                preventStealing: true
                                                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                                onPressed: function(mouse) {
                                                    dragHandle.forceActiveFocus()
                                                    menuRows.beginDrag(menuRow.index, mapToItem(menuRows, mouse.x, mouse.y).y)
                                                }
                                                onPositionChanged: function(mouse) {
                                                    if (pressed) menuRows.updateDrag(mapToItem(menuRows, mouse.x, mouse.y).y, drag.threshold)
                                                }
                                                onReleased: function(mouse) {
                                                    const point = mapToItem(menuRows, mouse.x, mouse.y)
                                                    menuRows.finishDrag(point.x, point.y)
                                                }
                                                onCanceled: menuRows.cancelDrag()
                                            }
                                        }
                                        CheckBox {
                                            id: keepItem
                                            objectName: "menuItem-" + menuRow.modelData.id
                                            Layout.fillWidth: true
                                            implicitHeight: win.controlHeight
                                            checked: menuRow.modelData.enabled
                                            font.family: settings.uiFont
                                            font.pixelSize: win.bodySize
                                            text: menuRow.modelData.title
                                            onClicked: settings.setMenuItemEnabled(menuRow.modelData.id, checked)
                                            indicator: MenuSelectionBox {
                                                objectName: "menuSelection-" + menuRow.modelData.id
                                                x: keepItem.width - width - 10
                                                anchors.verticalCenter: parent.verticalCenter
                                                checked: keepItem.checked
                                            }
                                            contentItem: Text {
                                                text: keepItem.text
                                                font: keepItem.font
                                                leftPadding: 0
                                                rightPadding: keepItem.indicator.width + 20
                                                color: keepItem.checked ? win.ink : win.muted
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }
                                            background: Rectangle {
                                                radius: win.rounded ? 4 : 0
                                                color: keepItem.hovered || keepItem.activeFocus ? win.tone("menuHover", win.hover) : "transparent"
                                            }
                                        }
                                      }
                                    }
                                    Rectangle {
                                        visible: menuRows.dragging && menuRows.targetPlacement.length > 0
                                        x: menuRows.targetPlacement !== "top" ? menuRows.submenuIndent : 0
                                        width: menuRows.width - x
                                        height: win.controlHeight
                                        y: menuRows.areaY(menuRows.targetPlacement) + 2 + menuRows.targetIndex * menuRows.rowHeight
                                        color: "transparent"
                                        radius: win.rounded ? 4 : 0
                                        border.width: 0.5
                                        border.color: win.controlEdge
                                    }
                                    Rectangle {
                                        objectName: "menuDragGhost"
                                        visible: menuRows.dragging
                                        z: 2
                                        x: (menuRows.targetPlacement || menuRows.sourcePlacement) !== "top" ? menuRows.submenuIndent : 0
                                        y: menuRows.dragY
                                        width: menuRows.width - x
                                        height: win.controlHeight
                                        radius: win.rounded ? 4 : 0
                                        color: win.tone("menuHover", win.hover)
                                        border.width: 0.5
                                        border.color: win.controlEdge
                                        Text { x: 7; anchors.verticalCenter: parent.verticalCenter; text: "\uE700"; font.family: "Segoe Fluent Icons"; font.pixelSize: 14; color: win.ink }
                                        MenuSelectionBox {
                                            anchors.right: parent.right
                                            anchors.rightMargin: 10
                                            anchors.verticalCenter: parent.verticalCenter
                                            checked: menuRows.dragEnabled
                                        }
                                        Text {
                                            x: 28
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: parent.width - x - 38
                                            text: menuRows.dragTitle
                                            font.family: settings.uiFont
                                            font.pixelSize: win.bodySize
                                            color: menuRows.dragEnabled ? win.ink : win.muted
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }
                        }
                        Rectangle { Layout.fillWidth: true; implicitHeight: 0.5; color: win.line }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            Label {
                                Layout.fillWidth: true
                                text: "Windows 11 中可能位于“显示更多选项”"
                                color: win.muted
                                font.pixelSize: win.captionSize
                                wrapMode: Text.Wrap
                            }
                            ActionButton { text: "恢复默认"; subtle: true; onClicked: settings.resetMenuItems() }
                            ActionButton { objectName: "refreshMenu"; text: "刷新状态"; subtle: true; onClicked: settings.refreshMenu() }
                        }
                    }
                }
            }
            Label {
                objectName: "settingsNotice"
                Layout.fillWidth: true
                text: settings.notice
                color: win.ink
                visible: text.length > 0
                wrapMode: Text.Wrap
                font.pixelSize: win.captionSize
            }
        }
    }

}
