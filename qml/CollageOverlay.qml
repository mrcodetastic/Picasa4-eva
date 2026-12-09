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

    // Collage settings state
    property int layoutType: 0          // 0=Picture Pile, 1=Mosaic, 2=Regular Grid
    property string pageFormatKey: "Desktop4x3"
    property bool landscape: true
    property int borderStyle: 2         // 0=None, 1=White Border, 2=Polaroid
    property real gridSpacing: 0.015    // 0.0 .. 0.06
    property bool shadows: true
    property bool showCaptions: false
    property string backgroundMode: "solid" // "solid" | "avgcolor"
    property color backgroundColor: "#1e293b"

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
            backgroundColor: root.backgroundColor.toString()
        }
    }

    function rebuildLayout(newSeed) {
        if (!visible) return
        appController.regenerateCollageLayout(currentSettingsMap(), !!newSeed)
    }

    function openFromTray() {
        pageFormatsList = appController.collagePageFormats()
        var count = appController.prepareCollageFromTray()
        visible = true
        forceActiveFocus()
        if (count > 0) {
            appController.regenerateCollageLayout(currentSettingsMap(), false)
        }
    }

    function closeOverlay() {
        if (appController.collageExportRunning) return
        visible = false
        closed()
    }

    Keys.onEscapePressed: closeOverlay()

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
        // Left Control Panel
        // =====================================================================
        Rectangle {
            Layout.preferredWidth: 310
            Layout.fillHeight: true
            color: "#f8fafc"

            // Right hairline divider
            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 1
                color: "#cbd5e1"
                z: 5
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // Panel Header
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 56
                    color: "#ffffff"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 10

                        StyledButton {
                            text: qsTr("← Back")
                            enabled: !appController.collageExportRunning
                            onClicked: root.closeOverlay()
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: qsTr("Collage Maker")
                                font.pixelSize: Math.round(15 * appController.uiFontScale)
                                font.bold: true
                                color: "#0f172a"
                            }
                            Label {
                                text: appController.collagePhotoCount === 1
                                      ? qsTr("1 photo from tray")
                                      : qsTr("%1 photos from tray").arg(appController.collagePhotoCount)
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                color: "#64748b"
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

                // Scrollable Controls Area
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    ColumnLayout {
                        width: 308
                        spacing: 14

                        Item { implicitHeight: 2 }

                        // Skipped videos notice
                        Rectangle {
                            visible: appController.collageSkippedVideos > 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                        text: modelData.label
                                        variant: root.layoutType === modelData.id ? "primary" : "secondary"
                                        enabled: !appController.collageExportRunning
                                        onClicked: {
                                            if (root.layoutType !== modelData.id) {
                                                root.layoutType = modelData.id
                                                root.rebuildLayout(false)
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // 2. Page Format & Orientation
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                        root.rebuildLayout(false)
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                visible: root.pageFormatKey !== "Square"

                                StyledButton {
                                    Layout.fillWidth: true
                                    text: qsTr("Landscape")
                                    variant: root.landscape ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: {
                                        if (!root.landscape) {
                                            root.landscape = true
                                            root.rebuildLayout(false)
                                        }
                                    }
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    text: qsTr("Portrait")
                                    variant: !root.landscape ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: {
                                        if (root.landscape) {
                                            root.landscape = false
                                            root.rebuildLayout(false)
                                        }
                                    }
                                }
                            }
                        }

                        // 3a. Picture Pile Frame Style (Polaroid / White Border / None)
                        ColumnLayout {
                            visible: root.layoutType === 0
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                        text: modelData.label
                                        variant: root.borderStyle === modelData.id ? "primary" : "secondary"
                                        enabled: !appController.collageExportRunning
                                        onClicked: {
                                            if (root.borderStyle !== modelData.id) {
                                                root.borderStyle = modelData.id
                                                root.rebuildLayout(false)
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
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                          : Math.round(root.gridSpacing * 1000) / 10 + "%"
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
                                    root.rebuildLayout(false)
                                }
                            }
                        }

                        // 4. Shadows
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
                            spacing: 4

                            CheckBox {
                                checked: root.shadows
                                enabled: !appController.collageExportRunning
                                text: qsTr("Drop shadows")
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                onToggled: root.shadows = checked
                            }
                        }

                        // 5. Background
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                    text: qsTr("Solid Color")
                                    variant: root.backgroundMode === "solid" ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: root.backgroundMode = "solid"
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    text: qsTr("Avg. Color")
                                    variant: root.backgroundMode === "avgcolor" ? "primary" : "secondary"
                                    enabled: !appController.collageExportRunning
                                    onClicked: root.backgroundMode = "avgcolor"
                                }
                            }

                            // Swatches row
                            RowLayout {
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

                                Item { Layout.fillWidth: true }

                                StyledButton {
                                    text: qsTr("Custom...")
                                    leftPadding: 8
                                    rightPadding: 8
                                    enabled: !appController.collageExportRunning
                                    onClicked: customColorDialog.open()
                                }
                            }
                        }

                        // 6. Shuffle / Re-layout actions
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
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
                                    text: qsTr("Shuffle Order")
                                    enabled: !appController.collageExportRunning && appController.collagePhotoCount > 1
                                    onClicked: appController.shuffleCollageOrder(root.currentSettingsMap())
                                }

                                StyledButton {
                                    Layout.fillWidth: true
                                    visible: root.layoutType !== 2
                                    text: root.layoutType === 0 ? qsTr("Scatter") : qsTr("Re-pack")
                                    enabled: !appController.collageExportRunning && appController.collagePhotoCount > 0
                                    onClicked: root.rebuildLayout(true)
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

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            StyledButton {
                                Layout.fillWidth: true
                                variant: appController.collageExportRunning ? "danger" : "primary"
                                text: appController.collageExportRunning
                                      ? qsTr("Cancel Export")
                                      : qsTr("Create & Save Collage...")
                                enabled: appController.collageExportRunning || appController.collagePhotoCount > 0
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
        // Right Live Collage Preview Studio
        // =====================================================================
        Item {
            id: studioViewport
            Layout.fillWidth: true
            Layout.fillHeight: true

            readonly property real pad: 32
            readonly property real availW: Math.max(120, width - pad * 2)
            readonly property real availH: Math.max(120, height - pad * 2)
            readonly property real pageAspect: Math.max(0.25, appController.collagePageAspect)
            readonly property real sheetW: (availW / availH > pageAspect) ? (availH * pageAspect) : availW
            readonly property real sheetH: sheetW / pageAspect
            readonly property real unitScale: sheetW / 1024.0

            // Empty state (if tray had only videos)
            ColumnLayout {
                anchors.centerIn: parent
                visible: appController.collagePhotoCount === 0
                spacing: 10

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("No photos available in the Selection Tray")
                    font.pixelSize: Math.round(16 * appController.uiFontScale)
                    font.bold: true
                    color: "#e2e8f0"
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Add at least one photo to the Selection Tray to create a collage.")
                    font.pixelSize: Math.round(13 * appController.uiFontScale)
                    color: "#94a3b8"
                }
            }

            // Outer ambient shadow behind the collage page
            Rectangle {
                visible: appController.collagePhotoCount > 0
                anchors.centerIn: collageSheet
                width: collageSheet.width + 16
                height: collageSheet.height + 16
                radius: 4
                color: "#44000000"
            }

            // The Live Collage Sheet
            Rectangle {
                id: collageSheet
                visible: appController.collagePhotoCount > 0
                anchors.centerIn: parent
                width: Math.round(studioViewport.sheetW)
                height: Math.round(studioViewport.sheetH)
                color: root.resolvedBackground
                clip: true

                Repeater {
                    model: appController.collageNodes

                    delegate: Item {
                        id: nodeItem
                        readonly property real s: studioViewport.unitScale
                        x: modelData.x * s
                        y: modelData.y * s
                        width: modelData.width * s
                        height: modelData.height * s
                        rotation: modelData.angleDeg
                        transformOrigin: Item.Center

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
                    }
                }
            }
        }
    }
}
