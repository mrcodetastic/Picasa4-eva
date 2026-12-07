import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Dialog {
    id: root
    title: qsTr("Export to HTML File")
    modal: true
    anchors.centerIn: parent
    width: Math.min(600, parent ? parent.width - 40 : 600)
    height: Math.min(540, parent ? parent.height - 40 : 540)
    closePolicy: appController.htmlExportRunning ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    padding: 0

    property var preselectCollectionId: 0
    property var selectedCollection: null

    function openForCollection(colId) {
        preselectCollectionId = colId ? colId : 0
        open()
    }

    function syncSelectedCollection() {
        var list = appController.exportableCollections
        if (!list || list.length === 0) {
            selectedCollection = null
            return
        }
        var idx = Math.max(0, Math.min(collectionCombo.currentIndex, list.length - 1))
        selectedCollection = list[idx]
        if (selectedCollection && selectedCollection.name) {
            titleInput.text = selectedCollection.name
        }
    }

    onOpened: {
        var list = appController.exportableCollections
        var targetIdx = 0
        if (preselectCollectionId > 0 && list) {
            for (var i = 0; i < list.length; ++i) {
                if (list[i].id === preselectCollectionId) {
                    targetIdx = i
                    break
                }
            }
        }
        collectionCombo.currentIndex = targetIdx
        syncSelectedCollection()
    }

    FileDialog {
        id: saveHtmlDialog
        title: qsTr("Save HTML Photo Gallery")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("HTML Photo Gallery (*.html)"), qsTr("All Files (*)")]
        defaultSuffix: "html"
        onAccepted: {
            if (!root.selectedCollection) return
            var maxDim = 1600
            var quality = 85
            if (qualityCombo.currentIndex === 0) { maxDim = 1600; quality = 85 }
            else if (qualityCombo.currentIndex === 1) { maxDim = 2048; quality = 90 }
            else if (qualityCombo.currentIndex === 2) { maxDim = 1200; quality = 80 }
            else { maxDim = 0; quality = 92 }

            var title = titleInput.text.trim().length > 0
                        ? titleInput.text.trim()
                        : root.selectedCollection.name
            appController.startHtmlGalleryExport(root.selectedCollection.id,
                                                 root.selectedCollection.type,
                                                 title,
                                                 selectedFile,
                                                 maxDim,
                                                 quality)
        }
    }

    background: Rectangle {
        color: "#f8fafc"
        radius: 10
        border.color: "#cbd5e1"
        border.width: 1
    }

    contentItem: Rectangle {
        color: "#f8fafc"
        radius: 10
        clip: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header Banner
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 68
                color: "#ffffff"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 12

                    Rectangle {
                        width: 40
                        height: 40
                        radius: 10
                        color: "#eff6ff"
                        border.color: "#bfdbfe"
                        border.width: 1

                        Label {
                            anchors.centerIn: parent
                            text: "🌐"
                            font.pixelSize: 20
                        }
                    }

                    ColumnLayout {
                        spacing: 2
                        Layout.fillWidth: true

                        Label {
                            text: qsTr("Export to HTML File")
                            color: "#0f172a"
                            font.bold: true
                            font.pixelSize: Math.round(16 * appController.uiFontScale)
                        }
                        Label {
                            text: qsTr("Generate a single self-contained, responsive interactive gallery for mobile, tablet & desktop")
                            color: "#64748b"
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            elide: Text.ElideRight
                            Layout.fillWidth: true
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

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: parent.width
                spacing: 14

                Item { height: 4 }

                // 1) Collection Selector
                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    implicitHeight: colCardLayout.implicitHeight + 28
                    color: "#ffffff"
                    border.color: "#e2e8f0"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: colCardLayout
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        Label {
                            text: qsTr("Album or Folder to Export")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#334155"
                        }

                        StyledComboBox {
                            id: collectionCombo
                            Layout.fillWidth: true
                            implicitHeight: 38
                            enabled: !appController.htmlExportRunning && appController.exportableCollections.length > 0
                            model: appController.exportableCollections
                            textRole: "label"
                            onActivated: root.syncSelectedCollection()
                        }

                        Label {
                            visible: appController.exportableCollections.length === 0
                            text: qsTr("No albums or folders with photos are available to export.")
                            color: "#b91c1c"
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                    }
                }

                // 2) Gallery Title & Image Quality
                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    implicitHeight: optCardLayout.implicitHeight + 28
                    color: "#ffffff"
                    border.color: "#e2e8f0"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: optCardLayout
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        Label {
                            text: qsTr("Gallery Title")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#334155"
                        }

                        TextField {
                            id: titleInput
                            Layout.fillWidth: true
                            implicitHeight: 38
                            leftPadding: 12
                            rightPadding: 12
                            topPadding: 8
                            bottomPadding: 8
                            verticalAlignment: TextInput.AlignVCenter
                            font.pixelSize: Math.round(13 * appController.uiFontScale)
                            color: "#0f172a"
                            placeholderTextColor: "#94a3b8"
                            enabled: !appController.htmlExportRunning
                            placeholderText: qsTr("e.g. Summer Holiday 2026")

                            background: Rectangle {
                                radius: 6
                                color: titleInput.enabled ? "#ffffff" : "#f1f5f9"
                                border.color: titleInput.activeFocus ? "#2563eb" : "#cbd5e1"
                                border.width: titleInput.activeFocus ? 1.5 : 1
                            }
                        }

                        Label {
                            text: qsTr("Embedded Image Resolution")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#334155"
                            Layout.topMargin: 4
                        }

                        StyledComboBox {
                            id: qualityCombo
                            Layout.fillWidth: true
                            implicitHeight: 38
                            enabled: !appController.htmlExportRunning
                            model: [
                                qsTr("Balanced — Max 1600px (Recommended for sharing)"),
                                qsTr("High Quality — Max 2048px"),
                                qsTr("Compact — Max 1200px (Smallest file size)"),
                                qsTr("Original Resolution (Largest file size)")
                            ]
                        }

                        Label {
                            text: qsTr("Photos are embedded directly inside a single .html file (Base64 JPEG) with dark/light mode, fullscreen lightbox, swipe/zoom, slideshow & photo download.")
                            font.pixelSize: Math.round(11 * appController.uiFontScale)
                            color: "#64748b"
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                    }
                }

                // 3) Progress & Status
                Rectangle {
                    visible: appController.htmlExportRunning || appController.htmlExportStatus.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    implicitHeight: statusCol.implicitHeight + 24
                    color: "#ffffff"
                    border.color: "#e2e8f0"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: statusCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 8

                        ProgressBar {
                            Layout.fillWidth: true
                            visible: appController.htmlExportRunning || appController.htmlExportProgress > 0
                            from: 0.0
                            to: 1.0
                            value: appController.htmlExportProgress
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                text: appController.htmlExportStatus
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#334155"
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }

                            StyledButton {
                                visible: !appController.htmlExportRunning && appController.htmlExportLastPath.length > 0
                                text: qsTr("Open in Browser")
                                onClicked: appController.openHtmlFileInBrowser(appController.htmlExportLastPath)
                            }
                        }
                    }
                }

                Item { height: 6 }
            }
        }

        // Footer Bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 58
            color: "#ffffff"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: "#e2e8f0"
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 10

                Item { Layout.fillWidth: true }

                StyledButton {
                    text: appController.htmlExportRunning ? qsTr("Cancel Export") : qsTr("Close")
                    onClicked: {
                        if (appController.htmlExportRunning) {
                            appController.cancelHtmlGalleryExport()
                        } else {
                            root.close()
                        }
                    }
                }

                StyledButton {
                    variant: "primary"
                    text: appController.htmlExportRunning ? qsTr("Exporting...") : qsTr("Choose File && Export...")
                    enabled: !appController.htmlExportRunning && root.selectedCollection !== null
                    onClicked: {
                        var baseName = (titleInput.text.trim().length > 0
                                        ? titleInput.text.trim()
                                        : root.selectedCollection.name)
                                       .replace(/[\\/:*?"<>|]/g, "_")
                        saveHtmlDialog.currentFile = baseName + ".html"
                        saveHtmlDialog.open()
                    }
                }
            }
        }
        }
    }
}
