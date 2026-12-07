import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Dialog {
    id: root
    title: qsTr("Folder Manager")
    modal: true
    anchors.centerIn: parent
    width: 840
    height: 500
    padding: 0
    standardButtons: Dialog.NoButton

    background: Rectangle {
        color: "#f8fafc"
        border.color: "#cbd5e1"
        border.width: 1
        radius: 10
    }

    property string relocatingOldPath: ""

    FolderDialog {
        id: addFolderDialog
        title: qsTr("Select Folder to Scan")
        onAccepted: appController.addWatchedFolder(selectedFolder, 2)
    }

    FolderDialog {
        id: relocateFolderDialog
        title: qsTr("Select New Location for: ") + root.relocatingOldPath
        onAccepted: {
            if (root.relocatingOldPath.length > 0) {
                appController.relocateWatchedFolder(root.relocatingOldPath, selectedFolder)
                root.relocatingOldPath = ""
            }
        }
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
                Layout.fillWidth: true
                Layout.preferredHeight: 68
                color: "#ffffff"

                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: "#e2e8f0"
                }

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
                            text: "📂"
                            font.pixelSize: 20
                        }
                    }

                    ColumnLayout {
                        spacing: 2
                        Layout.fillWidth: true
                        Label {
                            text: qsTr("Watched Library Folders")
                            font.bold: true
                            font.pixelSize: Math.round(16 * appController.uiFontScale)
                            color: "#0f172a"
                        }
                        Label {
                            text: qsTr("Choose scan behavior, relocate moved drives without losing metadata, or pick one Default Import Target.")
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#64748b"
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    StyledButton {
                        variant: "primary"
                        text: qsTr("+ Add Folder...")
                        onClicked: addFolderDialog.open()
                    }
                }
            }

            // Folder Cards List
            ListView {
                id: folderListView
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 14
                clip: true
                model: appController.watchedFolders
                spacing: 8

                Label {
                    visible: folderListView.count === 0
                    anchors.centerIn: parent
                    text: qsTr("No folders configured yet. Click '+ Add Folder...' to get started.")
                    color: "#64748b"
                    font.pixelSize: Math.round(13 * appController.uiFontScale)
                }

                delegate: Rectangle {
                    id: folderCard
                    width: ListView.view.width
                    height: 66
                    radius: 8
                    clip: true
                    color: modelData.isDefaultImport ? "#f8fbff" : "#ffffff"
                    border.color: modelData.isDefaultImport ? "#3b82f6" : "#cbd5e1"
                    border.width: modelData.isDefaultImport ? 1.5 : 1

                    // Left accent bar for Default Import Target
                    Rectangle {
                        visible: !!modelData.isDefaultImport
                        width: 4
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        color: "#2563eb"
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 14
                        spacing: 10

                        Rectangle {
                            width: 34
                            height: 34
                            radius: 8
                            color: modelData.isDefaultImport ? "#dbeafe" : "#f1f5f9"

                            Label {
                                anchors.centerIn: parent
                                text: "📁"
                                font.pixelSize: Math.round(17 * appController.uiFontScale)
                            }
                        }

                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true

                            Label {
                                text: modelData.path
                                font.bold: true
                                font.pixelSize: Math.round(13 * appController.uiFontScale)
                                color: "#0f172a"
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }

                            Label {
                                text: modelData.isDefaultImport
                                      ? "✓ Active Default Import Target"
                                      : "Watched Library Folder"
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                font.bold: !!modelData.isDefaultImport
                                color: modelData.isDefaultImport ? "#2563eb" : "#64748b"
                            }
                        }

                        Button {
                            id: importTargetBtn
                            Layout.preferredWidth: 164
                            Layout.preferredHeight: 32
                            text: modelData.isDefaultImport ? qsTr("✓ Default Import Target") : qsTr("Set as Import Target")
                            ToolTip.text: modelData.isDefaultImport
                                          ? "This folder is the destination for Android MTP imports"
                                          : "Use this folder as the destination for Android MTP imports"
                            ToolTip.visible: hovered
                            onClicked: appController.setDefaultImportFolder(modelData.id)

                            contentItem: Label {
                                text: importTargetBtn.text
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                font.bold: !!modelData.isDefaultImport
                                color: modelData.isDefaultImport ? "#1d4ed8" : "#334155"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            background: Rectangle {
                                radius: 6
                                color: modelData.isDefaultImport
                                       ? (importTargetBtn.hovered ? "#bfdbfe" : "#dbeafe")
                                       : (importTargetBtn.pressed ? "#e2e8f0" : (importTargetBtn.hovered ? "#f1f5f9" : "#ffffff"))
                                border.color: modelData.isDefaultImport
                                              ? "#60a5fa"
                                              : (importTargetBtn.hovered ? "#94a3b8" : "#cbd5e1")
                                border.width: 1
                            }
                        }

                        StyledComboBox {
                            Layout.preferredWidth: 142
                            Layout.preferredHeight: 32
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            model: [qsTr("Remove from Scan"), qsTr("Scan Once"), qsTr("Scan Always")]
                            currentIndex: modelData.scanMode
                            onActivated: function(idx) {
                                appController.updateWatchedFolderMode(modelData.path, idx)
                            }
                        }

                        Button {
                            id: relocateBtn
                            Layout.preferredWidth: 88
                            Layout.preferredHeight: 32
                            text: qsTr("Relocate...")
                            ToolTip.text: qsTr("Update folder path in-place (preserves all stars, albums, edits & metadata)")
                            ToolTip.visible: hovered
                            onClicked: {
                                root.relocatingOldPath = modelData.path
                                relocateFolderDialog.open()
                            }

                            contentItem: Label {
                                text: relocateBtn.text
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#334155"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }

                            background: Rectangle {
                                radius: 6
                                color: relocateBtn.pressed ? "#e2e8f0" : (relocateBtn.hovered ? "#f1f5f9" : "#ffffff")
                                border.color: relocateBtn.hovered ? "#94a3b8" : "#cbd5e1"
                                border.width: 1
                            }
                        }

                        StyledButton {
                            variant: "dangerOutline"
                            Layout.preferredWidth: 78
                            Layout.preferredHeight: 32
                            text: qsTr("Remove")
                            ToolTip.text: qsTr("Remove this folder from the watchlist (does not delete files from disk)")
                            ToolTip.visible: hovered
                            onClicked: appController.removeWatchedFolder(modelData.id)
                        }
                    }
                }
            }

            // Bottom Footer Bar
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 56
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

                    Item { Layout.fillWidth: true }

                    StyledButton {
                        text: qsTr("Close")
                        onClicked: root.close()
                    }
                }
            }
        }
    }
}
