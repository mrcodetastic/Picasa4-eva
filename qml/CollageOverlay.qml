import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Rectangle {
    id: root
    color: "#111827"
    visible: false
    focus: visible

    signal closed()

    // Resizable left sidebar state (scales automatically with uiFontScale)
    property real sidebarWidth: Math.round(330 * Math.max(1.0, appController.uiFontScale))
    readonly property real minSidebarWidth: Math.max(280, Math.round(290 * Math.max(1.0, appController.uiFontScale)))
    readonly property real maxSidebarWidth: Math.min(600, Math.max(minSidebarWidth + 60, Math.round(root.width * 0.55)))

    // Collage settings state
    property int layoutType: 0          // 0=Picture Pile, 1=Mosaic, 2=Regular Grid
    property string pageFormatKey: "Desktop4x3"
    property bool landscape: true
    property int borderStyle: 2         // 0=None, 1=White Border, 2=Polaroid
    property real gridSpacing: 0.015    // 0.0 .. 0.05
    property bool shadows: true
    property bool showCaptions: false
    property string backgroundMode: "solid" // "solid" | "avgcolor" | "image"
    property color backgroundColor: "#1e293b"
    property string backgroundPhotoPath: ""
    property string backgroundPhotoThumbUrl: ""
    property int backgroundPhotoRotation: 0
    property real backgroundDim: 0.55
    property bool backgroundBlur: true

    // Interactive selection & swap state (Phase 2)
    property int selectedNodeIndex: -1
    property bool swapModeActive: false

    property var pageFormatsList: []
    readonly property var colorSwatches: [
        { name: qsTr("Dark Slate"), hex: "#1e293b" },
        { name: qsTr("Charcoal"),   hex: "#18181b" },
        { name: qsTr("Pure Black"), hex: "#000000" },
        { name: qsTr("Pure White"), hex: "#ffffff" },
        { name: qsTr("Warm Cream"), hex: "#f5f0e6" },
        { name: qsTr("Soft Gray"),  hex: "#e2e8f0" }
    ]

    readonly property color resolvedBackground: backgroundMode === "avgcolor"
                                                ? appController.collageAvgColor
                                                : backgroundColor

    function clampSidebarWidth() {
        sidebarWidth = Math.max(minSidebarWidth, Math.min(sidebarWidth, maxSidebarWidth))
    }

    onWidthChanged: clampSidebarWidth()

    function currentSettingsMap() {
        return {
            layoutType: root.layoutType,
            pageFormatKey: root.pageFormatKey,
            landscape: root.landscape,
            borderStyle: root.borderStyle,
            gridSpacing: root.gridSpacing,
            shadows: root.shadows,
            showCaptions: root.showCaptions,
            backgroundMode: root.backgroundMode,
            backgroundColor: root.backgroundColor.toString(),
            backgroundPhotoPath: root.backgroundPhotoPath,
            backgroundPhotoRotation: root.backgroundPhotoRotation,
            backgroundDim: root.backgroundDim,
            backgroundBlur: root.backgroundBlur
        }
    }

    function setBackgroundPhoto(photoObj) {
        if (!photoObj) return
        backgroundPhotoPath = photoObj.fullPath || ""
        backgroundPhotoThumbUrl = photoObj.thumbUrl || ""
        backgroundPhotoRotation = photoObj.photoRotation !== undefined
                                  ? photoObj.photoRotation
                                  : (photoObj.rotation !== undefined ? photoObj.rotation : 0)
        backgroundMode = "image"
    }

    function ensureBackgroundPhotoSelected() {
        if (backgroundPhotoPath.length > 0) return
        var list = appController.collagePhotosList
        if (list && list.length > 0) {
            setBackgroundPhoto(list[0])
        }
    }

    function rebuildLayout(newSeed, recordUndo) {
        if (!visible) return
        selectedNodeIndex = -1
        swapModeActive = false
        appController.regenerateCollageLayout(currentSettingsMap(), !!newSeed, recordUndo !== false)
    }

    function openFromTray() {
        pageFormatsList = appController.collagePageFormats()
        sidebarWidth = Math.round(330 * Math.max(1.0, appController.uiFontScale))
        clampSidebarWidth()
        selectedNodeIndex = -1
        swapModeActive = false
        backgroundPhotoPath = ""
        backgroundPhotoThumbUrl = ""
        backgroundPhotoRotation = 0
        if (backgroundMode === "image") backgroundMode = "solid"

        var count = appController.prepareCollageFromTray()
        visible = true
        forceActiveFocus()
        if (count > 0) {
            appController.regenerateCollageLayout(currentSettingsMap(), false, false)
        }
    }

    function closeOverlay() {
        if (appController.collageExportRunning) return
        selectedNodeIndex = -1
        swapModeActive = false
        visible = false
        closed()
    }

    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Escape) {
            if (swapModeActive) {
                swapModeActive = false
            } else if (selectedNodeIndex >= 0) {
                selectedNodeIndex = -1
            } else {
                closeOverlay()
            }
            event.accepted = true
        } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Z) {
            if (event.modifiers & Qt.ShiftModifier) {
                if (appController.canRedoCollage && !appController.collageExportRunning) {
                    selectedNodeIndex = -1
                    swapModeActive = false
                    appController.redoCollage()
                }
            } else {
                if (appController.canUndoCollage && !appController.collageExportRunning) {
                    selectedNodeIndex = -1
                    swapModeActive = false
                    appController.undoCollage()
                }
            }
            event.accepted = true
        } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Y) {
            if (appController.canRedoCollage && !appController.collageExportRunning) {
                selectedNodeIndex = -1
                swapModeActive = false
                appController.redoCollage()
            }
            event.accepted = true
        } else if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace)
                   && selectedNodeIndex >= 0 && !appController.collageExportRunning) {
            appController.removeCollageNode(selectedNodeIndex)
            selectedNodeIndex = -1
            swapModeActive = false
            event.accepted = true
        }
    }

    // Swallow background pointer events so gallery underneath cannot be clicked/scrolled
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        onWheel: function(wheel) { wheel.accepted = true }
    }

    ColorDialog {
        id: customColorDialog
        title: qsTr("Choose Collage Background Color")
        selectedColor: root.backgroundColor
        onAccepted: {
            root.backgroundMode = "solid"
            root.backgroundColor = selectedColor
        }
    }

    FileDialog {
        id: saveCollageDialog
        title: qsTr("Save Collage Image")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("JPEG Image (*.jpg)"), qsTr("PNG Image (*.png)")]
        defaultSuffix: "jpg"
        onAccepted: {
            var widths = [1920, 2560, 3840, 4800]
            var idx = Math.max(0, Math.min(resolutionCombo.currentIndex, widths.length - 1))
            appController.startCollageExport(root.currentSettingsMap(), selectedFile, widths[idx], 92)
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // =====================================================================
        // Left Resizable Control Panel
        // =====================================================================
        Rectangle {
            id: leftSidebar
            Layout.preferredWidth: root.sidebarWidth
            Layout.minimumWidth: root.minSidebarWidth
            Layout.maximumWidth: root.maxSidebarWidth
            Layout.fillHeight: true
            color: "#f8fafc"

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // Panel Header
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.max(56, Math.round(56 * appController.uiFontScale))
                    color: "#ffffff"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 8

                        StyledButton {
                            text: qsTr("← Back")
                            leftPadding: 10
                            rightPadding: 10
                            enabled: !appController.collageExportRunning
                            onClicked: root.closeOverlay()
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: qsTr("Collage Maker")
                                font.pixelSize: Math.round(14 * appController.uiFontScale)
                                font.bold: true
                                color: "#0f172a"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Label {
                                text: appController.collageNodes.length === 1
                                      ? qsTr("1 photo on canvas")
                                      : qsTr("%1 photos on canvas").arg(appController.collageNodes.length)
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                color: "#64748b"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }

                        StyledButton {
                            text: "↶"
                            leftPadding: 9
                            rightPadding: 9
                            enabled: appController.canUndoCollage && !appController.collageExportRunning
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Undo (Ctrl+Z)")
                            onClicked: {
                                root.selectedNodeIndex = -1
                                root.swapModeActive = false
                                appController.undoCollage()
                            }
                        }

                        StyledButton {
                            text: "↷"
                            leftPadding: 9
                            rightPadding: 9
                            enabled: appController.canRedoCollage && !appController.collageExportRunning
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Redo (Ctrl+Y)")
                            onClicked: {
                                root.selectedNodeIndex = -1
                                root.swapModeActive = false
                                appController.redoCollage()
                            }
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: "#e2e8f0"
                    }
                }

                // Scrollable Controls Area (adapts cleanly to availableWidth so nothing clips behind scrollbar)
                ScrollView {
                    id: controlsScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    ColumnLayout {
                        width: controlsScroll.availableWidth
                        spacing: 14

                        Item { implicitHeight: 2 }

                        // Skipped videos notice
                        Rectangle {
                            visible: appController.collageSkippedVideos > 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            implicitHeight: skipLbl.implicitHeight + 14
                            radius: 6
                            color: "#fef3c7"
                            border.color: "#f59e0b"
                            border.width: 1

                            Label {
                                id: skipLbl
                                anchors.fill: parent
                                anchors.margins: 7
                                wrapMode: Text.Wrap
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                color: "#92400e"
                                text: appController.collageSkippedVideos === 1
                                      ? qsTr("1 video in the tray was skipped (photos only).")
                                      : qsTr("%1 videos in the tray were skipped (photos only).").arg(appController.collageSkippedVideos)
                            }
                        }

                        // 1. Layout Style
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 6

                            Label {
                                text: qsTr("LAYOUT STYLE")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: true
                                color: "#64748b"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Repeater {
                                    model: [
                                        { id: 0, label: qsTr("Picture Pile") },
                                        { id: 1, label: qsTr("Mosaic") },
                                        { id: 2, label: qsTr("Grid") }
                                    ]
                                    delegate: StyledButton {
                                        Layout.fillWidth: true
                                        leftPadding: 8
                                        rightPadding: 8
                                        text: modelData.label
                                        variant: root.layoutType === modelData.id ? "primary" : "secondary"
                                        enabled: !appController.collageExportRunning
                                        onClicked: {
                                            if (root.layoutType !== modelData.id) {
                                                root.layoutType = modelData.id
                                                root.rebuildLayout(false, true)
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // 2. Page Format & Orientation
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 6

                            Label {
                                text: qsTr("PAGE FORMAT")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: true
                                color: "#64748b"
                            }

                            StyledComboBox {
                                id: formatCombo
                                Layout.fillWidth: true
                                enabled: !appController.collageExportRunning
                                model: root.pageFormatsList
                                textRole: "display"
                                onActivated: function(index) {
                                    if (index >= 0 && index < root.pageFormatsList.length) {
                                        root.pageFormatKey = root.pageFormatsList[index].key
                                        root.rebuildLayout(false, true)
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                visible: root.pageFormatKey !== "Square"

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 8
                                    rightPadding: 8
                                    text: qsTr("Landscape")
                                    variant: root.landscape ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: {
                                        if (!root.landscape) {
                                            root.landscape = true
                                            root.rebuildLayout(false, true)
                                        }
                                    }
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 8
                                    rightPadding: 8
                                    text: qsTr("Portrait")
                                    variant: !root.landscape ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: {
                                        if (root.landscape) {
                                            root.landscape = false
                                            root.rebuildLayout(false, true)
                                        }
                                    }
                                }
                            }
                        }

                        // 3a. Picture Pile Frame Style (Polaroid / White Border / None)
                        ColumnLayout {
                            visible: root.layoutType === 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 6

                            Label {
                                text: qsTr("PHOTO FRAME")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: true
                                color: "#64748b"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Repeater {
                                    model: [
                                        { id: 2, label: qsTr("Polaroid") },
                                        { id: 1, label: qsTr("White") },
                                        { id: 0, label: qsTr("None") }
                                    ]
                                    delegate: StyledButton {
                                        Layout.fillWidth: true
                                        leftPadding: 8
                                        rightPadding: 8
                                        text: modelData.label
                                        variant: root.borderStyle === modelData.id ? "primary" : "secondary"
                                        enabled: !appController.collageExportRunning
                                        onClicked: {
                                            if (root.borderStyle !== modelData.id) {
                                                root.borderStyle = modelData.id
                                                root.rebuildLayout(false, true)
                                            }
                                        }
                                    }
                                }
                            }

                            CheckBox {
                                visible: root.borderStyle === 2
                                checked: root.showCaptions
                                enabled: !appController.collageExportRunning
                                text: qsTr("Show Polaroid captions")
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                onToggled: root.showCaptions = checked
                            }
                        }

                        // 3b. Mosaic / Grid Spacing Slider
                        ColumnLayout {
                            visible: root.layoutType === 1 || root.layoutType === 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 4

                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    text: qsTr("GRID SPACING")
                                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                                    font.bold: true
                                    color: "#64748b"
                                }
                                Item { Layout.fillWidth: true }
                                Label {
                                    text: root.gridSpacing < 0.001
                                          ? qsTr("Seamless")
                                          : (Math.round(root.gridSpacing * 1000) / 10).toFixed(1) + "%"
                                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                                    color: "#334155"
                                }
                            }

                            Slider {
                                Layout.fillWidth: true
                                from: 0.0
                                to: 0.05
                                stepSize: 0.0025
                                value: root.gridSpacing
                                enabled: !appController.collageExportRunning
                                onMoved: {
                                    root.gridSpacing = value
                                    root.rebuildLayout(false, false)
                                }
                            }
                        }

                        // 4. Shadows
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 4

                            CheckBox {
                                checked: root.shadows
                                enabled: !appController.collageExportRunning
                                text: qsTr("Drop shadows")
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                onToggled: root.shadows = checked
                            }
                        }

                        // 5. Background (Solid / Avg Color / Dimmed Photo)
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 8

                            Label {
                                text: qsTr("BACKGROUND")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: true
                                color: "#64748b"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 6
                                    rightPadding: 6
                                    text: qsTr("Solid")
                                    variant: root.backgroundMode === "solid" ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: root.backgroundMode = "solid"
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 6
                                    rightPadding: 6
                                    text: qsTr("Avg.")
                                    variant: root.backgroundMode === "avgcolor" ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: root.backgroundMode = "avgcolor"
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 6
                                    rightPadding: 6
                                    text: qsTr("Photo")
                                    variant: root.backgroundMode === "image" ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning && appController.collagePhotoCount > 0
                                    onClicked: {
                                        root.ensureBackgroundPhotoSelected()
                                        root.backgroundMode = "image"
                                    }
                                }
                            }

                            // Swatches row (Solid mode)
                            Flow {
                                visible: root.backgroundMode === "solid"
                                Layout.fillWidth: true
                                spacing: 6

                                Repeater {
                                    model: root.colorSwatches
                                    delegate: Rectangle {
                                        width: 28
                                        height: 28
                                        radius: 6
                                        color: modelData.hex
                                        border.width: root.backgroundColor.toString().toLowerCase() === modelData.hex.toLowerCase() ? 2.5 : 1
                                        border.color: root.backgroundColor.toString().toLowerCase() === modelData.hex.toLowerCase() ? "#2563eb" : "#94a3b8"

                                        ToolTip.visible: swatchMouse.containsMouse
                                        ToolTip.text: modelData.name

                                        MouseArea {
                                            id: swatchMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            enabled: !appController.collageExportRunning
                                            onClicked: {
                                                root.backgroundMode = "solid"
                                                root.backgroundColor = modelData.hex
                                            }
                                        }
                                    }
                                }

                                StyledButton {
                                    height: 28
                                    implicitHeight: 28
                                    text: qsTr("Custom...")
                                    leftPadding: 8
                                    rightPadding: 8
                                    topPadding: 2
                                    bottomPadding: 2
                                    enabled: !appController.collageExportRunning
                                    onClicked: customColorDialog.open()
                                }
                            }

                            // Photo background controls (Photo mode)
                            ColumnLayout {
                                visible: root.backgroundMode === "image"
                                Layout.fillWidth: true
                                spacing: 6

                                StyledComboBox {
                                    id: bgPhotoCombo
                                    Layout.fillWidth: true
                                    enabled: !appController.collageExportRunning
                                    model: appController.collagePhotosList
                                    textRole: "filename"
                                    onActivated: function(index) {
                                        var list = appController.collagePhotosList
                                        if (index >= 0 && index < list.length) {
                                            root.setBackgroundPhoto(list[index])
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    Label {
                                        text: qsTr("Dim")
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        color: "#475569"
                                    }
                                    Slider {
                                        Layout.fillWidth: true
                                        from: 0.0
                                        to: 0.85
                                        stepSize: 0.05
                                        value: root.backgroundDim
                                        enabled: !appController.collageExportRunning
                                        onMoved: root.backgroundDim = value
                                    }
                                    Label {
                                        text: Math.round(root.backgroundDim * 100) + "%"
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        color: "#334155"
                                    }
                                }

                                CheckBox {
                                    checked: root.backgroundBlur
                                    enabled: !appController.collageExportRunning
                                    text: qsTr("Soft blur background")
                                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                                    onToggled: root.backgroundBlur = checked
                                }
                            }
                        }

                        // 6. Shuffle / Re-layout actions
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            spacing: 6

                            Label {
                                text: qsTr("ARRANGE")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: true
                                color: "#64748b"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 8
                                    rightPadding: 8
                                    text: qsTr("Shuffle Order")
                                    enabled: !appController.collageExportRunning && appController.collagePhotoCount > 1
                                    onClicked: {
                                        root.selectedNodeIndex = -1
                                        root.swapModeActive = false
                                        appController.shuffleCollageOrder(root.currentSettingsMap())
                                    }
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    leftPadding: 8
                                    rightPadding: 8
                                    visible: root.layoutType !== 2
                                    text: root.layoutType === 0 ? qsTr("Scatter") : qsTr("Re-pack")
                                    enabled: !appController.collageExportRunning && appController.collagePhotoCount > 0
                                    onClicked: root.rebuildLayout(true, true)
                                }
                            }
                        }

                        Item { implicitHeight: 8 }
                    }
                }

                // Export Footer
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: exportCol.implicitHeight + 24
                    color: "#ffffff"

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: 1
                        color: "#e2e8f0"
                    }

                    ColumnLayout {
                        id: exportCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                text: qsTr("Size:")
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#475569"
                            }
                            StyledComboBox {
                                id: resolutionCombo
                                Layout.fillWidth: true
                                enabled: !appController.collageExportRunning
                                model: [
                                    qsTr("1920 px (Full HD)"),
                                    qsTr("2560 px (QHD)"),
                                    qsTr("3840 px (4K Ultra HD)"),
                                    qsTr("4800 px (High-Res Print)")
                                ]
                                currentIndex: 1
                            }
                        }

                        StyledButton {
                            Layout.fillWidth: true
                            variant: appController.collageExportRunning ? "danger" : "primary"
                            text: appController.collageExportRunning
                                  ? qsTr("Cancel Export")
                                  : qsTr("Create & Save Collage...")
                            enabled: appController.collageExportRunning || appController.collageNodes.length > 0
                            onClicked: {
                                if (appController.collageExportRunning) {
                                    appController.cancelCollageExport()
                                } else {
                                    saveCollageDialog.currentFolder = appController.defaultCollageSaveFolderUrl()
                                    saveCollageDialog.selectedFile = appController.defaultCollageSaveFolderUrl() + "/" + appController.defaultCollageFilename()
                                    saveCollageDialog.open()
                                }
                            }
                        }

                        ProgressBar {
                            visible: appController.collageExportRunning
                            Layout.fillWidth: true
                            from: 0.0
                            to: 1.0
                            value: appController.collageExportProgress
                        }

                        RowLayout {
                            visible: appController.collageExportStatus.length > 0
                            Layout.fillWidth: true
                            spacing: 6

                            Label {
                                Layout.fillWidth: true
                                text: appController.collageExportStatus
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                color: appController.collageExportLastPath.length > 0 ? "#15803d" : "#475569"
                                wrapMode: Text.Wrap
                            }

                            StyledButton {
                                visible: !appController.collageExportRunning && appController.collageExportLastPath.length > 0
                                text: qsTr("Locate")
                                leftPadding: 8
                                rightPadding: 8
                                onClicked: appController.locateOnDisk(appController.collageExportLastPath)
                            }
                        }
                    }
                }
            }
        }

        // =====================================================================
        // Draggable Splitter Handle (allows sliding left pane wider/narrower)
        // =====================================================================
        Rectangle {
            id: sidebarSplitter
            Layout.preferredWidth: 6
            Layout.fillHeight: true
            color: splitterMouse.pressed
                   ? "#2563eb"
                   : (splitterMouse.containsMouse ? "#93c5fd" : "#cbd5e1")

            Rectangle {
                anchors.centerIn: parent
                width: 2
                height: 36
                radius: 1
                color: splitterMouse.pressed || splitterMouse.containsMouse ? "#ffffff" : "#94a3b8"
            }

            MouseArea {
                id: splitterMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.SplitHCursor
                property real startGlobalX: 0
                property real startWidth: 0
                onPressed: function(mouse) {
                    var p = mapToItem(root, mouse.x, mouse.y)
                    startGlobalX = p.x
                    startWidth = root.sidebarWidth
                }
                onPositionChanged: function(mouse) {
                    if (!pressed) return
                    var p = mapToItem(root, mouse.x, mouse.y)
                    root.sidebarWidth = Math.max(root.minSidebarWidth,
                                                 Math.min(root.maxSidebarWidth, startWidth + (p.x - startGlobalX)))
                }
            }
        }

        // =====================================================================
        // Right Live Interactive Collage Preview Studio
        // =====================================================================
        Item {
            id: studioViewport
            Layout.fillWidth: true
            Layout.fillHeight: true

            readonly property real padTop: 28
            readonly property real padBottom: 68
            readonly property real padSides: 32
            readonly property real availW: Math.max(120, width - padSides * 2)
            readonly property real availH: Math.max(120, height - padTop - padBottom)
            readonly property real pageAspect: Math.max(0.25, appController.collagePageAspect)
            readonly property real sheetW: (availW / availH > pageAspect) ? (availH * pageAspect) : availW
            readonly property real sheetH: sheetW / pageAspect
            readonly property real unitScale: sheetW / 1024.0

            // Click empty studio backdrop to deselect
            MouseArea {
                anchors.fill: parent
                onClicked: {
                    root.selectedNodeIndex = -1
                    root.swapModeActive = false
                    root.forceActiveFocus()
                }
            }

            // Empty state
            ColumnLayout {
                anchors.centerIn: parent
                visible: appController.collageNodes.length === 0
                spacing: 10

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: appController.collagePhotoCount === 0
                          ? qsTr("No photos available in the Selection Tray")
                          : qsTr("All photos removed from canvas")
                    font.pixelSize: Math.round(16 * appController.uiFontScale)
                    font.bold: true
                    color: "#e2e8f0"
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: appController.collagePhotoCount === 0
                          ? qsTr("Add at least one photo to the Selection Tray to create a collage.")
                          : qsTr("Press Undo (Ctrl+Z) or click Scatter / Shuffle to restore.")
                    font.pixelSize: Math.round(13 * appController.uiFontScale)
                    color: "#94a3b8"
                }
            }

            // Outer ambient shadow behind the collage page
            Rectangle {
                visible: appController.collageNodes.length > 0
                anchors.centerIn: collageSheet
                width: collageSheet.width + 18
                height: collageSheet.height + 18
                radius: 4
                color: "#44000000"
            }

            // The Live Interactive Collage Sheet
            Rectangle {
                id: collageSheet
                visible: appController.collageNodes.length > 0
                x: Math.round((studioViewport.width - width) / 2)
                y: Math.round(studioViewport.padTop + (studioViewport.availH - height) / 2)
                width: Math.round(studioViewport.sheetW)
                height: Math.round(studioViewport.sheetH)
                color: root.resolvedBackground
                clip: true

                // Photo-as-Background preview (with optional soft blur & dim veil)
                Item {
                    anchors.fill: parent
                    visible: root.backgroundMode === "image" && root.backgroundPhotoThumbUrl.length > 0
                    clip: true

                    readonly property int normRot: ((root.backgroundPhotoRotation % 360) + 360) % 360
                    readonly property bool swapped: normRot === 90 || normRot === 270

                    Image {
                        anchors.centerIn: parent
                        width: parent.swapped ? parent.height : parent.width
                        height: parent.swapped ? parent.width : parent.height
                        rotation: parent.normRot
                        source: root.backgroundPhotoThumbUrl
                        // Downscaling sourceSize with smooth upscaling creates a fast, portable soft blur in QML
                        sourceSize.width: root.backgroundBlur ? 64 : 800
                        sourceSize.height: root.backgroundBlur ? 64 : 800
                        smooth: true
                        asynchronous: true
                        fillMode: Image.PreserveAspectCrop
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: Qt.rgba(0, 0, 0, root.backgroundDim)
                    }
                }

                // Click empty sheet area to deselect
                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        root.selectedNodeIndex = -1
                        root.swapModeActive = false
                        root.forceActiveFocus()
                    }
                }

                Repeater {
                    model: appController.collageNodes

                    delegate: Item {
                        id: nodeItem
                        readonly property real s: studioViewport.unitScale
                        readonly property bool isSelected: root.selectedNodeIndex === index
                        readonly property bool isPileMode: root.layoutType === 0

                        // Live interactive override values during drag/resize/rotate
                        property bool liveEditing: false
                        property real liveX: modelData.x
                        property real liveY: modelData.y
                        property real liveW: modelData.width
                        property real liveH: modelData.height
                        property real liveAngle: modelData.angleDeg

                        x: (liveEditing ? liveX : modelData.x) * s
                        y: (liveEditing ? liveY : modelData.y) * s
                        width: (liveEditing ? liveW : modelData.width) * s
                        height: (liveEditing ? liveH : modelData.height) * s
                        rotation: liveEditing ? liveAngle : modelData.angleDeg
                        transformOrigin: Item.Center
                        z: isSelected ? 1000 : index

                        // Soft multi-layer preview drop shadow
                        Rectangle {
                            visible: root.shadows
                            x: Math.max(2, 4 * nodeItem.s)
                            y: Math.max(2, 4 * nodeItem.s)
                            width: parent.width + Math.max(4, 8 * nodeItem.s)
                            height: parent.height + Math.max(4, 8 * nodeItem.s)
                            radius: Math.max(2, 4 * nodeItem.s)
                            color: "#22000000"
                        }
                        Rectangle {
                            visible: root.shadows
                            x: Math.max(1, 2 * nodeItem.s)
                            y: Math.max(1, 2 * nodeItem.s)
                            width: parent.width + Math.max(2, 3 * nodeItem.s)
                            height: parent.height + Math.max(2, 3 * nodeItem.s)
                            radius: Math.max(1, 2 * nodeItem.s)
                            color: "#38000000"
                        }

                        // Paper frame (Polaroid or White Border)
                        Rectangle {
                            anchors.fill: parent
                            visible: modelData.borderStyle === 1 || modelData.borderStyle === 2
                            color: modelData.borderStyle === 2 ? "#f8f7f4" : "#ffffff"
                            border.color: "#22000000"
                            border.width: 1
                        }

                        // Clipped photo opening
                        Item {
                            id: photoOpening
                            x: modelData.photoNormX * parent.width
                            y: modelData.photoNormY * parent.height
                            width: modelData.photoNormW * parent.width
                            height: modelData.photoNormH * parent.height
                            clip: true

                            readonly property int normRot: ((modelData.photoRotation % 360) + 360) % 360
                            readonly property bool swapped: normRot === 90 || normRot === 270

                            Image {
                                anchors.centerIn: parent
                                width: photoOpening.swapped ? photoOpening.height : photoOpening.width
                                height: photoOpening.swapped ? photoOpening.width : photoOpening.height
                                rotation: photoOpening.normRot
                                source: modelData.thumbUrl
                                asynchronous: true
                                cache: true
                                smooth: true
                                mipmap: true
                                fillMode: modelData.cropToFill ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                            }

                            // Subtle inner Polaroid photo rim
                            Rectangle {
                                anchors.fill: parent
                                visible: modelData.borderStyle === 2
                                color: "transparent"
                                border.color: "#20000000"
                                border.width: 1
                            }
                        }

                        // Polaroid caption in the bottom chin
                        Label {
                            visible: modelData.borderStyle === 2 && root.showCaptions && modelData.caption.length > 0
                            x: photoOpening.x
                            y: photoOpening.y + photoOpening.height + Math.max(2, (parent.height - (photoOpening.y + photoOpening.height)) * 0.14)
                            width: photoOpening.width
                            height: Math.max(0, (parent.height - (photoOpening.y + photoOpening.height)) * 0.72)
                            text: modelData.caption
                            color: "#475569"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            font.family: "Segoe Print"
                            font.pixelSize: Math.max(7, Math.round((parent.height - (photoOpening.y + photoOpening.height)) * 0.34))
                        }

                        // Selection outline & swap-target highlight
                        Rectangle {
                            anchors.fill: parent
                            visible: nodeItem.isSelected || (root.swapModeActive && bodyDragArea.containsMouse)
                            color: (root.swapModeActive && !nodeItem.isSelected && bodyDragArea.containsMouse)
                                   ? "#332563eb"
                                   : "transparent"
                            border.color: root.swapModeActive ? "#f59e0b" : "#3b82f6"
                            border.width: 2.5
                        }

                        // Body MouseArea: Select, Drag-to-Move (Picture Pile), Double-Click to Front, Swap (Mosaic/Grid)
                        MouseArea {
                            id: bodyDragArea
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: !appController.collageExportRunning
                            cursorShape: root.swapModeActive
                                         ? Qt.PointingHandCursor
                                         : (nodeItem.isPileMode ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor) : Qt.PointingHandCursor)

                            property real pressSheetX: 0
                            property real pressSheetY: 0
                            property real origX: 0
                            property real origY: 0
                            property bool dragged: false

                            onPressed: function(mouse) {
                                root.forceActiveFocus()
                                if (root.swapModeActive && root.selectedNodeIndex >= 0 && root.selectedNodeIndex !== index) {
                                    appController.swapCollageNodes(root.selectedNodeIndex, index)
                                    root.selectedNodeIndex = index
                                    root.swapModeActive = false
                                    return
                                }
                                if ((mouse.modifiers & Qt.ShiftModifier) && !nodeItem.isPileMode
                                    && root.selectedNodeIndex >= 0 && root.selectedNodeIndex !== index) {
                                    appController.swapCollageNodes(root.selectedNodeIndex, index)
                                    root.selectedNodeIndex = index
                                    return
                                }

                                root.selectedNodeIndex = index
                                dragged = false
                                if (nodeItem.isPileMode) {
                                    var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                    pressSheetX = p.x
                                    pressSheetY = p.y
                                    origX = modelData.x
                                    origY = modelData.y
                                    nodeItem.liveX = origX
                                    nodeItem.liveY = origY
                                    nodeItem.liveW = modelData.width
                                    nodeItem.liveH = modelData.height
                                    nodeItem.liveAngle = modelData.angleDeg
                                }
                            }

                            onPositionChanged: function(mouse) {
                                if (!pressed || !nodeItem.isPileMode || root.swapModeActive) return
                                var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                var dxPx = p.x - pressSheetX
                                var dyPx = p.y - pressSheetY
                                if (!dragged && (Math.abs(dxPx) > 2 || Math.abs(dyPx) > 2)) {
                                    dragged = true
                                    nodeItem.liveEditing = true
                                }
                                if (dragged) {
                                    nodeItem.liveX = origX + dxPx / nodeItem.s
                                    nodeItem.liveY = origY + dyPx / nodeItem.s
                                }
                            }

                            onReleased: {
                                if (dragged && nodeItem.liveEditing) {
                                    var fx = nodeItem.liveX
                                    var fy = nodeItem.liveY
                                    nodeItem.liveEditing = false
                                    appController.updateCollageNodeTransform(
                                        index, fx, fy, modelData.width, modelData.height, modelData.angleDeg, true)
                                }
                                dragged = false
                            }

                            onDoubleClicked: {
                                if (nodeItem.isPileMode) {
                                    root.selectedNodeIndex = appController.bringCollageNodeToFront(index)
                                }
                            }
                        }

                        // Top-Center Rotate Handle (Picture Pile, selected node)
                        Item {
                            visible: nodeItem.isSelected && nodeItem.isPileMode && !appController.collageExportRunning
                            x: parent.width / 2 - 12
                            y: -34
                            width: 24
                            height: 34

                            // Stem connecting handle to top edge
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 18
                                width: 2
                                height: 16
                                color: "#3b82f6"
                            }

                            Rectangle {
                                width: 22
                                height: 22
                                radius: 11
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 0
                                color: rotateMouse.pressed ? "#1d4ed8" : "#2563eb"
                                border.color: "#ffffff"
                                border.width: 2

                                Label {
                                    anchors.centerIn: parent
                                    text: "↻"
                                    color: "#ffffff"
                                    font.pixelSize: 12
                                    font.bold: true
                                }

                                MouseArea {
                                    id: rotateMouse
                                    anchors.fill: parent
                                    anchors.margins: -4
                                    cursorShape: Qt.CrossCursor

                                    property real centerX: 0
                                    property real centerY: 0
                                    property real startPtrAngle: 0
                                    property real origAngle: 0

                                    onPressed: function(mouse) {
                                        mouse.accepted = true
                                        centerX = (modelData.x + modelData.width * 0.5) * nodeItem.s
                                        centerY = (modelData.y + modelData.height * 0.5) * nodeItem.s
                                        var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                        startPtrAngle = Math.atan2(p.y - centerY, p.x - centerX) * 180.0 / Math.PI
                                        origAngle = modelData.angleDeg
                                        nodeItem.liveX = modelData.x
                                        nodeItem.liveY = modelData.y
                                        nodeItem.liveW = modelData.width
                                        nodeItem.liveH = modelData.height
                                        nodeItem.liveAngle = origAngle
                                        nodeItem.liveEditing = true
                                    }

                                    onPositionChanged: function(mouse) {
                                        if (!pressed) return
                                        var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                        var curAngle = Math.atan2(p.y - centerY, p.x - centerX) * 180.0 / Math.PI
                                        var nextAngle = origAngle + (curAngle - startPtrAngle)
                                        // Hold Shift to snap to 15-degree increments
                                        if (mouse.modifiers & Qt.ShiftModifier) {
                                            nextAngle = Math.round(nextAngle / 15.0) * 15.0
                                        }
                                        nodeItem.liveAngle = nextAngle
                                    }

                                    onReleased: {
                                        if (nodeItem.liveEditing) {
                                            var finalAngle = nodeItem.liveAngle
                                            nodeItem.liveEditing = false
                                            appController.updateCollageNodeTransform(
                                                index, modelData.x, modelData.y, modelData.width, modelData.height, finalAngle, true)
                                        }
                                    }
                                }
                            }
                        }

                        // Bottom-Right Resize Handle (Picture Pile, selected node)
                        Rectangle {
                            visible: nodeItem.isSelected && nodeItem.isPileMode && !appController.collageExportRunning
                            x: parent.width - 11
                            y: parent.height - 11
                            width: 22
                            height: 22
                            radius: 11
                            color: scaleMouse.pressed ? "#1d4ed8" : "#2563eb"
                            border.color: "#ffffff"
                            border.width: 2

                            Label {
                                anchors.centerIn: parent
                                text: "⤢"
                                color: "#ffffff"
                                font.pixelSize: 11
                                font.bold: true
                            }

                            MouseArea {
                                id: scaleMouse
                                anchors.fill: parent
                                anchors.margins: -4
                                cursorShape: Qt.SizeFDiagCursor

                                property real centerSheetX: 0
                                property real centerSheetY: 0
                                property real startDist: 1
                                property real origW: 100
                                property real origH: 100

                                onPressed: function(mouse) {
                                    mouse.accepted = true
                                    centerSheetX = modelData.x + modelData.width * 0.5
                                    centerSheetY = modelData.y + modelData.height * 0.5
                                    var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                    var dx = p.x / nodeItem.s - centerSheetX
                                    var dy = p.y / nodeItem.s - centerSheetY
                                    startDist = Math.max(10.0, Math.sqrt(dx * dx + dy * dy))
                                    origW = modelData.width
                                    origH = modelData.height
                                    nodeItem.liveX = modelData.x
                                    nodeItem.liveY = modelData.y
                                    nodeItem.liveW = origW
                                    nodeItem.liveH = origH
                                    nodeItem.liveAngle = modelData.angleDeg
                                    nodeItem.liveEditing = true
                                }

                                onPositionChanged: function(mouse) {
                                    if (!pressed) return
                                    var p = mapToItem(collageSheet, mouse.x, mouse.y)
                                    var dx = p.x / nodeItem.s - centerSheetX
                                    var dy = p.y / nodeItem.s - centerSheetY
                                    var curDist = Math.max(10.0, Math.sqrt(dx * dx + dy * dy))
                                    var factor = Math.max(0.35, Math.min(2.5, curDist / startDist))
                                    var nw = origW * factor
                                    var nh = origH * factor
                                    nodeItem.liveW = nw
                                    nodeItem.liveH = nh
                                    nodeItem.liveX = centerSheetX - nw * 0.5
                                    nodeItem.liveY = centerSheetY - nh * 0.5
                                }

                                onReleased: {
                                    if (nodeItem.liveEditing) {
                                        var fx = nodeItem.liveX
                                        var fy = nodeItem.liveY
                                        var fw = nodeItem.liveW
                                        var fh = nodeItem.liveH
                                        nodeItem.liveEditing = false
                                        appController.updateCollageNodeTransform(
                                            index, fx, fy, fw, fh, modelData.angleDeg, true)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // =================================================================
            // Bottom Floating Toolbar (Selected Photo Actions OR Subtle Tip)
            // =================================================================
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12
                height: Math.max(40, Math.round(40 * appController.uiFontScale))
                width: Math.min(studioViewport.width - 24, floatingBarRow.implicitWidth + 24)
                radius: 20
                color: "#e61e293b"
                border.color: "#475569"
                border.width: 1

                RowLayout {
                    id: floatingBarRow
                    anchors.centerIn: parent
                    spacing: 6

                    // Subtle hint when nothing is selected
                    Label {
                        visible: root.selectedNodeIndex < 0
                        text: root.layoutType === 0
                              ? qsTr("Tip: Drag photos to move • Use handles to resize/rotate • Double-click to bring to front • Ctrl+Z to undo")
                              : qsTr("Tip: Click a photo to swap slots or use as background • Shift+Click another photo for quick swap")
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: "#cbd5e1"
                        elide: Text.ElideRight
                        Layout.maximumWidth: studioViewport.width - 48
                    }

                    // Selected photo controls (Picture Pile)
                    StyledButton {
                        visible: root.selectedNodeIndex >= 0 && root.layoutType === 0
                        text: qsTr("To Front")
                        implicitHeight: 28; leftPadding: 9; rightPadding: 9; topPadding: 3; bottomPadding: 3
                        onClicked: root.selectedNodeIndex = appController.bringCollageNodeToFront(root.selectedNodeIndex)
                    }
                    StyledButton {
                        visible: root.selectedNodeIndex >= 0 && root.layoutType === 0
                        text: qsTr("To Back")
                        implicitHeight: 28; leftPadding: 9; rightPadding: 9; topPadding: 3; bottomPadding: 3
                        onClicked: root.selectedNodeIndex = appController.sendCollageNodeToBack(root.selectedNodeIndex)
                    }
                    StyledButton {
                        visible: root.selectedNodeIndex >= 0 && root.layoutType === 0
                        text: qsTr("Straighten (0°)")
                        implicitHeight: 28; leftPadding: 9; rightPadding: 9; topPadding: 3; bottomPadding: 3
                        onClicked: appController.snapCollageNodeRotation(root.selectedNodeIndex, 0.0)
                    }

                    // Selected photo controls (Mosaic / Grid swap)
                    StyledButton {
                        visible: root.selectedNodeIndex >= 0 && root.layoutType !== 0
                        variant: root.swapModeActive ? "primary" : "secondary"
                        text: root.swapModeActive ? qsTr("Click target photo to swap...") : qsTr("Swap Photo")
                        implicitHeight: 28; leftPadding: 10; rightPadding: 10; topPadding: 3; bottomPadding: 3
                        onClicked: root.swapModeActive = !root.swapModeActive
                    }

                    // Common selected photo controls (All layouts)
                    StyledButton {
                        visible: root.selectedNodeIndex >= 0
                        text: qsTr("Use as Background")
                        implicitHeight: 28; leftPadding: 9; rightPadding: 9; topPadding: 3; bottomPadding: 3
                        onClicked: {
                            var nodes = appController.collageNodes
                            if (root.selectedNodeIndex >= 0 && root.selectedNodeIndex < nodes.length) {
                                root.setBackgroundPhoto(nodes[root.selectedNodeIndex])
                            }
                        }
                    }

                    StyledButton {
                        visible: root.selectedNodeIndex >= 0
                        variant: "dangerOutline"
                        text: qsTr("Remove")
                        implicitHeight: 28; leftPadding: 9; rightPadding: 9; topPadding: 3; bottomPadding: 3
                        onClicked: {
                            appController.removeCollageNode(root.selectedNodeIndex)
                            root.selectedNodeIndex = -1
                            root.swapModeActive = false
                        }
                    }
                }
            }
        }
    }
}
