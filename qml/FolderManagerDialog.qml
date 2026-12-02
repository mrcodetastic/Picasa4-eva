import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Dialog {
    id: root
    title: "Folder Manager"
    modal: true
    anchors.centerIn: parent
    width: 840
    height: 480
    padding: 1
    standardButtons: Dialog.Close

    background: Rectangle {
        color: "#f4f6fa"
        border.color: "#94a3b8"
        border.width: 1
        radius: 6
    }

    property string relocatingOldPath: ""

    FolderDialog {
        id: addFolderDialog
        title: "Select Folder to Scan"
        onAccepted: appController.addWatchedFolder(selectedFolder, 2)
    }

    FolderDialog {
        id: relocateFolderDialog
        title: "Select New Location for: " + root.relocatingOldPath
        onAccepted: {
            if (root.relocatingOldPath.length > 0) {
                appController.relocateWatchedFolder(root.relocatingOldPath, selectedFolder)
                root.relocatingOldPath = ""
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "#f4f6fa"

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Top Header Banner
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 62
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
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 12

                    ColumnLayout {
                        spacing: 2
                        Layout.fillWidth: true
                        Label {
                            text: "Watched Library Folders"
                            font.bold: true
                            font.pixelSize: 15
                            color: "#0f172a"
                        }
                        Label {
                            text: "Choose scan behavior, relocate moved drives without losing metadata, or pick one Default Import Target."
                            font.pixelSize: 12
                            color: "#64748b"
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    Button {
                        text: "+ Add Folder..."
                        highlighted: true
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
                    text: "No folders configured yet. Click '+ Add Folder...' to get started."
                    color: "#64748b"
                    font.pixelSize: 13
                }

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 62
                    radius: 6
                    color: "#ffffff"
                    border.color: modelData.isDefaultImport ? "#2563eb" : "#cbd5e1"
                    border.width: modelData.isDefaultImport ? 1.5 : 1

                    // Left accent bar for Default Import Target
                    Rectangle {
                        visible: !!modelData.isDefaultImport
                        width: 4
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        radius: 2
                        color: "#2563eb"
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 12
                        spacing: 10

                        Label {
                            text: "📁"
                            font.pixelSize: 18
                        }

                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true

                            Label {
                                text: modelData.path
                                font.bold: true
                                font.pixelSize: 13
                                color: "#0f172a"
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: !!modelData.isDefaultImport
                                text: "✓ Active Default Import Target"
                                font.pixelSize: 11
                                font.bold: true
                                color: "#2563eb"
                            }
                        }

                        Button {
                            text: modelData.isDefaultImport ? "✓ Default Import Target" : "Default Import Target"
                            checkable: true
                            checked: !!modelData.isDefaultImport
                            highlighted: !!modelData.isDefaultImport
                            ToolTip.text: "Use this folder as the destination for Android MTP imports (only one folder can be selected)"
                            ToolTip.visible: hovered
                            onClicked: appController.setDefaultImportFolder(modelData.id)
                        }

                        ComboBox {
                            Layout.preferredWidth: 145
                            model: ["Remove from Scan", "Scan Once", "Scan Always"]
                            currentIndex: modelData.scanMode
                            onActivated: function(idx) {
                                appController.updateWatchedFolderMode(modelData.path, idx)
                            }
                        }

                        Button {
                            text: "Relocate..."
                            ToolTip.text: "Update folder path in-place (preserves all stars, albums, edits & metadata)"
                            ToolTip.visible: hovered
                            onClicked: {
                                root.relocatingOldPath = modelData.path
                                relocateFolderDialog.open()
                            }
                        }

                        Button {
                            text: "Delete"
                            onClicked: appController.removeWatchedFolder(modelData.id)
                        }
                    }
                }
            }
        }
    }
}
