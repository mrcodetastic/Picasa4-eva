import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    modal: true
    anchors.centerIn: parent
    width: Math.min(640, parent ? parent.width - 40 : 640)
    height: Math.min(580, parent ? parent.height - 60 : 580)
    padding: 16
    standardButtons: Dialog.NoButton

    // Modes: "move" (pick existing or create new), "newFolder" (focus new folder input), "merge" (merge a folder into another)
    property string mode: "move"
    property var targetItems: []
    property var targetMediaIds: []
    property string sourceFolderPath: ""
    property var sourceCollectionId: 0
    property string sourceFolderName: ""

    property string searchText: ""
    property int highlightedIndex: 0
    property bool showNewFolderPane: false
    property var parentChoices: []
    property int selectedParentIndex: 0
    property bool trashEmptySourceAfterMerge: true
    property string suggestedDatePrefix: ""

    signal moveCompleted(var result)

    title: {
        if (mode === "merge") return qsTr("Merge Folder \"") + sourceFolderName + qsTr("\" into...")
        var n = targetMediaIds.length
        if (mode === "newFolder") {
            return n === 1 ? qsTr("Move 1 Item to New Folder") : qsTr("Move %1 Items to New Folder").arg(n)
        }
        return n === 1 ? qsTr("Move 1 Item to Folder") : qsTr("Move %1 Items to Folder").arg(n)
    }

    function openForMove(items, focusNewFolder) {
        mode = focusNewFolder ? "newFolder" : "move"
        targetItems = items ? items.slice() : []
        var ids = []
        for (var i = 0; i < targetItems.length; ++i) {
            if (targetItems[i] && targetItems[i].id !== undefined) {
                ids.push(targetItems[i].id)
            }
        }
        targetMediaIds = ids
        sourceCollectionId = 0
        sourceFolderName = ""
        sourceFolderPath = (targetItems.length > 0 && targetItems[0].fullPath)
                           ? appController.parentDirectoryOf(targetItems[0].fullPath)
                           : ""
        suggestedDatePrefix = computeDatePrefix(targetItems)
        buildParentChoices()
        searchText = ""
        filterField.text = ""
        newFolderNameField.text = ""
        highlightedIndex = 0
        showNewFolderPane = focusNewFolder
        open()
        Qt.callLater(function() {
            if (focusNewFolder) {
                newFolderNameField.forceActiveFocus()
            } else {
                filterField.forceActiveFocus()
            }
        })
    }

    function openForMerge(colId, colName, colPath) {
        mode = "merge"
        targetItems = []
        targetMediaIds = []
        sourceCollectionId = colId
        sourceFolderName = colName || ""
        sourceFolderPath = colPath || ""
        trashEmptySourceAfterMerge = true
        searchText = ""
        filterField.text = ""
        newFolderNameField.text = ""
        highlightedIndex = 0
        showNewFolderPane = false
        open()
        Qt.callLater(function() { filterField.forceActiveFocus() })
    }

    function computeDatePrefix(items) {
        if (!items || items.length === 0) return ""
        var ts = items[0].dateTaken || 0
        if (ts <= 0) return ""
        var d = new Date(ts * 1000)
        if (isNaN(d.getTime())) return ""
        var y = d.getFullYear()
        var m = d.getMonth() + 1
        var day = d.getDate()
        return y + "-" + (m < 10 ? "0" + m : m) + "-" + (day < 10 ? "0" + day : day) + " "
    }

    function buildParentChoices() {
        var choices = []
        var seen = {}
        function addChoice(label, path) {
            if (!path || path.length === 0) return
            if (seen[path]) return
            seen[path] = true
            choices.push({ label: label, path: path })
        }

        if (sourceFolderPath.length > 0) {
            var siblingParent = appController.parentDirectoryOf(sourceFolderPath)
            if (siblingParent && siblingParent.length > 0) {
                addChoice(qsTr("Next to current folder (") + siblingParent + ")", siblingParent)
            }
            addChoice(qsTr("Subfolder of current folder (") + sourceFolderPath + ")", sourceFolderPath)
        }
        if (appController.defaultImportFolder && appController.defaultImportFolder.length > 0) {
            addChoice(qsTr("Default Import Folder (") + appController.defaultImportFolder + ")", appController.defaultImportFolder)
        }
        var watched = appController.watchedFolders || []
        for (var i = 0; i < watched.length; ++i) {
            if (watched[i] && watched[i].path) {
                addChoice(qsTr("Watched root (") + watched[i].path + ")", watched[i].path)
            }
        }
        parentChoices = choices
        selectedParentIndex = 0
    }

    property var filteredFolders: {
        var all = appController.diskFolders || []
        var q = searchText.trim().toLowerCase()
        var recentList = appController.recentMoveFolders || []
        var recentMap = {}
        for (var r = 0; r < recentList.length; ++r) {
            recentMap[recentList[r]] = r
        }

        var recentMatches = []
        var otherMatches = []
        for (var i = 0; i < all.length; ++i) {
            var f = all[i]
            if (mode === "merge" && f.sourcePath === sourceFolderPath) continue
            var nameL = (f.name || "").toLowerCase()
            var pathL = (f.sourcePath || "").toLowerCase()
            if (q.length > 0 && nameL.indexOf(q) === -1 && pathL.indexOf(q) === -1) continue

            var isRecent = recentMap[f.sourcePath] !== undefined
            var entry = {
                id: f.id,
                name: f.name,
                sourcePath: f.sourcePath,
                parentPath: f.parentPath,
                itemCount: f.itemCount,
                isRecent: isRecent,
                recentRank: isRecent ? recentMap[f.sourcePath] : 999
            }
            if (isRecent && q.length === 0) {
                recentMatches.push(entry)
            } else {
                otherMatches.push(entry)
            }
        }
        recentMatches.sort(function(a, b) { return a.recentRank - b.recentRank })
        return recentMatches.concat(otherMatches)
    }

    onFilteredFoldersChanged: {
        if (highlightedIndex >= filteredFolders.length) {
            highlightedIndex = Math.max(0, filteredFolders.length - 1)
        }
    }

    function executeMoveToPath(destPath) {
        if (!destPath || destPath.length === 0) return
        var res
        if (mode === "merge") {
            res = appController.mergeFolderInto(sourceCollectionId, sourceFolderPath, destPath, trashEmptySourceAfterMerge)
        } else {
            res = appController.moveMediaToFolder(targetMediaIds, destPath, false)
        }
        root.close()
        root.moveCompleted(res)
    }

    function executeMoveToNewFolder() {
        var name = newFolderNameField.text.trim()
        if (name.length === 0) return
        if (parentChoices.length === 0 || selectedParentIndex < 0 || selectedParentIndex >= parentChoices.length) return
        var parentPath = parentChoices[selectedParentIndex].path
        var res = appController.moveMediaToNewSubfolder(targetMediaIds, parentPath, name)
        if (!res.error) {
            root.close()
            root.moveCompleted(res)
        }
    }

    contentItem: ColumnLayout {
        spacing: 10

        // Search box (hidden only when strictly creating new folder? Keep visible so user can still switch!)
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: root.mode !== "newFolder"

            TextField {
                id: filterField
                Layout.fillWidth: true
                placeholderText: qsTr("Type to filter folders... (↑/↓ to navigate, Enter to move)")
                selectByMouse: true
                onTextChanged: {
                    root.searchText = text
                    root.highlightedIndex = 0
                }
                Keys.onDownPressed: {
                    if (root.filteredFolders.length > 0) {
                        root.highlightedIndex = Math.min(root.filteredFolders.length - 1, root.highlightedIndex + 1)
                        folderListView.positionViewAtIndex(root.highlightedIndex, ListView.Contain)
                    }
                }
                Keys.onUpPressed: {
                    if (root.filteredFolders.length > 0) {
                        root.highlightedIndex = Math.max(0, root.highlightedIndex - 1)
                        folderListView.positionViewAtIndex(root.highlightedIndex, ListView.Contain)
                    }
                }
                Keys.onReturnPressed: {
                    if (root.filteredFolders.length > 0 && root.highlightedIndex >= 0 && root.highlightedIndex < root.filteredFolders.length) {
                        root.executeMoveToPath(root.filteredFolders[root.highlightedIndex].sourcePath)
                    }
                }
                Keys.onEnterPressed: {
                    if (root.filteredFolders.length > 0 && root.highlightedIndex >= 0 && root.highlightedIndex < root.filteredFolders.length) {
                        root.executeMoveToPath(root.filteredFolders[root.highlightedIndex].sourcePath)
                    }
                }
            }

            Button {
                visible: root.mode === "move"
                text: root.showNewFolderPane ? qsTr("Hide New Folder") : qsTr("+ New Folder")
                onClicked: {
                    root.showNewFolderPane = !root.showNewFolderPane
                    if (root.showNewFolderPane) {
                        newFolderNameField.forceActiveFocus()
                    } else {
                        filterField.forceActiveFocus()
                    }
                }
            }
        }

        // Inline New Folder creation pane
        Rectangle {
            visible: root.mode !== "merge" && (root.showNewFolderPane || root.mode === "newFolder")
            Layout.fillWidth: true
            implicitHeight: newFolderCol.implicitHeight + 20
            color: "#f8fafc"
            border.color: "#cbd5e1"
            radius: 6

            ColumnLayout {
                id: newFolderCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Label {
                    text: qsTr("Create New Folder on Disk & Move Items")
                    font.bold: true
                    font.pixelSize: 12
                    color: "#0f172a"
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        text: qsTr("Parent:")
                        font.pixelSize: 12
                        color: "#475569"
                    }
                    ComboBox {
                        id: parentCombo
                        Layout.fillWidth: true
                        model: root.parentChoices.map(function(c) { return c.label })
                        currentIndex: root.selectedParentIndex
                        onActivated: function(idx) { root.selectedParentIndex = idx }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    TextField {
                        id: newFolderNameField
                        Layout.fillWidth: true
                        placeholderText: qsTr("New folder name (e.g. 2024-07 Summer Trip)")
                        selectByMouse: true
                        Keys.onReturnPressed: root.executeMoveToNewFolder()
                        Keys.onEnterPressed: root.executeMoveToNewFolder()
                    }

                    Button {
                        visible: root.suggestedDatePrefix.length > 0
                        text: qsTr("+ Date")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Insert date prefix: ") + root.suggestedDatePrefix
                        onClicked: {
                            if (!newFolderNameField.text.startsWith(root.suggestedDatePrefix)) {
                                newFolderNameField.text = root.suggestedDatePrefix + newFolderNameField.text
                            }
                            newFolderNameField.forceActiveFocus()
                            newFolderNameField.cursorPosition = newFolderNameField.text.length
                        }
                    }

                    Button {
                        text: qsTr("Create & Move")
                        highlighted: true
                        enabled: newFolderNameField.text.trim().length > 0 && root.parentChoices.length > 0
                        onClicked: root.executeMoveToNewFolder()
                    }
                }
            }
        }

        // Folder list (for "move" and "merge" modes)
        Rectangle {
            visible: root.mode !== "newFolder"
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "#ffffff"
            border.color: "#cbd5e1"
            radius: 6
            clip: true

            ListView {
                id: folderListView
                anchors.fill: parent
                anchors.margins: 4
                spacing: 2
                model: root.filteredFolders
                clip: true
                ScrollBar.vertical: ScrollBar { id: folderScrollBar }

                delegate: Rectangle {
                    width: folderListView.width - (folderScrollBar.visible ? folderScrollBar.width + 2 : 0)
                    height: 44
                    radius: 4
                    color: index === root.highlightedIndex
                           ? "#dbeafe"
                           : (rowMouse.containsMouse ? "#f1f5f9" : "transparent")
                    border.color: index === root.highlightedIndex ? "#3b82f6" : "transparent"
                    border.width: index === root.highlightedIndex ? 1 : 0

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8

                        Label {
                            text: modelData.isRecent ? "★" : "📁"
                            color: modelData.isRecent ? "#d97706" : "#475569"
                            font.pixelSize: 13
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 1

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: 6
                                Label {
                                    text: modelData.name
                                    font.bold: true
                                    font.pixelSize: 12
                                    color: "#0f172a"
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                }
                                Rectangle {
                                    visible: modelData.isRecent && root.searchText.trim().length === 0
                                    radius: 3
                                    color: "#fef3c7"
                                    border.color: "#fcd34d"
                                    implicitWidth: recentTag.implicitWidth + 8
                                    implicitHeight: 16
                                    Label {
                                        id: recentTag
                                        anchors.centerIn: parent
                                        text: qsTr("Recent")
                                        font.pixelSize: 10
                                        color: "#92400e"
                                    }
                                }
                            }

                            Label {
                                text: modelData.sourcePath
                                font.pixelSize: 10
                                color: "#64748b"
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                        }

                        Label {
                            text: "(" + modelData.itemCount + ")"
                            font.pixelSize: 11
                            color: "#64748b"
                            Layout.alignment: Qt.AlignVCenter
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.highlightedIndex = index
                        }
                        onDoubleClicked: {
                            root.executeMoveToPath(modelData.sourcePath)
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: root.filteredFolders.length === 0
                    text: qsTr("No matching folders found. Click \"+ New Folder\" to create one.")
                    color: "#64748b"
                    font.pixelSize: 12
                }
            }
        }

        // Merge option checkbox
        CheckBox {
            visible: root.mode === "merge"
            checked: root.trashEmptySourceAfterMerge
            text: qsTr("Move source folder to Recycle Bin once empty")
            onToggled: root.trashEmptySourceAfterMerge = checked
        }

        // Footer buttons
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Label {
                visible: root.mode === "move"
                text: qsTr("Double-click or press Enter to move")
                font.pixelSize: 11
                color: "#64748b"
            }

            Item { Layout.fillWidth: true }

            Button {
                text: qsTr("Cancel")
                onClicked: root.close()
            }

            Button {
                visible: root.mode !== "newFolder"
                highlighted: true
                text: root.mode === "merge" ? qsTr("Merge Here") : qsTr("Move Here")
                enabled: root.filteredFolders.length > 0 && root.highlightedIndex >= 0 && root.highlightedIndex < root.filteredFolders.length
                onClicked: {
                    root.executeMoveToPath(root.filteredFolders[root.highlightedIndex].sourcePath)
                }
            }
        }
    }
}
