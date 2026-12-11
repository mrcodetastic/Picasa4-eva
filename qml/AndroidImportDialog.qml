import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    title: qsTr("Import from Android (MTP)")
    modal: true
    anchors.centerIn: parent
    width: Math.min(620, parent ? parent.width - 40 : 620)
    height: Math.min(
                (root.header ? root.header.implicitHeight : 36)
                + topBanner.implicitHeight
                + mainBodyLayout.implicitHeight
                + footerBar.implicitHeight + 2,
                parent ? parent.height - 40 : 680)
    padding: 0
    closePolicy: appController.androidImportRunning ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

    property string trimmedAlbumName: albumNameInput.text.trim()
    property bool albumNameTaken: false
    property bool importCompleted: false
    property bool wasImportRunning: false

    function revalidateAlbumName() {
        var trimmed = albumNameInput.text.trim()
        albumNameTaken = trimmed.length > 0 && appController.importAlbumNameExists(trimmed)
    }

    Connections {
        target: appController
        function onAndroidImportChanged() {
            if (root.wasImportRunning && !appController.androidImportRunning) {
                if (appController.androidImportProgress >= 1.0) {
                    root.importCompleted = true
                    albumNameInput.text = ""
                    deleteAfterImportCheck.checked = false
                }
                root.revalidateAlbumName()
            }
            root.wasImportRunning = appController.androidImportRunning
        }
    }

    background: Rectangle {
        color: "#f8fafc"
        border.color: "#cbd5e1"
        border.width: 1
        radius: 10
    }

    signal requestOpenFolderManager()

    onOpened: {
        root.importCompleted = false
        root.wasImportRunning = appController.androidImportRunning
        deleteAfterImportCheck.checked = false
        appController.refreshAndroidDevices()
        revalidateAlbumName()
        albumNameInput.forceActiveFocus()
    }

    contentItem: Rectangle {
        color: "#f8fafc"
        radius: 10
        clip: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Top Header Banner
            Rectangle {
                id: topBanner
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
                            text: "📱"
                            font.pixelSize: 20
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("Import Photos & Videos from Android")
                            font.bold: true
                            font.pixelSize: Math.round(16 * appController.uiFontScale)
                            color: "#0f172a"
                        }

                        Label {
                            text: qsTr("Copy new camera photos and videos over USB (MTP) into your library")
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#64748b"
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

            // Main Body Content
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true

                ColumnLayout {
                    id: mainBodyLayout
                    x: 20
                    width: parent.width - 40
                    spacing: 12

                    Item { height: 6 }

                // 1) Connected Android Device Card
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: deviceCol.implicitHeight + 24
                    color: "#ffffff"
                    border.color: "#e2e8f0"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: deviceCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 8

                        Label {
                            text: qsTr("Connected Android Device (MTP)")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#334155"
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            StyledComboBox {
                                id: deviceCombo
                                visible: appController.androidDevices.length > 0
                                Layout.fillWidth: true
                                enabled: !appController.androidImportRunning
                                model: appController.androidDevices
                                textRole: "friendlyName"
                            }

                            Rectangle {
                                visible: appController.androidDevices.length === 0
                                Layout.fillWidth: true
                                implicitHeight: noDeviceLabel.implicitHeight + 16
                                radius: 6
                                color: "#fffbeb"
                                border.color: "#fde68a"
                                border.width: 1

                                Label {
                                    id: noDeviceLabel
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    wrapMode: Text.Wrap
                                    color: "#92400e"
                                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                                    text: qsTr("No Android devices detected. Connect your phone via USB, unlock it, select 'File Transfer (MTP)', and click Refresh.")
                                }
                            }

                            StyledButton {
                                text: qsTr("↻ Refresh")
                                Layout.alignment: Qt.AlignVCenter
                                enabled: !appController.androidImportRunning
                                onClicked: {
                                    appController.refreshAndroidDevices()
                                    root.revalidateAlbumName()
                                }
                            }
                        }
                    }
                }

                // 2) Default Import Target Card
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: targetCol.implicitHeight + 24
                    color: "#ffffff"
                    border.color: appController.defaultImportWritable ? "#bbf7d0" : "#fde68a"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: targetCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                text: qsTr("Default Import Target")
                                font.bold: true
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#334155"
                                Layout.fillWidth: true
                            }
                            StyledButton {
                                text: qsTr("Configure...")
                                implicitHeight: 30
                                enabled: !appController.androidImportRunning
                                onClicked: {
                                    root.close()
                                    root.requestOpenFolderManager()
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WrapAnywhere
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: appController.defaultImportWritable ? "#15803d" : "#b45309"
                            text: {
                                if (appController.defaultImportFolder.length === 0)
                                    return "No Default Import Target configured. Open Folder Manager and mark one folder as 'Default Import Target'."
                                if (!appController.defaultImportWritable)
                                    return "Configured target is not writable: " + appController.defaultImportFolder
                                return "✓ " + appController.defaultImportFolder
                            }
                        }
                    }
                }

                // 3) New Album / Subfolder Name + Duplicate Check Card
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: albumCol.implicitHeight + 28
                    color: "#ffffff"
                    border.color: root.albumNameTaken ? "#fca5a5" : "#e2e8f0"
                    border.width: 1
                    radius: 8

                    ColumnLayout {
                        id: albumCol
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        Label {
                            text: qsTr("New Album / Subfolder Name")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#334155"
                        }

                        TextField {
                            id: albumNameInput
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
                            enabled: !appController.androidImportRunning
                            placeholderText: qsTr("e.g. Trip to London 2026")
                            onTextChanged: {
                                if (text.trim().length > 0) {
                                    root.importCompleted = false
                                }
                                root.revalidateAlbumName()
                            }

                            background: Rectangle {
                                radius: 6
                                color: albumNameInput.enabled ? "#ffffff" : "#f1f5f9"
                                border.color: root.albumNameTaken
                                              ? "#ef4444"
                                              : (albumNameInput.activeFocus ? "#2563eb" : "#cbd5e1")
                                border.width: (albumNameInput.activeFocus || root.albumNameTaken) ? 1.5 : 1
                            }
                        }

                        Label {
                            visible: root.albumNameTaken
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#dc2626"
                            text: qsTr("⚠ An album or subfolder with this name already exists. Please choose a different name.")
                        }

                        Label {
                            visible: !root.albumNameTaken && root.trimmedAlbumName.length > 0 && appController.defaultImportWritable
                            Layout.fillWidth: true
                            elide: Text.ElideMiddle
                            font.pixelSize: Math.round(11 * appController.uiFontScale)
                            color: "#64748b"
                            text: qsTr("Destination: ") + appController.defaultImportFolder + "/" + root.trimmedAlbumName
                        }

                        CheckBox {
                            id: excludeDupCheck
                            text: qsTr("Exclude duplicates (skip files whose content fingerprint is already indexed)")
                            checked: true
                            enabled: !appController.androidImportRunning
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                        }

                        CheckBox {
                            id: deleteAfterImportCheck
                            text: qsTr("Delete imported files from Android device 😧⚠️")
                            checked: false
                            enabled: !appController.androidImportRunning
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                        }
                    }
                }

                // Progress & Status
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    visible: appController.androidImportRunning || appController.androidImportStatus.length > 0

                    ProgressBar {
                        Layout.fillWidth: true
                        value: appController.androidImportProgress
                        indeterminate: appController.androidImportRunning && appController.androidImportProgress <= 0.0
                    }

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideMiddle
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: "#475569"
                        text: appController.androidImportStatus
                    }
                }

                    Item { height: 6 }
                }
            }

            // Bottom Footer Action Bar
            Rectangle {
                id: footerBar
                Layout.fillWidth: true
                implicitHeight: Math.max(58, Math.round(34 * appController.uiFontScale) + 24)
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
                        visible: !root.importCompleted || appController.androidImportRunning
                        text: appController.androidImportRunning ? qsTr("Cancel Import") : qsTr("Close")
                        onClicked: {
                            if (appController.androidImportRunning) {
                                appController.cancelAndroidImport()
                            } else {
                                root.close()
                            }
                        }
                    }

                    StyledButton {
                        id: startImportBtn
                        variant: "primary"
                        text: (root.importCompleted && !appController.androidImportRunning) ? qsTr("Done") : qsTr("Start Import")
                        enabled: (root.importCompleted && !appController.androidImportRunning)
                                 || (!appController.androidImportRunning
                                     && appController.androidDevices.length > 0
                                     && appController.defaultImportWritable
                                     && root.trimmedAlbumName.length > 0
                                     && !root.albumNameTaken)
                        onClicked: {
                            if (root.importCompleted && !appController.androidImportRunning) {
                                root.close()
                                return
                            }
                            root.revalidateAlbumName()
                            if (root.albumNameTaken) return
                            var dev = appController.androidDevices[deviceCombo.currentIndex]
                            if (dev) {
                                appController.startAndroidImport(dev.deviceId, root.trimmedAlbumName, excludeDupCheck.checked, deleteAfterImportCheck.checked)
                            }
                        }
                    }
                }
            }
        }
    }
}
