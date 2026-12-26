import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ApplicationWindow {
    id: window
    width: 1280
    height: 820
    visible: false
    title: qsTr("Picasa 4 (ever)")
    color: "#f0f2f5"
    font.pixelSize: Math.round(13 * fontScale)

    property real fontScale: 1.0
    property bool inspectorVisible: false
    property bool inspectorPinned: false
    property int inspectorTab: 0 // 0=Properties, 1=Location, 2=People
    property var selectedIds: ({})
    property var selectedItemsList: []
    property var lastSelectedItem: null
    property var activeMediaItem: editOverlay.visible && editOverlay.currentItem
                                  ? editOverlay.currentItem
                                  : (mapOverlay.visible && mapOverlay.selectedFilmstripItem
                                     ? mapOverlay.selectedFilmstripItem
                                     : (lastSelectedItem
                                        ? lastSelectedItem
                                        : (appController.selectionTray.length > 0 ? appController.selectionTray[appController.selectionTray.length - 1] : null)))
    property var activeMetadata: ({})
    property var selectedGeoPins: {
        var pins = []
        var activeId = activeMediaItem ? activeMediaItem.id : -1
        if (!editOverlay.visible && !mapOverlay.visible && selectedItemsList && selectedItemsList.length > 1) {
            for (var i = 0; i < selectedItemsList.length; ++i) {
                var it = selectedItemsList[i]
                if (it && it.hasGps && (it.gpsLat !== 0 || it.gpsLon !== 0)) {
                    pins.push({
                        lat: Number(it.gpsLat),
                        lon: Number(it.gpsLon),
                        active: it.id === activeId,
                        label: it.filename || ""
                    })
                }
            }
        }
        if (pins.length === 0 && activeMetadata && activeMetadata.hasGps
            && (activeMetadata.gpsLat || activeMetadata.gpsLon)) {
            pins.push({
                lat: Number(activeMetadata.gpsLat),
                lon: Number(activeMetadata.gpsLon),
                active: true,
                label: activeMetadata.filename || ""
            })
        } else if (pins.length === 0 && activeMediaItem && activeMediaItem.hasGps
                   && (activeMediaItem.gpsLat !== 0 || activeMediaItem.gpsLon !== 0)) {
            pins.push({
                lat: Number(activeMediaItem.gpsLat),
                lon: Number(activeMediaItem.gpsLon),
                active: true,
                label: activeMediaItem.filename || ""
            })
        }
        return pins
    }

    function refreshActiveMetadata() {
        if (!inspectorVisible || !activeMediaItem || !activeMediaItem.fullPath) {
            activeMetadata = ({})
            return
        }
        activeMetadata = appController.getMediaMetadata(activeMediaItem.fullPath, activeMediaItem.mediaType)
    }

    Connections {
        target: appController
        function onMediaMetadataReady(fullPath, metadata) {
            if (window.inspectorVisible && window.activeMediaItem && window.activeMediaItem.fullPath === fullPath) {
                window.activeMetadata = metadata
            }
            if (trayHoverCallout.activeItem && trayHoverCallout.activeItem.fullPath === fullPath) {
                trayHoverCallout.itemMeta = metadata
            }
        }
    }
    property string thumbnailCaptionMode: "none" // "none", "datetime", "filename", "resolution", "filesize"
    readonly property bool showCaptions: thumbnailCaptionMode !== "none"
    property bool showCollectionsScrollbar: false
    property bool settingsReady: false

    function formatThumbnailCaption(item, mode) {
        if (!item) return ""
        if (mode === "filename") {
            return item.filename || ""
        }
        if (mode === "resolution") {
            if (item.width > 0 && item.height > 0) {
                return item.width + " × " + item.height
            }
            return item.filename || ""
        }
        if (mode === "filesize") {
            var bytes = Number(item.fileSize || 0)
            if (bytes > 0) {
                if (bytes < 1024) return bytes + " B"
                if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + " KB"
                if (bytes < 1024 * 1024 * 1024) return (bytes / (1024 * 1024)).toFixed(1) + " MB"
                return (bytes / (1024 * 1024 * 1024)).toFixed(2) + " GB"
            }
            return item.filename || ""
        }
        // "datetime" or hover fallback when mode === "none"
        return item.captureDateText ? item.captureDateText : (item.filename || "")
    }
    property var lastCollectionId: 0
    property var pendingRestoreCollectionId: 0
    property var pendingRestoreAnchor: null
    property var pendingRestoreMediaId: 0
    property real thumbZoomValue: 180
    property bool eKeyPressed: false

    // Drag-and-drop state for moving thumbnails onto sidebar folders
    property bool mediaDragActive: false
    property var dragMediaIds: []
    property int dragItemCount: 0
    property real dragOverlayX: 0
    property real dragOverlayY: 0

    function startMediaDrag(item, winPt) {
        if (!item) return
        var ids = []
        if (window.selectedItemsList.length > 1 && window.selectedIds[item.id]) {
            for (var i = 0; i < window.selectedItemsList.length; ++i) {
                ids.push(window.selectedItemsList[i].id)
            }
        } else {
            ids.push(item.id)
        }
        dragMediaIds = ids
        dragItemCount = ids.length
        dragOverlayX = winPt.x
        dragOverlayY = winPt.y
        mediaDragActive = true
    }

    function updateMediaDrag(winPt) {
        if (!mediaDragActive) return
        dragOverlayX = winPt.x
        dragOverlayY = winPt.y
    }

    function finishMediaDrag() {
        if (!mediaDragActive) return
        mediaDragProxy.Drag.drop()
        mediaDragActive = false
        dragMediaIds = []
        dragItemCount = 0
    }

    function cancelMediaDrag() {
        if (!mediaDragActive) return
        mediaDragActive = false
        dragMediaIds = []
        dragItemCount = 0
    }

    Timer {
        id: thumbZoomApplyTimer
        interval: 40
        repeat: false
        onTriggered: galleryView.applyGridLayout(true)
    }

    onThumbZoomValueChanged: {
        thumbZoomApplyTimer.restart()
        window.scheduleSaveSettings()
    }

    onActiveChanged: {
        if (!active) {
            eKeyPressed = false
        }
    }

    function openMediaItem(item) {
        if (!item) return
        if (window.eKeyPressed) {
            window.eKeyPressed = false
            appController.openInExternalPlayer(item.fullPath)
        } else {
            editOverlay.openItem(item)
        }
    }

    function scheduleSaveSettings() {
        if (settingsReady) {
            saveSettingsTimer.restart()
        }
    }

    function saveCurrentSettings() {
        if (!settingsReady) return
        var isMax = (window.visibility === Window.Maximized)
        var isFull = (window.visibility === Window.FullScreen)
        var isMin = (window.visibility === Window.Minimized)
        var anchor = appController.galleryModel.viewportAnchor()
        var patch = {
            leftPaneWidth: Math.round(leftPane.width),
            inspectorWidth: Math.round(inspectorOverlay.panelWidth),
            inspectorTab: window.inspectorTab,
            inspectorPinned: window.inspectorPinned,
            inspectorVisible: window.inspectorVisible,
            thumbSize: Math.round(window.thumbZoomValue),
            fontScale: window.fontScale,
            showCaptions: window.showCaptions,
            thumbnailCaptionMode: window.thumbnailCaptionMode,
            showCollectionsScrollbar: window.showCollectionsScrollbar,
            windowMaximized: isMax,
            lastCollectionId: window.lastCollectionId ? Number(window.lastCollectionId) : 0,
            anchorCollectionId: (anchor && anchor.collectionId) ? Number(anchor.collectionId) : 0,
            anchorMediaIndex: (anchor && anchor.mediaIndex !== undefined) ? Number(anchor.mediaIndex) : -1,
            anchorPixelOffset: (anchor && anchor.pixelOffset !== undefined) ? Number(anchor.pixelOffset) : 0,
            lastSelectedMediaId: (window.lastSelectedItem && window.lastSelectedItem.id) ? Number(window.lastSelectedItem.id) : 0
        }
        if (window.visible && !isMax && !isFull && !isMin && window.width >= 600 && window.height >= 400) {
            patch.windowWidth = Math.round(window.width)
            patch.windowHeight = Math.round(window.height)
            patch.windowX = Math.round(window.x)
            patch.windowY = Math.round(window.y)
        }
        appController.saveUiSettings(patch)
    }

    function restoreLastSessionSelection() {
        gridResizeTimer.stop()
        if (galleryView.height > 0) {
            appController.galleryModel.setViewportHeight(galleryView.height)
        }
        galleryView.applyGridLayout(false)

        var targetColId = pendingRestoreCollectionId
        var targetAnchor = pendingRestoreAnchor
        var targetMediaId = pendingRestoreMediaId
        pendingRestoreCollectionId = 0
        pendingRestoreAnchor = null
        pendingRestoreMediaId = 0
        window.settingsReady = true

        Qt.callLater(function() {
            var restoredAnchor = false
            if (targetAnchor && targetAnchor.collectionId > 0) {
                restoredAnchor = appController.galleryModel.restoreViewportAnchor(
                    targetAnchor.collectionId,
                    targetAnchor.mediaIndex,
                    targetAnchor.pixelOffset
                )
                if (restoredAnchor) {
                    window.lastCollectionId = targetAnchor.collectionId
                }
            }
            if (!restoredAnchor && targetColId > 0) {
                if (appController.galleryModel.restoreViewportAnchor(targetColId, -1, 0)) {
                    restoredAnchor = true
                    window.lastCollectionId = targetColId
                }
            }

            if (targetMediaId > 0) {
                var item = appController.galleryModel.itemById(targetMediaId)
                if (item && item.id) {
                    var nextIds = {}
                    nextIds[item.id] = true
                    window.selectedIds = nextIds
                    window.selectedItemsList = [item]
                    window.lastSelectedItem = item
                    if (item.collectionId && item.collectionId > 0 && !restoredAnchor) {
                        window.lastCollectionId = item.collectionId
                        galleryView.ensureMediaVisible(item.id)
                    }
                }
            }

            galleryView.updateScrollMetrics()
            if (window.lastCollectionId > 0) {
                collectionList.ensureCollectionVisible(window.lastCollectionId)
            }
        })
    }

    function cancelPendingRestore() {
        if (restoreSessionTimer.running) {
            restoreSessionTimer.stop()
        }
        pendingRestoreCollectionId = 0
        pendingRestoreAnchor = null
        pendingRestoreMediaId = 0
        window.settingsReady = true
    }

    onLastCollectionIdChanged: {
        if (window.settingsReady && lastCollectionId > 0) {
            collectionList.ensureCollectionVisible(lastCollectionId)
        }
    }

    Timer {
        id: saveSettingsTimer
        interval: 400
        onTriggered: window.saveCurrentSettings()
    }

    Timer {
        id: restoreSessionTimer
        interval: 120
        repeat: false
        onTriggered: window.restoreLastSessionSelection()
    }

    onXChanged: scheduleSaveSettings()
    onYChanged: scheduleSaveSettings()
    onWidthChanged: scheduleSaveSettings()
    onHeightChanged: scheduleSaveSettings()
    onVisibilityChanged: scheduleSaveSettings()
    onFontScaleChanged: {
        appController.uiFontScale = fontScale
        appController.galleryModel.headerHeight = Math.round(36 + 44 * fontScale)
        scheduleSaveSettings()
    }
    onThumbnailCaptionModeChanged: scheduleSaveSettings()
    onShowCollectionsScrollbarChanged: scheduleSaveSettings()
    onInspectorTabChanged: scheduleSaveSettings()
    onInspectorPinnedChanged: scheduleSaveSettings()
    onInspectorVisibleChanged: {
        scheduleSaveSettings()
        refreshActiveMetadata()
    }
    onActiveMediaItemChanged: refreshActiveMetadata()
    onLastSelectedItemChanged: scheduleSaveSettings()
    onClosing: saveCurrentSettings()

    Component.onCompleted: {
        var s = appController.loadUiSettings()
        var startMaximized = false
        if (s) {
            var hasSavedPos = (s.windowX !== undefined && s.windowY !== undefined)
            var savedW = (s.windowWidth !== undefined && s.windowWidth >= 640) ? Math.round(Number(s.windowWidth)) : window.width
            var savedH = (s.windowHeight !== undefined && s.windowHeight >= 440) ? Math.round(Number(s.windowHeight)) : window.height
            var savedX = hasSavedPos ? Math.round(Number(s.windowX)) : 0
            var savedY = hasSavedPos ? Math.round(Number(s.windowY)) : 0
            var geom = appController.clampWindowGeometry(savedX, savedY, savedW, savedH, hasSavedPos)
            if (geom) {
                window.width = geom.width
                window.height = geom.height
                if (geom.hasPos) {
                    window.x = geom.x
                    window.y = geom.y
                }
            }
            startMaximized = (s.windowMaximized === true)
            if (s.leftPaneWidth !== undefined)
                leftPane.SplitView.preferredWidth = Math.max(190, Math.min(600, s.leftPaneWidth))
            if (s.inspectorWidth !== undefined)
                inspectorOverlay.panelWidth = Math.max(240, Math.min(640, s.inspectorWidth))
            if (s.inspectorTab !== undefined)
                window.inspectorTab = Math.max(0, Math.min(2, s.inspectorTab))
            if (s.inspectorPinned !== undefined)
                window.inspectorPinned = !!s.inspectorPinned
            if (s.inspectorVisible !== undefined)
                window.inspectorVisible = !!s.inspectorVisible
            if (s.fontScale !== undefined)
                window.fontScale = Math.max(0.85, Math.min(1.6, s.fontScale))
            appController.uiFontScale = window.fontScale
            appController.galleryModel.headerHeight = Math.round(36 + 44 * window.fontScale)
            if (s.thumbnailCaptionMode !== undefined) {
                var cm = String(s.thumbnailCaptionMode)
                if (cm === "none" || cm === "datetime" || cm === "filename" || cm === "resolution" || cm === "filesize") {
                    window.thumbnailCaptionMode = cm
                }
            } else if (s.showCaptions !== undefined) {
                window.thumbnailCaptionMode = s.showCaptions ? "datetime" : "none"
            }
            if (s.showCollectionsScrollbar !== undefined)
                window.showCollectionsScrollbar = !!s.showCollectionsScrollbar
            if (s.thumbSize !== undefined)
                window.thumbZoomValue = Math.max(110, Math.min(320, s.thumbSize))
            if (s.lastCollectionId !== undefined && s.lastCollectionId > 0) {
                window.lastCollectionId = s.lastCollectionId
                window.pendingRestoreCollectionId = s.lastCollectionId
            }
            if (s.anchorCollectionId !== undefined && s.anchorCollectionId > 0) {
                window.pendingRestoreAnchor = {
                    collectionId: Number(s.anchorCollectionId),
                    mediaIndex: s.anchorMediaIndex !== undefined ? Number(s.anchorMediaIndex) : -1,
                    pixelOffset: s.anchorPixelOffset !== undefined ? Number(s.anchorPixelOffset) : 0
                }
            }
            if (s.lastSelectedMediaId !== undefined && s.lastSelectedMediaId > 0) {
                window.pendingRestoreMediaId = Number(s.lastSelectedMediaId)
            }
        }
        // Show the window once after geometry, pane widths, and UI settings are applied
        // so it never flashes at the default 1280x820 size/position first.
        if (startMaximized) {
            window.showMaximized()
        } else {
            window.show()
        }
        if (window.pendingRestoreCollectionId > 0 || window.pendingRestoreAnchor !== null || window.pendingRestoreMediaId > 0) {
            restoreSessionTimer.start()
        } else {
            Qt.callLater(function() {
                window.settingsReady = true
                galleryView.updateScrollMetrics()
            })
        }
        var watched = appController.watchedFolders
        if (!watched || watched.length === 0) {
            Qt.callLater(function() {
                folderManagerDialog.open()
            })
        }
    }

    function toggleInspector(tabIndex) {
        if (inspectorVisible && inspectorTab === tabIndex) {
            inspectorVisible = false
        } else {
            inspectorTab = tabIndex
            inspectorVisible = true
        }
    }

    function handleThumbnailClick(item, modifiers) {
        if (!window.settingsReady) {
            window.cancelPendingRestore()
        }
        var ctrl = (modifiers & Qt.ControlModifier) !== 0
        var shift = (modifiers & Qt.ShiftModifier) !== 0
        var nextIds = {}
        var nextList = []

        if (shift && lastSelectedItem) {
            if (ctrl) {
                for (var k in selectedIds) { nextIds[k] = true }
                nextList = selectedItemsList.slice()
            }
            var rangeItems = appController.galleryModel.itemsInRange(lastSelectedItem.id, item.id)
            for (var i = 0; i < rangeItems.length; ++i) {
                var rItem = rangeItems[i]
                if (!nextIds[rItem.id]) {
                    nextIds[rItem.id] = true
                    nextList.push(rItem)
                }
            }
        } else if (ctrl) {
            for (var k2 in selectedIds) { nextIds[k2] = true }
            nextList = selectedItemsList.slice()
            if (nextIds[item.id]) {
                delete nextIds[item.id]
                nextList = nextList.filter(function(x) { return x.id !== item.id })
            } else {
                nextIds[item.id] = true
                nextList.push(item)
            }
            lastSelectedItem = item
        } else {
            nextIds[item.id] = true
            nextList = [item]
            lastSelectedItem = item
        }

        selectedIds = nextIds
        selectedItemsList = nextList
        if (item && item.collectionId) {
            window.lastCollectionId = item.collectionId
        }
        window.scheduleSaveSettings()

        // Speculatively decompress the selected image in the background for instant viewing
        if (item && item.mediaType === 0) {
            appController.preloadMedia([item.fullPath])
        }
    }

    function launchGhostToTray(sourceItem, thumbUrl, rot) {
        if (!sourceItem) return
        var startPos = sourceItem.mapToItem(window.contentItem, 0, 0)
        var slotX = Math.max(4, Math.min(trayThumbStrip.contentWidth, trayThumbStrip.width - 38))
        var targetPos = trayThumbStrip.mapToItem(window.contentItem, slotX, 2)
        ghostFlyComponent.createObject(window.contentItem, {
            startX: startPos.x,
            startY: startPos.y,
            startSize: sourceItem.width,
            targetX: targetPos.x,
            targetY: targetPos.y,
            thumbUrl: thumbUrl,
            imgRotation: rot ? rot : 0
        })
    }

    Component {
        id: ghostFlyComponent
        Rectangle {
            id: ghost
            property real startX: 0
            property real startY: 0
            property real startSize: 160
            property real targetX: 16
            property real targetY: 760
            property string thumbUrl: ""
            property int imgRotation: 0

            x: startX
            y: startY
            width: startSize
            height: startSize
            z: 999
            radius: 6
            color: "#ffffff"
            border.color: "#2563eb"
            border.width: 2
            opacity: 0.94
            clip: true

            Image {
                anchors.fill: parent
                anchors.margins: 3
                source: ghost.thumbUrl
                fillMode: Image.PreserveAspectCrop
                rotation: ghost.imgRotation
            }

            SequentialAnimation {
                running: true
                // Stage 1: Lift up with subtle pop
                ParallelAnimation {
                    NumberAnimation { target: ghost; property: "y"; to: ghost.startY - 18; duration: 120; easing.type: Easing.OutQuad }
                    NumberAnimation { target: ghost; property: "scale"; from: 1.0; to: 1.12; duration: 120; easing.type: Easing.OutBack }
                }
                // Stage 2: Glide smoothly into bottom-left selection tray
                ParallelAnimation {
                    NumberAnimation { target: ghost; property: "x"; to: ghost.targetX; duration: 380; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: ghost; property: "y"; to: ghost.targetY; duration: 380; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: ghost; property: "width"; to: 34; duration: 380; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: ghost; property: "height"; to: 34; duration: 380; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: ghost; property: "scale"; to: 1.0; duration: 380; easing.type: Easing.InOutCubic }
                    NumberAnimation { target: ghost; property: "opacity"; to: 0.25; duration: 380; easing.type: Easing.InQuad }
                }
                ScriptAction { script: ghost.destroy() }
            }
        }
    }

    FolderManagerDialog { id: folderManagerDialog }

    AndroidImportDialog {
        id: androidImportDialog
        onRequestOpenFolderManager: folderManagerDialog.open()
    }

    ExportHtmlDialog {
        id: exportHtmlDialog
    }

    FolderDialog {
        id: exportFolderDialog
        property bool exportTray: true
        title: qsTr("Select Export Destination")
        onAccepted: {
            if (exportTray) {
                appController.exportSelectionToFolder(selectedFolder)
            } else {
                appController.exportItemsToFolder(window.selectedItemsList, selectedFolder)
            }
        }
    }

    Dialog {
        id: newAlbumDialog
        property bool linkTrayItems: false
        modal: true
        anchors.centerIn: parent
        width: 440
        padding: 0
        standardButtons: Dialog.NoButton
        onOpened: albumNameField.forceActiveFocus()
        onAccepted: {
            if (linkTrayItems) {
                appController.createAlbumFromSelection(albumNameField.text)
            } else {
                appController.createAlbum(albumNameField.text)
            }
            albumNameField.text = ""
            linkTrayItems = false
        }
        onRejected: {
            albumNameField.text = ""
            linkTrayItems = false
        }
        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }
        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: newAlbumLayout.implicitHeight

            ColumnLayout {
                id: newAlbumLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: "🖼"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        Label {
                            text: newAlbumDialog.linkTrayItems ? qsTr("Add Selection to New Album") : qsTr("Create New Album")
                            font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 10
                    Label {
                        text: newAlbumDialog.linkTrayItems
                              ? qsTr("Enter a name for the new album (tray items will be linked):")
                              : qsTr("Enter a name for the new album:")
                        wrapMode: Text.Wrap
                        font.bold: true
                        font.pixelSize: Math.round(12 * window.fontScale)
                        color: "#334155"
                        Layout.fillWidth: true
                    }
                    StyledTextField {
                        id: albumNameField
                        Layout.fillWidth: true
                        placeholderText: qsTr("e.g. Trip to London 2026")
                        onAccepted: if (text.trim().length > 0) newAlbumDialog.accept()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: newAlbumDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Create")
                            enabled: albumNameField.text.trim().length > 0
                            onClicked: newAlbumDialog.accept()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: renameCollectionDialog
        property var targetColId: 0
        property string targetColType: ""
        property string targetSourcePath: ""
        modal: true
        anchors.centerIn: parent
        width: 440
        padding: 0
        standardButtons: Dialog.NoButton
        onOpened: {
            renameField.selectAll()
            renameField.forceActiveFocus()
        }
        onAccepted: {
            appController.renameCollection(targetColId, targetColType, targetSourcePath, renameField.text)
            renameField.text = ""
        }
        onRejected: renameField.text = ""

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: renameColLayout.implicitHeight

            ColumnLayout {
                id: renameColLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: renameCollectionDialog.targetColType === "folder" ? "📁" : "🖼"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        Label {
                            text: renameCollectionDialog.targetColType === "folder" ? qsTr("Rename Folder") : qsTr("Rename Album")
                            font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 10
                    Label {
                        text: renameCollectionDialog.targetColType === "folder"
                              ? qsTr("New Folder Name")
                              : qsTr("New Album Name")
                        font.bold: true
                        font.pixelSize: Math.round(12 * window.fontScale)
                        color: "#334155"
                        Layout.fillWidth: true
                    }
                    StyledTextField {
                        id: renameField
                        Layout.fillWidth: true
                        placeholderText: qsTr("New name...")
                        onAccepted: if (text.trim().length > 0) renameCollectionDialog.accept()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: renameCollectionDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Rename")
                            enabled: renameField.text.trim().length > 0
                            onClicked: renameCollectionDialog.accept()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: setCollectionDateDialog
        property var targetColId: 0
        property string targetColType: ""
        property string targetColName: ""
        property bool targetHasCustomDate: false
        property real targetDisplayDateEpoch: 0
        property int selectedYear: 2025
        property int selectedMonth: 0
        property int selectedDay: 1
        property int viewYear: 2025
        property int viewMonth: 0

        readonly property var monthNames: [
            qsTr("January"), qsTr("February"), qsTr("March"), qsTr("April"),
            qsTr("May"), qsTr("June"), qsTr("July"), qsTr("August"),
            qsTr("September"), qsTr("October"), qsTr("November"), qsTr("December")
        ]
        readonly property var dayHeaders: [
            qsTr("Su"), qsTr("Mo"), qsTr("Tu"), qsTr("We"), qsTr("Th"), qsTr("Fr"), qsTr("Sa")
        ]

        function daysInMonth(year, month) {
            return new Date(year, month + 1, 0).getDate()
        }

        function firstWeekdayOfMonth(year, month) {
            return new Date(year, month, 1).getDay()
        }

        function formattedSelectedDate() {
            var mName = (selectedMonth >= 0 && selectedMonth < monthNames.length) ? monthNames[selectedMonth] : ""
            return selectedDay + " " + mName + " " + selectedYear
        }

        function stepMonth(delta) {
            var m = viewMonth + delta
            var y = viewYear
            while (m < 0) { m += 12; y -= 1 }
            while (m > 11) { m -= 12; y += 1 }
            if (y < 1900) { y = 1900; m = 0 }
            if (y > 2100) { y = 2100; m = 11 }
            viewYear = y
            viewMonth = m
            selectedYear = y
            selectedMonth = m
            selectedDay = Math.min(selectedDay, daysInMonth(selectedYear, selectedMonth))
        }

        function openForCollection(colId, colType, colName, hasCustomDate, displayDateEpoch) {
            targetColId = colId
            targetColType = colType || ""
            targetColName = colName || ""
            targetHasCustomDate = !!hasCustomDate
            targetDisplayDateEpoch = displayDateEpoch || 0

            var d = (targetHasCustomDate || targetDisplayDateEpoch > 0)
                    ? new Date(targetDisplayDateEpoch * 1000)
                    : new Date()
            if (isNaN(d.getTime())) {
                d = new Date()
            }
            selectedYear = Math.max(1900, Math.min(2100, d.getFullYear()))
            selectedMonth = d.getMonth()
            selectedDay = d.getDate()
            viewYear = selectedYear
            viewMonth = selectedMonth
            autoDateCheck.checked = !targetHasCustomDate
            open()
        }

        modal: true
        anchors.centerIn: parent
        width: 420
        padding: 0
        standardButtons: Dialog.NoButton

        onAccepted: {
            var clampedDay = Math.min(selectedDay, daysInMonth(selectedYear, selectedMonth))
            var epochSecs = Math.floor(new Date(selectedYear, selectedMonth, clampedDay, 12, 0, 0).getTime() / 1000)
            appController.setCollectionDate(targetColId, autoDateCheck.checked, epochSecs)
        }

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: setDateColLayout.implicitHeight

            ColumnLayout {
                id: setDateColLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 62
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: "📅"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: setCollectionDateDialog.targetColType === "folder"
                                      ? qsTr("Set Folder Date")
                                      : qsTr("Edit Album Date")
                                font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                                Layout.fillWidth: true
                            }
                            Label {
                                text: setCollectionDateDialog.targetColName
                                font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 12

                    CheckBox {
                        id: autoDateCheck
                        text: qsTr("Automatic (average date of items)")
                        checked: true
                        font.pixelSize: Math.round(13 * window.fontScale)
                        Layout.fillWidth: true
                    }

                    Rectangle {
                        id: datePickerCard
                        Layout.fillWidth: true
                        implicitHeight: calendarInnerLayout.implicitHeight + 24
                        radius: 8
                        color: "#ffffff"
                        border.color: "#cbd5e1"
                        border.width: 1
                        enabled: !autoDateCheck.checked
                        opacity: autoDateCheck.checked ? 0.45 : 1.0

                        ColumnLayout {
                            id: calendarInnerLayout
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                StyledButton {
                                    text: "◀"
                                    implicitWidth: 32
                                    implicitHeight: 34
                                    onClicked: setCollectionDateDialog.stepMonth(-1)
                                }

                                StyledComboBox {
                                    id: monthCombo
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    model: setCollectionDateDialog.monthNames
                                    currentIndex: setCollectionDateDialog.viewMonth
                                    onActivated: function(idx) {
                                        setCollectionDateDialog.viewMonth = idx
                                        setCollectionDateDialog.selectedMonth = idx
                                        setCollectionDateDialog.selectedYear = setCollectionDateDialog.viewYear
                                        setCollectionDateDialog.selectedDay = Math.min(
                                                    setCollectionDateDialog.selectedDay,
                                                    setCollectionDateDialog.daysInMonth(setCollectionDateDialog.selectedYear, idx))
                                    }
                                }

                                SpinBox {
                                    id: yearSpin
                                    from: 1900
                                    to: 2100
                                    editable: true
                                    implicitWidth: 108
                                    implicitHeight: 34
                                    value: setCollectionDateDialog.viewYear
                                    textFromValue: function(value, locale) { return String(value) }
                                    valueFromText: function(text, locale) {
                                        var parsed = parseInt(text.replace(/[^0-9]/g, ""), 10)
                                        return isNaN(parsed) ? setCollectionDateDialog.viewYear : parsed
                                    }
                                    onValueModified: {
                                        setCollectionDateDialog.viewYear = value
                                        setCollectionDateDialog.selectedYear = value
                                        setCollectionDateDialog.selectedMonth = setCollectionDateDialog.viewMonth
                                        setCollectionDateDialog.selectedDay = Math.min(
                                                    setCollectionDateDialog.selectedDay,
                                                    setCollectionDateDialog.daysInMonth(value, setCollectionDateDialog.selectedMonth))
                                    }
                                }

                                StyledButton {
                                    text: "▶"
                                    implicitWidth: 32
                                    implicitHeight: 34
                                    onClicked: setCollectionDateDialog.stepMonth(1)
                                }
                            }

                            Grid {
                                Layout.fillWidth: true
                                columns: 7
                                rowSpacing: 2
                                columnSpacing: 2

                                Repeater {
                                    model: setCollectionDateDialog.dayHeaders
                                    Label {
                                        width: Math.floor((calendarInnerLayout.width - 12) / 7)
                                        height: 22
                                        text: modelData
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        font.bold: true
                                        color: "#64748b"
                                    }
                                }

                                Repeater {
                                    model: 42
                                    Rectangle {
                                        readonly property int firstDow: setCollectionDateDialog.firstWeekdayOfMonth(
                                                                            setCollectionDateDialog.viewYear,
                                                                            setCollectionDateDialog.viewMonth)
                                        readonly property int totalDays: setCollectionDateDialog.daysInMonth(
                                                                             setCollectionDateDialog.viewYear,
                                                                             setCollectionDateDialog.viewMonth)
                                        readonly property int dayNum: index - firstDow + 1
                                        readonly property bool inMonth: dayNum >= 1 && dayNum <= totalDays
                                        readonly property bool isSelected: inMonth
                                                                           && setCollectionDateDialog.viewYear === setCollectionDateDialog.selectedYear
                                                                           && setCollectionDateDialog.viewMonth === setCollectionDateDialog.selectedMonth
                                                                           && dayNum === setCollectionDateDialog.selectedDay

                                        width: Math.floor((calendarInnerLayout.width - 12) / 7)
                                        height: 30
                                        radius: 6
                                        color: isSelected
                                               ? "#2563eb"
                                               : (inMonth && dayMouse.containsMouse ? "#eff6ff" : "transparent")
                                        border.color: isSelected ? "#1d4ed8" : "transparent"
                                        border.width: isSelected ? 1 : 0

                                        Label {
                                            anchors.centerIn: parent
                                            visible: parent.inMonth
                                            text: parent.inMonth ? String(parent.dayNum) : ""
                                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                                            font.bold: parent.isSelected
                                            color: parent.isSelected ? "#ffffff" : "#0f172a"
                                        }

                                        MouseArea {
                                            id: dayMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            enabled: parent.inMonth && datePickerCard.enabled
                                            cursorShape: parent.inMonth ? Qt.PointingHandCursor : Qt.ArrowCursor
                                            onClicked: {
                                                setCollectionDateDialog.selectedYear = setCollectionDateDialog.viewYear
                                                setCollectionDateDialog.selectedMonth = setCollectionDateDialog.viewMonth
                                                setCollectionDateDialog.selectedDay = parent.dayNum
                                            }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                height: 1
                                color: "#e2e8f0"
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    text: qsTr("Selected: ") + setCollectionDateDialog.formattedSelectedDate()
                                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                                    font.bold: true
                                    color: "#334155"
                                    Layout.fillWidth: true
                                }
                                StyledButton {
                                    text: qsTr("Today")
                                    implicitHeight: 28
                                    onClicked: {
                                        var now = new Date()
                                        setCollectionDateDialog.selectedYear = now.getFullYear()
                                        setCollectionDateDialog.selectedMonth = now.getMonth()
                                        setCollectionDateDialog.selectedDay = now.getDate()
                                        setCollectionDateDialog.viewYear = now.getFullYear()
                                        setCollectionDateDialog.viewMonth = now.getMonth()
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: setCollectionDateDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Save")
                            onClicked: setCollectionDateDialog.accept()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: editDescriptionDialog
        property var targetColId: 0
        property string targetColType: ""
        property string targetColName: ""

        function openForCollection(colId, colType, colName, currentDesc) {
            targetColId = colId
            targetColType = colType || ""
            targetColName = colName || ""
            descriptionField.text = (currentDesc || "").replace(/[\r\n]+/g, " ").slice(0, 256)
            open()
        }

        modal: true
        anchors.centerIn: parent
        width: 480
        padding: 0
        standardButtons: Dialog.NoButton
        onOpened: {
            descriptionField.forceActiveFocus()
            descriptionField.cursorPosition = descriptionField.text.length
        }
        onAccepted: {
            appController.updateCollectionDescription(targetColId, descriptionField.text)
            descriptionField.text = ""
        }
        onRejected: descriptionField.text = ""

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: editDescColLayout.implicitHeight

            ColumnLayout {
                id: editDescColLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 62
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: "📝"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: editDescriptionDialog.targetColType === "folder"
                                      ? qsTr("Edit Folder Description")
                                      : qsTr("Edit Album Description")
                                font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                                Layout.fillWidth: true
                            }
                            Label {
                                text: editDescriptionDialog.targetColName
                                font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 8

                    Label {
                        text: qsTr("Short summary (displayed in the gallery header and email)")
                        font.bold: true
                        font.pixelSize: Math.round(12 * window.fontScale)
                        color: "#334155"
                        Layout.fillWidth: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 92
                        radius: 6
                        color: "#ffffff"
                        border.color: descriptionField.activeFocus ? "#2563eb" : "#cbd5e1"
                        border.width: descriptionField.activeFocus ? 1.5 : 1

                        ScrollView {
                            anchors.fill: parent
                            anchors.margins: 4
                            clip: true

                            TextArea {
                                id: descriptionField
                                placeholderText: qsTr("Enter a short description (optional)...")
                                placeholderTextColor: "#94a3b8"
                                color: "#0f172a"
                                font.pixelSize: Math.round(13 * appController.uiFontScale)
                                wrapMode: TextEdit.Wrap
                                selectByMouse: true
                                background: null
                                onTextChanged: {
                                    var sanitized = text.replace(/[\r\n]+/g, " ")
                                    if (sanitized.length > 256) {
                                        sanitized = sanitized.slice(0, 256)
                                    }
                                    if (sanitized !== text) {
                                        var pos = Math.min(cursorPosition, sanitized.length)
                                        text = sanitized
                                        cursorPosition = pos
                                    }
                                }
                                Keys.onReturnPressed: function(event) {
                                    event.accepted = true
                                    editDescriptionDialog.accept()
                                }
                                Keys.onEnterPressed: function(event) {
                                    event.accepted = true
                                    editDescriptionDialog.accept()
                                }
                            }
                        }
                    }

                    Label {
                        text: descriptionField.text.length + " / 256"
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: descriptionField.text.length >= 240 ? "#b45309" : "#64748b"
                        Layout.alignment: Qt.AlignRight
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: editDescriptionDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Save")
                            onClicked: editDescriptionDialog.accept()
                        }
                    }
                }
            }
        }
    }

    HelpGuideDialog {
        id: helpGuideDialog
    }

    LicensesDialog {
        id: licensesDialog
    }

    Dialog {
        id: aboutDialog
        modal: true
        anchors.centerIn: parent
        width: 500
        padding: 0
        standardButtons: Dialog.NoButton
        property var memStats: ({})
        onOpened: memStats = appController.getMemoryStats()

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: aboutLayout.implicitHeight

            ColumnLayout {
                id: aboutLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 82
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 20
                        anchors.rightMargin: 20
                        spacing: 14

                        Image {
                            source: "qrc:/resources/luminaphoto.png"
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3

                            Label {
                                text: qsTr("Picasa 4 (ever)")
                                font.bold: true
                                font.pixelSize: Math.round(18 * appController.uiFontScale)
                                color: "#0f172a"
                            }

                            Label {
                                text: qsTr("Fast, non-destructive photo and video library manager inspired by Google Picasa.")
                                wrapMode: Text.Wrap
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#64748b"
                                Layout.fillWidth: true
                            }
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 12

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: aboutGrid.implicitHeight + 24
                        color: "#ffffff"
                        border.color: "#e2e8f0"
                        border.width: 1
                        radius: 8

                        GridLayout {
                            id: aboutGrid
                            anchors.fill: parent
                            anchors.margins: 12
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 8

                            Label { text: qsTr("Built:"); font.bold: true; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#475569" }
                            Label { text: appBuildTimestamp; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                            Label { text: qsTr("Process RAM:"); font.bold: true; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#475569" }
                            Label { text: aboutDialog.memStats.processRam || ""; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                            Label { text: qsTr("Thumbnail Cache:"); font.bold: true; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#475569" }
                            Label { text: aboutDialog.memStats.thumbCache || ""; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                            Label { text: qsTr("Edit Image Cache:"); font.bold: true; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#475569" }
                            Label { text: aboutDialog.memStats.editCache || ""; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        StyledButton {
                            text: qsTr("Open GitHub Repo")
                            onClicked: appController.openExternalUrl("https://github.com/mrcodetastic/Picasa4-eva")
                        }
                        StyledButton {
                            text: qsTr("Open Database Folder")
                            onClicked: appController.openDatabaseFolder()
                        }
                        StyledButton {
                            text: qsTr("Vacuum Thumbcache")
                            onClicked: {
                                vacuumStatusLabel.text = appController.vacuumThumbCache()
                                aboutDialog.memStats = appController.getMemoryStats()
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    Label {
                        id: vacuumStatusLabel
                        visible: text.length > 0
                        text: ""
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: "#475569"
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        Item { Layout.fillWidth: true }
                        StyledButton { variant: "primary"; text: qsTr("Close"); onClicked: aboutDialog.close() }
                    }
                }
            }
        }
    }

    Shortcut {
        sequence: "PgDown"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
        onActivated: galleryView.jumpToNextCollection()
    }

    Shortcut {
        sequence: "PgUp"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
        onActivated: galleryView.jumpToPrevCollection()
    }

    Shortcut {
        sequence: "Escape"
        context: Qt.WindowShortcut
        enabled: galleryView.autoscrollActive
                 || (!editOverlay.visible && !searchBox.activeFocus
                     && !newAlbumDialog.opened && !renameCollectionDialog.opened
                     && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                     && !folderManagerDialog.opened && !androidImportDialog.opened
                     && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                     && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                     && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                     && (mapOverlay.visible || window.selectedItemsList.length > 0))
        onActivated: {
            if (galleryView.autoscrollActive) {
                galleryView.stopAutoscroll()
            } else if (mapOverlay.visible) {
                if (mapOverlay.hasOpenFilmstrip) {
                    mapOverlay.dismissFilmstrip()
                } else {
                    mapOverlay.close()
                }
            } else {
                window.selectedIds = ({})
                window.selectedItemsList = []
                window.lastSelectedItem = null
            }
        }
    }

    Shortcut {
        sequence: "Ctrl+D"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && window.selectedItemsList.length > 0
        onActivated: {
            var items = window.selectedItemsList.slice()
            window.selectedIds = ({})
            window.selectedItemsList = []
            window.lastSelectedItem = null
            appController.deleteItemsFromDisk(items)
        }
    }

    Shortcut {
        sequence: "Ctrl+M"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && window.selectedItemsList.length > 0
        onActivated: moveToFolderDialog.openForMove(window.selectedItemsList, false)
    }

    Shortcut {
        sequence: "Ctrl+Shift+M"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && window.selectedItemsList.length > 0
        onActivated: moveToFolderDialog.openForMove(window.selectedItemsList, true)
    }

    Shortcut {
        sequence: "Shift+M"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && window.selectedItemsList.length > 0
                 && appController.lastMoveDestFolder.length > 0
        onActivated: {
            var ids = []
            for (var i = 0; i < window.selectedItemsList.length; ++i) {
                ids.push(window.selectedItemsList[i].id)
            }
            var res = appController.moveMediaToFolder(ids, appController.lastMoveDestFolder, false)
            if (res && (res.moved > 0 || res.queued > 0)) {
                window.selectedIds = ({})
                window.selectedItemsList = []
            }
        }
    }

    Shortcut {
        sequence: "Ctrl+Z"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && appController.canUndoMove
        onActivated: appController.undoLastMove()
    }

    Shortcut {
        sequence: "Ctrl+A"
        context: Qt.WindowShortcut
        enabled: !editOverlay.visible && !mapOverlay.visible && !searchBox.activeFocus
                 && !newAlbumDialog.opened && !renameCollectionDialog.opened
                 && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                 && !folderManagerDialog.opened && !androidImportDialog.opened
                 && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                 && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                 && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                 && !exportHtmlDialog.opened
        onActivated: {
            var colId = window.lastCollectionId > 0
                        ? window.lastCollectionId
                        : appController.galleryModel.collectionIdAtY(appController.galleryModel.scrollY)
            if (colId <= 0) return
            var items = appController.galleryModel.itemsForCollection(colId)
            if (!items || items.length === 0) return
            var map = {}
            var list = []
            for (var i = 0; i < items.length; ++i) {
                map[items[i].id] = true
                list.push(items[i])
            }
            window.selectedIds = map
            window.selectedItemsList = list
            window.lastSelectedItem = list[list.length - 1]
            window.lastCollectionId = colId
        }
    }

    menuBar: MenuBar {
        Menu {
            title: qsTr("&File")
            width: implicitWidth + 25
            Action { text: qsTr("New Album..."); shortcut: "Ctrl+N"; onTriggered: newAlbumDialog.open() }
            Action { text: qsTr("Add Folder to Library..."); onTriggered: folderManagerDialog.open() }
            MenuSeparator {}
            Action {
                text: qsTr("Export Selection Tray...")
                shortcut: "Ctrl+Shift+S"
                enabled: appController.selectionTray.length > 0
                onTriggered: {
                    exportFolderDialog.exportTray = true
                    exportFolderDialog.open()
                }
            }
            Action {
                text: qsTr("Email Selection Tray")
                enabled: appController.selectionTray.length > 0
                onTriggered: appController.emailSelection()
            }
            MenuSeparator {}
            Action {
                text: qsTr("Export Selected...")
                enabled: window.selectedItemsList.length > 0
                onTriggered: {
                    exportFolderDialog.exportTray = false
                    exportFolderDialog.open()
                }
            }
            Action {
                text: qsTr("Email Selected")
                enabled: window.selectedItemsList.length > 0
                onTriggered: appController.emailItems(window.selectedItemsList)
            }
            MenuSeparator {}
            Action { text: qsTr("Exit"); onTriggered: Qt.quit() }
        }
        Menu {
            title: qsTr("&View")
            Action { text: qsTr("Small Thumbnails"); shortcut: "Ctrl+1"; onTriggered: window.thumbZoomValue = 130 }
            Action { text: qsTr("Normal Thumbnails"); shortcut: "Ctrl+2"; onTriggered: window.thumbZoomValue = 180 }
            Action {
                text: qsTr("Edit View")
                shortcut: "Ctrl+3"
                enabled: !!window.activeMediaItem
                onTriggered: if (window.activeMediaItem) editOverlay.openItem(window.activeMediaItem)
            }
            Action {
                text: qsTr("Map View")
                shortcut: "Ctrl+4"
                onTriggered: {
                    if (editOverlay.visible) {
                        editOverlay.visible = false
                        if (!mapOverlay.visible) {
                            var colInfoE = window.lastCollectionId > 0
                                ? appController.collectionModel.collectionInfo(window.lastCollectionId)
                                : null
                            if (colInfoE && colInfoE.id > 0) {
                                mapOverlay.collectionId = colInfoE.id
                                mapOverlay.collectionType = colInfoE.type || "folder"
                                mapOverlay.collectionName = colInfoE.name || ""
                            }
                            mapOverlay.openAll()
                        }
                    } else if (!mapOverlay.visible) {
                        var colInfo = window.lastCollectionId > 0
                            ? appController.collectionModel.collectionInfo(window.lastCollectionId)
                            : null
                        if (colInfo && colInfo.id > 0) {
                            mapOverlay.collectionId = colInfo.id
                            mapOverlay.collectionType = colInfo.type || "folder"
                            mapOverlay.collectionName = colInfo.name || ""
                        }
                        mapOverlay.openAll()
                    }
                }
            }
            MenuSeparator {}
            Action {
                text: qsTr("Properties")
                checkable: true
                checked: window.inspectorVisible && window.inspectorTab === 0
                onTriggered: window.toggleInspector(0)
            }
            Action {
                text: qsTr("Location")
                checkable: true
                checked: window.inspectorVisible && window.inspectorTab === 1
                onTriggered: window.toggleInspector(1)
            }
            Action {
                text: qsTr("People")
                checkable: true
                checked: window.inspectorVisible && window.inspectorTab === 2
                onTriggered: window.toggleInspector(2)
            }
            MenuSeparator {}
            Menu {
                title: qsTr("Thumbnail Caption")
                Action {
                    text: qsTr("None")
                    checkable: true
                    checked: window.thumbnailCaptionMode === "none"
                    onTriggered: window.thumbnailCaptionMode = "none"
                }
                Action {
                    text: qsTr("Date and Time")
                    checkable: true
                    checked: window.thumbnailCaptionMode === "datetime"
                    onTriggered: window.thumbnailCaptionMode = "datetime"
                }
                Action {
                    text: qsTr("Filename")
                    checkable: true
                    checked: window.thumbnailCaptionMode === "filename"
                    onTriggered: window.thumbnailCaptionMode = "filename"
                }
                Action {
                    text: qsTr("Resolution")
                    checkable: true
                    checked: window.thumbnailCaptionMode === "resolution"
                    onTriggered: window.thumbnailCaptionMode = "resolution"
                }
                Action {
                    text: qsTr("File Size")
                    checkable: true
                    checked: window.thumbnailCaptionMode === "filesize"
                    onTriggered: window.thumbnailCaptionMode = "filesize"
                }
            }
            Action {
                text: qsTr("Show Hidden")
                checkable: true
                checked: appController.showHidden
                onTriggered: appController.showHidden = checked
            }
            MenuSeparator {}
            Menu {
                title: qsTr("Sort Collections")
                Action {
                    text: qsTr("Sort by Date")
                    checkable: true
                    checked: appController.collectionSortMode === 0
                    onTriggered: appController.collectionSortMode = 0
                }
                Action {
                    text: qsTr("Sort by Recent Changes")
                    checkable: true
                    checked: appController.collectionSortMode === 1
                    onTriggered: appController.collectionSortMode = 1
                }
                Action {
                    text: qsTr("Sort by Size")
                    checkable: true
                    checked: appController.collectionSortMode === 2
                    onTriggered: appController.collectionSortMode = 2
                }
                Action {
                    text: qsTr("Sort by Name")
                    checkable: true
                    checked: appController.collectionSortMode === 3
                    onTriggered: appController.collectionSortMode = 3
                }
                MenuSeparator {}
                Action {
                    text: qsTr("Reverse Sort")
                    checkable: true
                    checked: appController.collectionSortReversed
                    onTriggered: appController.collectionSortReversed = checked
                }
                Action {
                    text: qsTr("Group by Year")
                    checkable: true
                    checked: appController.groupByYear
                    onTriggered: appController.groupByYear = checked
                }
            }
            Menu {
                title: qsTr("Sort Thumbnails")
                Action {
                    text: qsTr("Sort by Date")
                    checkable: true
                    checked: appController.mediaSortMode === 0
                    onTriggered: appController.mediaSortMode = 0
                }
                Action {
                    text: qsTr("Sort by Recent Changes")
                    checkable: true
                    checked: appController.mediaSortMode === 1
                    onTriggered: appController.mediaSortMode = 1
                }
                Action {
                    text: qsTr("Sort by Size")
                    checkable: true
                    checked: appController.mediaSortMode === 2
                    onTriggered: appController.mediaSortMode = 2
                }
                Action {
                    text: qsTr("Sort by Name")
                    checkable: true
                    checked: appController.mediaSortMode === 3
                    onTriggered: appController.mediaSortMode = 3
                }
                MenuSeparator {}
                Action {
                    text: qsTr("Reverse Sort")
                    checkable: true
                    checked: appController.mediaSortReversed
                    onTriggered: appController.mediaSortReversed = checked
                }
            }
            MenuSeparator {}
            Action {
                text: qsTr("Collections Scrollbar")
                checkable: true
                checked: window.showCollectionsScrollbar
                onTriggered: window.showCollectionsScrollbar = checked
            }
            Menu {
                title: qsTr("Interface Font Size")
                Action {
                    text: qsTr("Increase Font Size")
                    shortcut: "Ctrl++"
                    onTriggered: window.fontScale = Math.min(1.6, Math.round((window.fontScale + 0.15) * 100) / 100)
                }
                Action {
                    text: qsTr("Decrease Font Size")
                    shortcut: "Ctrl+-"
                    onTriggered: window.fontScale = Math.max(0.85, Math.round((window.fontScale - 0.15) * 100) / 100)
                }
                MenuSeparator {}
                Action {
                    text: qsTr("Normal (100%)")
                    checkable: true
                    checked: Math.abs(window.fontScale - 1.0) < 0.02
                    onTriggered: window.fontScale = 1.0
                }
                Action {
                    text: qsTr("Medium (115%)")
                    checkable: true
                    checked: Math.abs(window.fontScale - 1.15) < 0.02
                    onTriggered: window.fontScale = 1.15
                }
                Action {
                    text: qsTr("Large (130%)")
                    checkable: true
                    checked: Math.abs(window.fontScale - 1.3) < 0.02
                    onTriggered: window.fontScale = 1.3
                }
                Action {
                    text: qsTr("Extra Large (150%)")
                    checkable: true
                    checked: Math.abs(window.fontScale - 1.5) < 0.02
                    onTriggered: window.fontScale = 1.5
                }
            }
        }
        Menu {
            id: toolsMenu
            title: qsTr("&Tools")
            width: implicitWidth + 25
            property var selectedFolder: null

            onAboutToShow: {
                var info = window.lastCollectionId > 0
                    ? appController.collectionModel.collectionInfo(window.lastCollectionId)
                    : null
                if (info && info.type === "folder" && info.sourcePath && info.sourcePath.length > 0 && info.itemCount > 0) {
                    selectedFolder = info
                } else {
                    selectedFolder = null
                }
            }

            Action { text: qsTr("Folder Manager"); onTriggered: folderManagerDialog.open() }
            Action { text: qsTr("Import from Android..."); onTriggered: androidImportDialog.open() }
            Action {
                text: qsTr("Export to HTML File...")
                onTriggered: exportHtmlDialog.openForCollection(window.lastCollectionId)
            }
            Action {
                text: qsTr("Split Selected Folder by Date...")
                enabled: toolsMenu.selectedFolder !== null
                onTriggered: {
                    if (toolsMenu.selectedFolder) {
                        organizeByDateDialog.openForFolder(toolsMenu.selectedFolder.id,
                                                           toolsMenu.selectedFolder.name,
                                                           toolsMenu.selectedFolder.sourcePath)
                    }
                }
            }
            Action { text: qsTr("Rescan All Folders"); onTriggered: appController.rescanAll() }
            MenuSeparator {}
            Action {
                text: qsTr("Create Album from Tray...")
                enabled: appController.selectionTray.length > 0
                onTriggered: {
                    newAlbumDialog.linkTrayItems = true
                    newAlbumDialog.open()
                }
            }
            Action {
                text: qsTr("Create Collage from Tray...")
                enabled: appController.selectionTray.length > 0
                onTriggered: collageOverlay.openFromTray()
            }
        }
        Menu {
            title: qsTr("&About")
            Action { text: qsTr("Help Guide"); shortcut: "F1"; onTriggered: helpGuideDialog.open() }
            MenuSeparator {}
            Action {
                text: qsTr("GitHub Repository")
                onTriggered: appController.openExternalUrl("https://github.com/mrcodetastic/Picasa4-eva")
            }
            Action { text: qsTr("Licenses"); onTriggered: licensesDialog.open() }
            MenuSeparator {}
            Action { text: qsTr("About Picasa 4 (ever)"); onTriggered: aboutDialog.open() }
        }
    }

    // Top Toolbar (Selection Tray + Quick Filters + Search)
    header: ToolBar {
        height: 52
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_E && !event.modifiers) {
                window.eKeyPressed = true
            }
        }
        Keys.onReleased: function(event) {
            if (event.key === Qt.Key_E) {
                window.eKeyPressed = false
            }
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 5
            anchors.rightMargin: 10
            spacing: 8

            // Wide scrollable selection tray container (fills top-left whitespace)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                color: "#ffffff"
                border.color: "#cbd5e1"
                border.width: 1
                radius: 4
                clip: true

                Label {
                    visible: appController.selectionTray.length === 0
                    anchors.centerIn: parent
                    text: qsTr("Selection Tray - hover over a thumbnail and click + Add")
                    color: "#94a3b8"
                    font: searchBox.font
                    elide: Text.ElideRight
                    width: parent.width - 16
                    horizontalAlignment: Text.AlignHCenter
                }

                ListView {
                    id: trayThumbStrip
                    anchors.fill: parent
                    anchors.margins: 3
                    orientation: ListView.Horizontal
                    spacing: 4
                    clip: true
                    model: appController.selectionTray

                    delegate: Rectangle {
                        id: trayDelegate
                        readonly property bool itemHovered: trayItemArea.containsMouse || trayRemoveArea.containsMouse
                        width: 34
                        height: 34
                        radius: 2
                        color: "#e2e8f0"
                        border.color: trayRemoveArea.containsMouse ? "#ef4444" : (itemHovered ? "#2563eb" : "#cbd5e1")
                        border.width: itemHovered ? 1.5 : 1
                        clip: true

                        onItemHoveredChanged: {
                            if (itemHovered) {
                                trayHoverCallout.showFor(trayDelegate, modelData)
                            } else {
                                trayHoverCallout.hideFor(modelData.id)
                            }
                        }

                        Image {
                            anchors.fill: parent
                            anchors.margins: 1
                            source: modelData.thumbUrl
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            rotation: modelData.rotation ? modelData.rotation : 0
                        }

                        MouseArea {
                            id: trayItemArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                window.handleThumbnailClick(modelData, 0)
                                galleryView.ensureMediaVisible(modelData.id)
                                if (modelData.collectionId && modelData.collectionId > 0) {
                                    collectionList.ensureCollectionVisible(modelData.collectionId)
                                }
                            }
                        }

                        Rectangle {
                            visible: trayDelegate.itemHovered
                            width: 14
                            height: 14
                            radius: 7
                            color: trayRemoveArea.containsMouse ? "#b91c1c" : "#dc2626"
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 1
                            z: 2

                            Label {
                                anchors.centerIn: parent
                                text: "×"
                                color: "#ffffff"
                                font.pixelSize: Math.round(10 * appController.uiFontScale)
                                font.bold: true
                            }

                            MouseArea {
                                id: trayRemoveArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    mouse.accepted = true
                                    trayHoverCallout.hideFor(modelData.id)
                                    appController.removeFromTray(modelData.id)
                                }
                            }
                        }
                    }
                }
            }

            Label {
                visible: appController.selectionTray.length > 0
                text: appController.selectionTray.length + qsTr(" in tray")
                font.bold: true
                color: "#334155"
            }

            Button {
                Layout.preferredHeight: 40
                leftPadding: 12
                rightPadding: 12
                text: qsTr("✉ Email Tray")
                enabled: appController.selectionTray.length > 0
                onClicked: appController.emailSelection()
            }

            Button {
                id: addToAlbumBtn
                Layout.preferredHeight: 40
                leftPadding: 12
                rightPadding: 12
                text: qsTr("Add Tray to Album ▾")
                enabled: appController.selectionTray.length > 0
                onClicked: trayAlbumMenu.popup(addToAlbumBtn, 0, addToAlbumBtn.height)

                Menu {
                    id: trayAlbumMenu
                    Instantiator {
                        model: appController.albums
                        delegate: MenuItem {
                            text: modelData.name + " (" + modelData.itemCount + ")"
                            onTriggered: appController.addTrayToAlbum(modelData.id)
                        }
                        onObjectAdded: function(index, object) { trayAlbumMenu.insertItem(index, object) }
                        onObjectRemoved: function(index, object) { trayAlbumMenu.removeItem(object) }
                    }
                    MenuSeparator { visible: appController.albums.length > 0 }
                    MenuItem {
                        text: qsTr("New Album from Tray...")
                        onTriggered: {
                            newAlbumDialog.linkTrayItems = true
                            newAlbumDialog.open()
                        }
                    }
                }
            }

            Button {
                Layout.preferredHeight: 40
                leftPadding: 12
                rightPadding: 12
                text: qsTr("Clear Tray")
                enabled: appController.selectionTray.length > 0
                onClicked: appController.clearTray()
            }

            ToolSeparator {}

            // Quick Filter Buttons (to the left of Search)
            ToolButton {
                id: videosFilterBtn
                text: qsTr("🎬 Videos")
                ToolTip.text: qsTr("Show videos only")
                ToolTip.visible: hovered
                checkable: true
                checked: appController.videosOnly
                activeFocusOnTab: true
                KeyNavigation.tab: starredFilterBtn
                KeyNavigation.backtab: galleryView
                Keys.onReturnPressed: toggle()
                Keys.onEnterPressed: toggle()
                onToggled: appController.videosOnly = checked
                background: Rectangle {
                    radius: 6
                    color: videosFilterBtn.checked ? "#dbeafe" : (videosFilterBtn.hovered ? "#e2e8f0" : "transparent")
                    border.width: 0
                }
            }
            ToolButton {
                id: starredFilterBtn
                text: appController.starredOnly ? qsTr("★ Starred") : qsTr("☆ Starred")
                ToolTip.text: qsTr("Show starred media only")
                ToolTip.visible: hovered
                checkable: true
                checked: appController.starredOnly
                activeFocusOnTab: true
                KeyNavigation.tab: searchBox
                KeyNavigation.backtab: videosFilterBtn
                Keys.onReturnPressed: toggle()
                Keys.onEnterPressed: toggle()
                onToggled: appController.starredOnly = checked
                background: Rectangle {
                    radius: 6
                    color: starredFilterBtn.checked ? "#dbeafe" : (starredFilterBtn.hovered ? "#e2e8f0" : "transparent")
                    border.width: 0
                }
            }
            ToolButton {
                id: locationFilterBtn
                text: qsTr("📍 Location")
                ToolTip.text: qsTr("Show media with embedded location only")
                ToolTip.visible: hovered
                checkable: true
                checked: appController.geotaggedOnly
                activeFocusOnTab: false
                onToggled: appController.geotaggedOnly = checked
                background: Rectangle {
                    radius: 6
                    color: locationFilterBtn.checked ? "#dbeafe" : (locationFilterBtn.hovered ? "#e2e8f0" : "transparent")
                    border.width: 0
                }
            }
            ToolButton {
                id: mapViewToggleBtn
                text: qsTr("🗺 Map")
                ToolTip.text: qsTr("Open interactive photo Map View (Ctrl+4)")
                ToolTip.visible: hovered
                checkable: true
                checked: mapOverlay.visible && !editOverlay.visible
                activeFocusOnTab: false
                onClicked: {
                    if (editOverlay.visible) {
                        editOverlay.visible = false
                        if (!mapOverlay.visible) {
                            var colInfoE = window.lastCollectionId > 0
                                ? appController.collectionModel.collectionInfo(window.lastCollectionId)
                                : null
                            if (colInfoE && colInfoE.id > 0) {
                                mapOverlay.collectionId = colInfoE.id
                                mapOverlay.collectionType = colInfoE.type || "folder"
                                mapOverlay.collectionName = colInfoE.name || ""
                            }
                            mapOverlay.openAll()
                        }
                    } else if (mapOverlay.visible) {
                        mapOverlay.close()
                    } else {
                        var colInfo = window.lastCollectionId > 0
                            ? appController.collectionModel.collectionInfo(window.lastCollectionId)
                            : null
                        if (colInfo && colInfo.id > 0) {
                            mapOverlay.collectionId = colInfo.id
                            mapOverlay.collectionType = colInfo.type || "folder"
                            mapOverlay.collectionName = colInfo.name || ""
                        }
                        mapOverlay.openAll()
                    }
                }
                background: Rectangle {
                    radius: 6
                    color: mapViewToggleBtn.checked ? "#dbeafe" : (mapViewToggleBtn.hovered ? "#e2e8f0" : "transparent")
                    border.width: 0
                }
            }

            ToolSeparator {}

            TextField {
                id: searchBox
                placeholderText: qsTr("Search (Enter or 5+ chars)...")
                Layout.preferredWidth: 280
                Layout.preferredHeight: 32
                leftPadding: 30
                rightPadding: 28
                topPadding: 5
                bottomPadding: 5
                verticalAlignment: TextInput.AlignVCenter
                activeFocusOnTab: true
                KeyNavigation.tab: collectionList
                KeyNavigation.backtab: starredFilterBtn
                background: Rectangle {
                    radius: 16
                    color: "#ffffff"
                    border.color: searchBox.activeFocus ? "#2563eb" : "#cbd5e1"
                    border.width: searchBox.activeFocus ? 1.5 : 1
                }
                Label {
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: "🔍"
                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                    color: "#64748b"
                }
                ToolButton {
                    visible: searchBox.text.length > 0
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    width: 22
                    height: 22
                    text: "×"
                    font.bold: true
                    activeFocusOnTab: false
                    onClicked: {
                        searchDebounceTimer.stop()
                        searchBox.text = ""
                        appController.searchFilter = ""
                    }
                }
                Timer {
                    id: searchDebounceTimer
                    interval: 350
                    repeat: false
                    onTriggered: appController.searchFilter = searchBox.text
                }
                onAccepted: {
                    searchDebounceTimer.stop()
                    appController.searchFilter = text
                }
                onTextChanged: {
                    var trimmed = text.trim()
                    if (trimmed.length === 0) {
                        searchDebounceTimer.stop()
                        if (appController.searchFilter.length > 0) {
                            appController.searchFilter = ""
                        }
                    } else if (trimmed.length >= 5) {
                        searchDebounceTimer.restart()
                    } else {
                        searchDebounceTimer.stop()
                    }
                }
            }
        }
    }

    // Main SplitView (Left Collections, Right Virtualized Gallery)
    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_E && !event.modifiers) {
                window.eKeyPressed = true
            }
        }
        Keys.onReleased: function(event) {
            if (event.key === Qt.Key_E) {
                window.eKeyPressed = false
            }
        }

        // Left Pane: Collections
        Rectangle {
            id: leftPane
            SplitView.preferredWidth: 265
            SplitView.minimumWidth: 190
            color: "#f1f4f9"
            onWidthChanged: window.scheduleSaveSettings()

            ListView {
                id: collectionList
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: window.showCollectionsScrollbar ? collectionScrollBar.left : parent.right
                clip: true
                model: appController.collectionModel
                activeFocusOnTab: true
                KeyNavigation.backtab: searchBox

                onActiveFocusChanged: {
                    if (activeFocus) {
                        var idx = window.lastCollectionId > 0
                                  ? appController.collectionModel.rowIndexForCollection(window.lastCollectionId)
                                  : -1
                        if (idx < 0) {
                            var firstId = appController.collectionModel.firstCollectionId()
                            if (firstId > 0) {
                                if (!window.settingsReady) {
                                    window.cancelPendingRestore()
                                }
                                window.lastCollectionId = firstId
                                window.scheduleSaveSettings()
                                ensureCollectionVisible(firstId)
                                galleryView.scrollToCollection(firstId)
                            }
                        } else {
                            ensureCollectionVisible(window.lastCollectionId)
                        }
                    }
                }

                function stepCollection(delta) {
                    if (!window.settingsReady) {
                        window.cancelPendingRestore()
                    }
                    editOverlay.visible = false
                    var nextId = appController.collectionModel.adjacentCollectionId(window.lastCollectionId, delta)
                    if (nextId > 0) {
                        window.lastCollectionId = nextId
                        window.scheduleSaveSettings()
                        ensureCollectionVisible(nextId)
                        galleryView.scrollToCollection(nextId)
                    }
                }

                Keys.onUpPressed: function(event) {
                    stepCollection(-1)
                    event.accepted = true
                }
                Keys.onDownPressed: function(event) {
                    stepCollection(1)
                    event.accepted = true
                }
                Keys.onTabPressed: function(event) {
                    galleryView.forceActiveFocus()
                    galleryView.selectFirstItemInCollection(window.lastCollectionId)
                    event.accepted = true
                }

                function ensureCollectionVisible(collectionId) {
                    if (!collectionId || collectionId <= 0 || collectionList.height <= 0) return
                    var idx = appController.collectionModel.rowIndexForCollection(collectionId)
                    if (idx < 0) return
                    collectionList.positionViewAtIndex(idx, ListView.Contain)
                }

                Connections {
                    target: appController.collectionModel
                    function onModelReset() {
                        if (window.lastCollectionId > 0) {
                            Qt.callLater(function() {
                                collectionList.ensureCollectionVisible(window.lastCollectionId)
                            })
                        }
                    }
                }

                delegate: Item {
                    id: sidebarRow
                    width: collectionList.width
                    height: model.isSection
                            ? (model.isYearHeader ? Math.round(32 * window.fontScale) : Math.round(36 * window.fontScale))
                            : Math.round(30 * window.fontScale)
                    readonly property bool isActive: !model.isSection && model.collectionId === window.lastCollectionId

                    // 1) Top-level Collection Group Header (Albums, Folders, People, Projects)
                    Rectangle {
                        visible: model.isSection && !model.isYearHeader
                        anchors.fill: parent
                        anchors.topMargin: index === 0 ? 0 : 4
                        anchors.bottomMargin: 4
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "#d8e0ec" }
                            GradientStop { position: 1.0; color: "#c9d3e3" }
                        }
                        border.color: "#b8c4d6"
                        border.width: 1

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 6

                            Label {
                                text: model.sectionTitle === qsTr("Albums") ? "📚"
                                      : (model.sectionTitle === qsTr("People") ? "👤"
                                         : (model.sectionTitle === qsTr("Projects") ? "🗂" : "📂"))
                                font.pixelSize: Math.max(14, Math.round(12 * window.fontScale))
                                verticalAlignment: Text.AlignVCenter
                            }

                            Label {
                                text: model.sectionTitle.toUpperCase()
                                font.bold: true
                                font.letterSpacing: 0.7
                                font.pixelSize: Math.round(11 * window.fontScale)
                                color: "#1e293b"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }

                    // 2) Year Timeline Divider Header (e.g. 2026, 2025, 2024)
                    Item {
                        visible: model.isSection && model.isYearHeader
                        anchors.fill: parent

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8

                            Rectangle {
                                width: yearPillLabel.implicitWidth + 18
                                height: Math.round(24 * window.fontScale)
                                radius: height / 2
                                color: "#e2e8f0"
                                border.color: "#94a3b8"
                                border.width: 1

                                Label {
                                    id: yearPillLabel
                                    anchors.centerIn: parent
                                    text: model.sectionTitle
                                    font.bold: true
                                    font.pixelSize: Math.round(15 * window.fontScale)
                                    color: "#1e293b"
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                height: 1
                                color: "#cbd5e1"
                            }
                        }
                    }

                    // 3) Individual Folder / Album Row
                    Rectangle {
                        visible: !model.isSection
                        anchors.fill: parent
                        anchors.leftMargin: 4
                        anchors.rightMargin: 4
                        radius: 4
                        color: folderDropArea.containsDrag
                               ? "#bbf7d0"
                               : (sidebarRow.isActive
                                  ? "#bfdbfe"
                                  : (mouseArea.containsMouse ? "#dbeafe" : "transparent"))
                        border.color: folderDropArea.containsDrag
                                      ? "#16a34a"
                                      : ((sidebarRow.isActive && collectionList.activeFocus)
                                         ? "#2563eb"
                                         : (sidebarRow.isActive ? "#60a5fa" : "transparent"))
                        border.width: folderDropArea.containsDrag
                                      ? 2
                                      : ((sidebarRow.isActive && collectionList.activeFocus)
                                         ? 2
                                         : (sidebarRow.isActive ? 1 : 0))

                        DropArea {
                            id: folderDropArea
                            anchors.fill: parent
                            keys: ["picasa-media-items"]
                            enabled: !model.isSection && model.collectionType === "folder" && model.sourcePath && model.sourcePath.length > 0
                            onDropped: function(drop) {
                                if (window.dragMediaIds && window.dragMediaIds.length > 0 && model.sourcePath) {
                                    var res = appController.moveMediaToFolder(window.dragMediaIds, model.sourcePath, false)
                                    if (res && (res.moved > 0 || res.queued > 0)) {
                                        window.selectedIds = ({})
                                        window.selectedItemsList = []
                                    }
                                    drop.accept()
                                }
                            }
                        }

                        Rectangle {
                            visible: sidebarRow.isActive
                            width: 3
                            radius: 1.5
                            anchors.left: parent.left
                            anchors.leftMargin: 2
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.topMargin: 4
                            anchors.bottomMargin: 4
                            color: "#2563eb"
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 8
                            spacing: 6
                            opacity: model.isHidden ? 0.55 : 1.0

                            Label {
                                text: model.collectionType === "album" ? "🖼" : "📁"
                                font.pixelSize: Math.max(14, Math.round(12 * window.fontScale))
                                verticalAlignment: Text.AlignVCenter
                                opacity: sidebarRow.isActive ? 1.0 : 0.85
                            }

                            Label {
                                text: model.name
                                font.pixelSize: Math.round(13 * window.fontScale)
                                font.bold: sidebarRow.isActive
                                font.italic: !!model.isHidden
                                color: sidebarRow.isActive
                                       ? "#1d4ed8"
                                       : (mouseArea.containsMouse ? "#1e40af" : "#1e293b")
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }

                            Label {
                                text: "(" + model.itemCount + ")"
                                font.pixelSize: Math.round(11 * window.fontScale)
                                font.bold: sidebarRow.isActive
                                color: sidebarRow.isActive ? "#1e40af" : "#64748b"
                            }
                        }
                    }

                    MouseArea {
                        id: mouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        enabled: !model.isSection
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton) {
                                collectionContextMenu.targetColId = model.collectionId
                                collectionContextMenu.targetColType = model.collectionType
                                collectionContextMenu.targetColName = model.name
                                collectionContextMenu.targetSourcePath = model.sourcePath || ""
                                collectionContextMenu.targetItemCount = model.itemCount || 0
                                collectionContextMenu.targetGpsCount = model.gpsCount || 0
                                collectionContextMenu.targetDescription = model.description || ""
                                collectionContextMenu.targetHasCustomDate = !!model.hasCustomDate
                                collectionContextMenu.targetDisplayDateEpoch = model.displayDateEpoch || 0
                                collectionContextMenu.targetIsHidden = !!model.isHidden
                                collectionContextMenu.popup()
                            } else {
                                if (!window.settingsReady) {
                                    window.cancelPendingRestore()
                                }
                                editOverlay.visible = false
                                window.lastCollectionId = model.collectionId
                                window.scheduleSaveSettings()
                                mapOverlay.syncActiveCollection(model.collectionId, model.collectionType, model.name)
                                galleryView.scrollToCollection(model.collectionId)
                            }
                        }
                    }
                }
            }

            // Custom Vertical Scrollbar matching galleryScrollBar style
            Item {
                id: collectionScrollBar
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: 16
                visible: window.showCollectionsScrollbar
                z: 8

                property bool dragging: false
                property real dragStartMouseY: 0.0
                property real dragStartThumbY: 0.0

                readonly property real heightRatio: collectionList.visibleArea.heightRatio
                readonly property real yPosition: collectionList.visibleArea.yPosition
                readonly property bool scrollable: heightRatio < 0.9999
                readonly property real trackTop: 2
                readonly property real trackHeight: Math.max(1, height - 4)
                readonly property real thumbHeight: scrollable
                    ? Math.max(Math.round(trackHeight * 0.08),
                               Math.min(trackHeight, Math.round(trackHeight * heightRatio)))
                    : trackHeight
                readonly property real maxThumbOffset: Math.max(0, trackHeight - thumbHeight)
                readonly property real scrollProgress: {
                    if (!scrollable) return 0.0
                    var maxPos = 1.0 - heightRatio
                    if (maxPos <= 0) return 0.0
                    return Math.max(0.0, Math.min(1.0, yPosition / maxPos))
                }
                readonly property real thumbY: trackTop + Math.round(scrollProgress * maxThumbOffset)

                Rectangle {
                    anchors.fill: parent
                    color: "#dce1e8"
                }

                Rectangle {
                    id: collectionScrollThumb
                    x: 2
                    y: collectionScrollBar.thumbY
                    width: parent.width - 4
                    height: collectionScrollBar.thumbHeight
                    radius: 6
                    color: !collectionScrollBar.scrollable
                           ? "#94a3b8"
                           : (collectionScrollBar.dragging
                              ? "#334155"
                              : (collectionScrollBarMouseArea.containsMouse ? "#475569" : "#64748b"))
                }

                MouseArea {
                    id: collectionScrollBarMouseArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton

                    function applyThumbY(newThumbTop) {
                        if (!collectionScrollBar.scrollable) return
                        var maxOff = collectionScrollBar.maxThumbOffset
                        if (maxOff <= 0) return
                        var clampedOff = Math.max(0, Math.min(newThumbTop - collectionScrollBar.trackTop, maxOff))
                        var progress = clampedOff / maxOff
                        var maxContentY = Math.max(0, collectionList.contentHeight - collectionList.height)
                        collectionList.cancelFlick()
                        collectionList.contentY = collectionList.originY + progress * maxContentY
                    }

                    onPressed: function(mouse) {
                        if (!collectionScrollBar.scrollable) return
                        collectionList.cancelFlick()
                        collectionList.forceActiveFocus()
                        if (mouse.y >= collectionScrollThumb.y && mouse.y <= collectionScrollThumb.y + collectionScrollThumb.height) {
                            collectionScrollBar.dragging = true
                            collectionScrollBar.dragStartMouseY = mouse.y
                            collectionScrollBar.dragStartThumbY = collectionScrollThumb.y
                        } else {
                            collectionScrollBar.dragging = true
                            var targetTop = mouse.y - collectionScrollBar.thumbHeight / 2
                            var clampedTarget = Math.max(collectionScrollBar.trackTop,
                                                         Math.min(targetTop, collectionScrollBar.trackTop + collectionScrollBar.maxThumbOffset))
                            applyThumbY(clampedTarget)
                            collectionScrollBar.dragStartMouseY = mouse.y
                            collectionScrollBar.dragStartThumbY = clampedTarget
                        }
                    }

                    onPositionChanged: function(mouse) {
                        if (!collectionScrollBar.dragging) return
                        var delta = mouse.y - collectionScrollBar.dragStartMouseY
                        applyThumbY(collectionScrollBar.dragStartThumbY + delta)
                    }

                    onReleased: {
                        collectionScrollBar.dragging = false
                    }

                    onCanceled: {
                        collectionScrollBar.dragging = false
                    }
                }
            }
        }

        // Right Pane: Continuous Virtualized Gallery
        Rectangle {
            SplitView.fillWidth: true
            color: "#e5e7eb"

            Item {
                id: galleryView
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: galleryScrollBar.left
                clip: true
                focus: true
                activeFocusOnTab: true
                KeyNavigation.tab: videosFilterBtn
                KeyNavigation.backtab: collectionList

                function ensureMediaVisible(mediaId) {
                    if (!mediaId || mediaId <= 0) return
                    var rowIdx = appController.galleryModel.rowIndexForMedia(mediaId)
                    if (rowIdx < 0) return
                    var rowY = appController.galleryModel.yOffsetForRow(rowIdx)
                    var rowH = appController.galleryModel.rowHeightForRow(rowIdx)
                    var curY = galleryView.currentTrueModelY()
                    var viewH = galleryView.height
                    if (rowY < curY) {
                        galleryView.jumpImmediateToModelY(Math.max(0, rowY - 8))
                    } else if (rowY + rowH > curY + viewH) {
                        galleryView.jumpImmediateToModelY(Math.max(0, rowY + rowH - viewH + 8))
                    }
                }

                function selectFirstItemInCollection(collectionId) {
                    var firstItem = null
                    if (collectionId && collectionId > 0) {
                        firstItem = appController.galleryModel.firstItemInCollection(collectionId)
                    }
                    if (!firstItem || !firstItem.id) {
                        firstItem = appController.galleryModel.firstVisibleItem(galleryView.currentTrueModelY())
                    }
                    if (firstItem && firstItem.id) {
                        window.handleThumbnailClick(firstItem, 0)
                        ensureMediaVisible(firstItem.id)
                    }
                }

                function moveSelection(dx, dy, modifiers) {
                    var curId = window.lastSelectedItem ? window.lastSelectedItem.id : 0
                    var nextItem = null
                    if (!curId || curId <= 0) {
                        nextItem = appController.galleryModel.firstVisibleItem(galleryView.currentTrueModelY())
                    } else {
                        nextItem = appController.galleryModel.adjacentMediaItem(curId, dx, dy)
                    }
                    if (nextItem && nextItem.id) {
                        var navMods = (modifiers & Qt.ShiftModifier) ? Qt.ShiftModifier : 0
                        window.handleThumbnailClick(nextItem, navMods)
                        ensureMediaVisible(nextItem.id)
                    }
                }

                Keys.onLeftPressed: function(event) {
                    moveSelection(-1, 0, event.modifiers)
                    event.accepted = true
                }
                Keys.onRightPressed: function(event) {
                    moveSelection(1, 0, event.modifiers)
                    event.accepted = true
                }
                Keys.onUpPressed: function(event) {
                    moveSelection(0, -1, event.modifiers)
                    event.accepted = true
                }
                Keys.onDownPressed: function(event) {
                    moveSelection(0, 1, event.modifiers)
                    event.accepted = true
                }
                Keys.onReturnPressed: function(event) {
                    if (window.lastSelectedItem) {
                        window.openMediaItem(window.lastSelectedItem)
                        event.accepted = true
                    }
                }
                Keys.onEnterPressed: function(event) {
                    if (window.lastSelectedItem) {
                        window.openMediaItem(window.lastSelectedItem)
                        event.accepted = true
                    }
                }

                property int smoothTargetRow: -1
                property real smoothElapsed: 0.0
                property real smoothDuration: 0.32
                property real smoothStartModelY: 0.0
                property real smoothTargetModelY: 0.0
                property real wheelRemaining: 0.0

                property bool autoscrollActive: false
                property bool autoscrollDragged: false
                property real autoscrollOriginX: 0.0
                property real autoscrollOriginY: 0.0
                property real autoscrollCurrentY: 0.0

                property real scrollProgress: 0.0
                property real currentCollectionThumbRatio: 1.0
                property bool lockCollectionFromScroll: false

                function currentTrueModelY() {
                    return appController.galleryModel.scrollY
                }

                function updateScrollMetrics() {
                    var totalH = appController.galleryModel.totalContentHeight()
                    var viewH = Math.max(1, galleryView.height)
                    if (totalH <= viewH + 1) {
                        galleryView.scrollProgress = 0.0
                        galleryView.currentCollectionThumbRatio = 1.0
                        if (window.settingsReady && !galleryView.lockCollectionFromScroll && !smoothScrollAnim.running && totalH > 0) {
                            var shortColId = appController.galleryModel.collectionIdAtY(Math.min(totalH - 1, 120))
                            if (shortColId > 0 && shortColId !== window.lastCollectionId) {
                                window.lastCollectionId = shortColId
                                window.scheduleSaveSettings()
                            }
                        }
                        return
                    }
                    var maxModelY = Math.max(1, totalH - viewH)
                    var curModelY = Math.max(0, Math.min(appController.galleryModel.scrollY, maxModelY))
                    galleryView.scrollProgress = curModelY / maxModelY

                    // Probe slightly below the top edge so the thumb reflects the main collection in view
                    var probeModelY = Math.min(totalH - 1, curModelY + Math.min(viewH * 0.25, 120))
                    var colH = appController.galleryModel.collectionHeightAtY(probeModelY)
                    var rawRatio = viewH / Math.max(1, colH)
                    galleryView.currentCollectionThumbRatio = Math.max(0.08, Math.min(0.50, rawRatio))
                    if (window.settingsReady && !galleryView.lockCollectionFromScroll && !smoothScrollAnim.running) {
                        var curColId = appController.galleryModel.collectionIdAtY(probeModelY)
                        if (curColId > 0 && curColId !== window.lastCollectionId) {
                            window.lastCollectionId = curColId
                            window.scheduleSaveSettings()
                        }
                    }
                }

                function stopSmoothScroll() {
                    smoothScrollAnim.running = false
                    smoothTargetRow = -1
                }

                function stopWheelScroll() {
                    wheelScrollAnim.running = false
                    wheelRemaining = 0.0
                }

                function stopAutoscroll() {
                    autoscrollActive = false
                    autoscrollDragged = false
                }

                function stopAllScrolling() {
                    stopSmoothScroll()
                    stopWheelScroll()
                    stopAutoscroll()
                }

                function jumpImmediateToModelY(targetModelY) {
                    appController.galleryModel.setScrollY(targetModelY)
                    galleryView.updateScrollMetrics()
                    preloadTimer.restart()
                }

                function scrollToRow(rowIdx) {
                    if (rowIdx < 0) return
                    stopWheelScroll()
                    stopAutoscroll()

                    var totalH = appController.galleryModel.totalContentHeight()
                    var maxModelY = Math.max(0, totalH - galleryView.height)
                    var rowModelY = appController.galleryModel.yOffsetForRow(rowIdx)
                    var targetModelY = Math.max(0, Math.min(rowModelY, maxModelY))
                    var startModelY = appController.galleryModel.scrollY

                    if (Math.abs(targetModelY - startModelY) < 1.5) {
                        smoothScrollAnim.running = false
                        smoothTargetRow = -1
                        jumpImmediateToModelY(targetModelY)
                        return
                    }

                    smoothTargetRow = rowIdx
                    smoothStartModelY = startModelY
                    smoothTargetModelY = targetModelY
                    smoothElapsed = 0.0
                    smoothScrollAnim.running = true
                }

                function scrollToCollection(collectionId) {
                    var rowIdx = appController.galleryModel.rowIndexForCollection(collectionId)
                    if (rowIdx >= 0) {
                        lockCollectionFromScroll = true
                        scrollToRow(rowIdx)
                    }
                }

                function jumpToNextCollection() {
                    var rowIdx = (smoothScrollAnim.running && smoothTargetRow >= 0)
                                 ? appController.galleryModel.nextHeaderRowAfterRow(smoothTargetRow)
                                 : appController.galleryModel.nextHeaderRow(currentTrueModelY())
                    if (rowIdx >= 0) {
                        var rowY = appController.galleryModel.yOffsetForRow(rowIdx)
                        var colId = appController.galleryModel.collectionIdAtY(rowY)
                        if (colId > 0) {
                            if (colId !== window.lastCollectionId) {
                                window.lastCollectionId = colId
                                window.scheduleSaveSettings()
                            }
                            collectionList.ensureCollectionVisible(colId)
                            lockCollectionFromScroll = true
                        } else {
                            lockCollectionFromScroll = false
                        }
                        scrollToRow(rowIdx)
                    }
                }

                function jumpToPrevCollection() {
                    var rowIdx = (smoothScrollAnim.running && smoothTargetRow >= 0)
                                 ? appController.galleryModel.prevHeaderRowBeforeRow(smoothTargetRow)
                                 : appController.galleryModel.prevHeaderRow(currentTrueModelY())
                    if (rowIdx >= 0) {
                        var rowY = appController.galleryModel.yOffsetForRow(rowIdx)
                        var colId = appController.galleryModel.collectionIdAtY(rowY)
                        if (colId > 0) {
                            if (colId !== window.lastCollectionId) {
                                window.lastCollectionId = colId
                                window.scheduleSaveSettings()
                            }
                            collectionList.ensureCollectionVisible(colId)
                            lockCollectionFromScroll = true
                        } else {
                            lockCollectionFromScroll = false
                        }
                        scrollToRow(rowIdx)
                    }
                }

                readonly property int thumbSideMargin: 14
                readonly property int thumbSpacing: 12

                function computeGridLayout(viewW, desiredThumbSize) {
                    var availW = Math.max(80, viewW - thumbSideMargin * 2)
                    var cols = Math.max(1, Math.floor((availW + thumbSpacing) / (desiredThumbSize + thumbSpacing)))
                    var exactThumb = Math.floor((availW - thumbSpacing * (cols - 1)) / cols)
                    return { columns: cols, thumbSize: Math.max(80, exactThumb) }
                }

                Timer {
                    id: gridResizeTimer
                    interval: 40
                    repeat: false
                    onTriggered: galleryView.applyGridLayout(true)
                }

                function applyGridLayout(preserveScroll) {
                    gridResizeTimer.stop()
                    if (width <= 0) return
                    var grid = computeGridLayout(width, window.thumbZoomValue)
                    if (appController.galleryModel.columns !== grid.columns
                            || Math.abs(appController.galleryModel.thumbSize - grid.thumbSize) > 0.5) {
                        appController.galleryModel.setGridLayout(grid.columns, grid.thumbSize)
                    }
                }

                onWidthChanged: {
                    if (width > 0) {
                        gridResizeTimer.restart()
                    }
                }

                onHeightChanged: {
                    if (height > 0) {
                        appController.galleryModel.setViewportHeight(height)
                        updateScrollMetrics()
                    }
                }

                Component.onCompleted: {
                    if (height > 0) {
                        appController.galleryModel.setViewportHeight(height)
                    }
                    Qt.callLater(updateScrollMetrics)
                }

                Connections {
                    target: appController.galleryModel
                    function onViewportChanged() {
                        galleryView.updateScrollMetrics()
                        preloadTimer.restart()
                        window.scheduleSaveSettings()
                    }
                    function onGridLayoutChanged() {
                        galleryView.updateScrollMetrics()
                    }
                }

                Timer {
                    id: preloadTimer
                    interval: 80
                    onTriggered: appController.preloadViewport(galleryView.currentTrueModelY(), galleryView.height)
                }

                // Drift-free frame-driven smooth scroll to a target collection header row
                FrameAnimation {
                    id: smoothScrollAnim
                    running: false
                    onTriggered: {
                        if (galleryView.smoothTargetRow < 0) {
                            running = false
                            return
                        }
                        var dt = Math.min(0.05, Math.max(0.001, frameTime))
                        galleryView.smoothElapsed += dt
                        var t = Math.min(1.0, galleryView.smoothElapsed / galleryView.smoothDuration)
                        var easedT = 1.0 - Math.pow(1.0 - t, 4)
                        var desiredModelY = galleryView.smoothStartModelY
                                            + (galleryView.smoothTargetModelY - galleryView.smoothStartModelY) * easedT

                        appController.galleryModel.setScrollY(desiredModelY)

                        if (t >= 1.0) {
                            running = false
                            appController.galleryModel.setScrollY(galleryView.smoothTargetModelY)
                            galleryView.smoothTargetRow = -1
                            galleryView.updateScrollMetrics()
                        }
                    }
                }

                // Smooth momentum animation for faster mouse wheel scrolling
                FrameAnimation {
                    id: wheelScrollAnim
                    running: false
                    onTriggered: {
                        if (Math.abs(galleryView.wheelRemaining) < 0.5) {
                            galleryView.wheelRemaining = 0.0
                            running = false
                            return
                        }
                        var dt = Math.min(0.05, Math.max(0.001, frameTime))
                        var factor = 1.0 - Math.exp(-22.0 * dt)
                        var step = galleryView.wheelRemaining * factor
                        if (Math.abs(galleryView.wheelRemaining - step) < 0.5) {
                            step = galleryView.wheelRemaining
                        }
                        var prevY = appController.galleryModel.scrollY
                        appController.galleryModel.scrollBy(step)
                        var actualDelta = appController.galleryModel.scrollY - prevY
                        if (Math.abs(actualDelta - step) > 0.5) {
                            galleryView.wheelRemaining = 0.0
                            running = false
                        } else {
                            galleryView.wheelRemaining -= step
                        }
                    }
                }

                // Continuous scrolling driven by middle-mouse autoscroll anchor
                FrameAnimation {
                    id: autoscrollAnim
                    running: galleryView.autoscrollActive
                    onTriggered: {
                        var dy = galleryView.autoscrollCurrentY - galleryView.autoscrollOriginY
                        if (Math.abs(dy) <= 12) return
                        var dt = Math.min(0.05, Math.max(0.001, frameTime))
                        var eff = Math.abs(dy) - 12
                        var speed = Math.min(12000.0, (eff * 4.5) + (eff * eff * 0.045))
                        var step = (dy > 0 ? 1 : -1) * speed * dt
                        appController.galleryModel.scrollBy(step)
                    }
                }

                WheelHandler {
                    id: galleryWheelHandler
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: function(event) {
                        if (!window.settingsReady) {
                            window.cancelPendingRestore()
                        }
                        galleryView.lockCollectionFromScroll = false
                        galleryView.stopSmoothScroll()
                        galleryView.stopAutoscroll()

                        if (event.pixelDelta && event.pixelDelta.y !== 0) {
                            galleryView.stopWheelScroll()
                            var pixelStep = -event.pixelDelta.y * 2.2
                            appController.galleryModel.scrollBy(pixelStep)
                        } else if (event.angleDelta && event.angleDelta.y !== 0) {
                            var notches = event.angleDelta.y / 120.0
                            var stepPerNotch = Math.max(280, (appController.galleryModel.thumbSize + 16) * 1.75)
                            var deltaY = -notches * stepPerNotch
                            if ((galleryView.wheelRemaining > 0 && deltaY < 0) || (galleryView.wheelRemaining < 0 && deltaY > 0)) {
                                galleryView.wheelRemaining = 0.0
                            }
                            galleryView.wheelRemaining += deltaY
                            wheelScrollAnim.running = true
                            if (Math.abs(galleryView.wheelRemaining) > galleryView.height * 1.5) {
                                appController.setFastScrolling(true)
                                fastScrollSettleTimer.restart()
                            }
                        }
                        event.accepted = true
                    }
                }

                // Middle-mouse button autoscroll trigger & active tracker
                MouseArea {
                    id: middleScrollArea
                    anchors.fill: parent
                    z: 50
                    acceptedButtons: galleryView.autoscrollActive
                                     ? (Qt.LeftButton | Qt.RightButton | Qt.MiddleButton)
                                     : Qt.MiddleButton
                    hoverEnabled: galleryView.autoscrollActive
                    cursorShape: galleryView.autoscrollActive ? Qt.SizeVerCursor : Qt.ArrowCursor

                    onPressed: function(mouse) {
                        if (galleryView.autoscrollActive) {
                            galleryView.stopAutoscroll()
                            mouse.accepted = true
                            return
                        }
                        if (mouse.button === Qt.MiddleButton) {
                            galleryView.lockCollectionFromScroll = false
                            galleryView.stopSmoothScroll()
                            galleryView.stopWheelScroll()
                            galleryView.forceActiveFocus()
                            galleryView.autoscrollOriginX = mouse.x
                            galleryView.autoscrollOriginY = mouse.y
                            galleryView.autoscrollCurrentY = mouse.y
                            galleryView.autoscrollDragged = false
                            galleryView.autoscrollActive = true
                            mouse.accepted = true
                        }
                    }

                    onPositionChanged: function(mouse) {
                        if (galleryView.autoscrollActive) {
                            galleryView.autoscrollCurrentY = mouse.y
                            if (Math.abs(mouse.y - galleryView.autoscrollOriginY) > 12) {
                                galleryView.autoscrollDragged = true
                            }
                        }
                    }

                    onReleased: function(mouse) {
                        if (galleryView.autoscrollActive && mouse.button === Qt.MiddleButton && galleryView.autoscrollDragged) {
                            galleryView.stopAutoscroll()
                        }
                    }
                }

                // Middle-mouse autoscroll anchor circle indicator
                Rectangle {
                    id: autoscrollIndicator
                    visible: galleryView.autoscrollActive
                    x: Math.max(4, Math.min(galleryView.width - width - 4, galleryView.autoscrollOriginX - width / 2))
                    y: Math.max(4, Math.min(galleryView.height - height - 4, galleryView.autoscrollOriginY - height / 2))
                    width: 34
                    height: 34
                    radius: 17
                    z: 55
                    color: "#ebffffff"
                    border.color: "#475569"
                    border.width: 1.5

                    property real dy: galleryView.autoscrollCurrentY - galleryView.autoscrollOriginY

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: 2
                        text: "▲"
                        font.pixelSize: Math.round(9 * appController.uiFontScale)
                        color: autoscrollIndicator.dy < -12 ? "#2563eb" : "#64748b"
                    }

                    Rectangle {
                        anchors.centerIn: parent
                        width: 4
                        height: 4
                        radius: 2
                        color: "#334155"
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 2
                        text: "▼"
                        font.pixelSize: Math.round(9 * appController.uiFontScale)
                        color: autoscrollIndicator.dy > 12 ? "#2563eb" : "#64748b"
                    }
                }

                // Fixed recycled pool of on-screen rows (Picasa 3 anchor-based virtual viewport)
                Repeater {
                    id: viewportRowPool
                    model: appController.galleryModel

                    delegate: Item {
                        visible: model.slotVisible
                        x: 0
                        y: model.slotY
                        width: galleryView.width
                        height: model.rowHeight

                        // Collection Header Row
                        Rectangle {
                            visible: model.isHeader
                        anchors.fill: parent
                        anchors.margins: 6
                        color: "#f8fafc"
                        border.color: "#cbd5e1"
                        radius: 4

                        RowLayout {
                            id: headerRowLayout
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 14

                            ColumnLayout {
                                spacing: 2
                                Layout.maximumWidth: (model.description || "").trim().length > 0
                                                     ? Math.max(220, headerRowLayout.width * 0.48)
                                                     : headerRowLayout.width
                                Label {
                                    text: "📁 " + model.title
                                    font.pixelSize: Math.round(16 * window.fontScale)
                                    font.bold: true
                                    color: "#0f172a"
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Label {
                                    text: model.dateText + "  •  " + model.itemCount + qsTr(" items")
                                    font.pixelSize: Math.round(12 * window.fontScale)
                                    color: "#64748b"
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }

                            Rectangle {
                                visible: (model.description || "").trim().length > 0
                                width: 1
                                Layout.fillHeight: true
                                Layout.topMargin: 4
                                Layout.bottomMargin: 4
                                color: "#cbd5e1"
                            }

                            Label {
                                visible: (model.description || "").trim().length > 0
                                text: model.description || ""
                                font.pixelSize: Math.round(12 * window.fontScale)
                                color: "#475569"
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                            }

                            Item {
                                visible: (model.description || "").trim().length === 0
                                Layout.fillWidth: true
                            }

                            ToolButton {
                                id: headerMapBtn
                                visible: (model.gpsCount || 0) > 0
                                text: qsTr("🗺 Map")
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                ToolTip.text: qsTr("Show geotagged items from this collection on map")
                                ToolTip.visible: hovered
                                Layout.alignment: Qt.AlignVCenter
                                z: 5
                                onClicked: {
                                    editOverlay.visible = false
                                    window.lastCollectionId = model.collectionId
                                    mapOverlay.openForCollection(model.collectionId, model.collectionType, model.title)
                                }
                                background: Rectangle {
                                    radius: 4
                                    color: headerMapBtn.hovered ? "#dbeafe" : "transparent"
                                    border.color: headerMapBtn.hovered ? "#93c5fd" : "transparent"
                                    border.width: 1
                                }
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            z: -1
                            acceptedButtons: Qt.RightButton
                            onClicked: function(mouse) {
                                if (mouse.button === Qt.RightButton) {
                                    collectionContextMenu.targetColId = model.collectionId
                                    collectionContextMenu.targetColType = model.collectionType
                                    collectionContextMenu.targetColName = model.title
                                    collectionContextMenu.targetSourcePath = model.sourcePath || ""
                                    collectionContextMenu.targetItemCount = model.itemCount || 0
                                    collectionContextMenu.targetGpsCount = model.gpsCount || 0
                                    collectionContextMenu.targetDescription = model.description || ""
                                    collectionContextMenu.targetHasCustomDate = !!model.hasCustomDate
                                    collectionContextMenu.targetDisplayDateEpoch = model.displayDateEpoch || 0
                                    collectionContextMenu.targetIsHidden = !!model.isHidden
                                    collectionContextMenu.popup()
                                }
                            }
                        }
                    }

                    // Thumbnail Row
                    Row {
                        visible: !model.isHeader
                        anchors.left: parent.left
                        anchors.leftMargin: galleryView.thumbSideMargin
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: galleryView.thumbSpacing

                        Repeater {
                            model: isHeader ? [] : items
                            delegate: Rectangle {
                                id: thumbCard
                                property bool isThumbSelected: !!window.selectedIds[modelData.id]
                                property bool isHovered: thumbMouseArea.containsMouse || addBtnArea.containsMouse
                                property bool captionVisible: window.showCaptions || isHovered

                                width: appController.galleryModel.thumbSize
                                height: appController.galleryModel.thumbSize
                                color: isThumbSelected ? "#dbeafe" : "#ffffff"
                                border.color: isThumbSelected ? "#2563eb" : (isHovered ? "#60a5fa" : "#cbd5e1")
                                border.width: isThumbSelected ? 3 : 1
                                radius: 4
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    anchors.margins: isThumbSelected ? 4 : 3
                                    source: modelData.thumbUrl
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    rotation: modelData.rotation
                                }

                                // Selection tint overlay
                                Rectangle {
                                    visible: thumbCard.isThumbSelected
                                    anchors.fill: parent
                                    anchors.margins: 3
                                    color: "#292563eb"
                                }

                                // Selection checkmark badge (top-left)
                                Rectangle {
                                    visible: thumbCard.isThumbSelected
                                    width: 22
                                    height: 22
                                    radius: 11
                                    color: "#2563eb"
                                    border.color: "#ffffff"
                                    border.width: 1.5
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.margins: 6

                                    Label {
                                        anchors.centerIn: parent
                                        text: "✓"
                                        color: "#ffffff"
                                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                                        font.bold: true
                                    }
                                }

                                // Star indicator
                                Label {
                                    visible: modelData.isStarred
                                    text: "★"
                                    color: "#facc15"
                                    font.pixelSize: Math.round(16 * appController.uiFontScale)
                                    anchors.top: parent.top
                                    anchors.right: parent.right
                                    anchors.margins: 6
                                }

                                // Video badge (fades out on hover when captions are off so it doesn't clash with the hover caption;
                                // sits cleanly above the caption bar when captions are permanently enabled)
                                Rectangle {
                                    opacity: (modelData.mediaType === 1 && (window.showCaptions || !thumbCard.isHovered)) ? 1.0 : 0.0
                                    visible: opacity > 0.01
                                    color: "#cc0f172a"
                                    radius: 3
                                    width: videoBadgeLabel.implicitWidth + 10
                                    height: 20
                                    anchors.bottom: parent.bottom
                                    anchors.right: parent.right
                                    anchors.rightMargin: 6
                                    anchors.bottomMargin: window.showCaptions ? 25 : 6
                                    z: 4

                                    Behavior on opacity { NumberAnimation { duration: 130 } }

                                    Label {
                                        id: videoBadgeLabel
                                        anchors.centerIn: parent
                                        text: "▶ VIDEO"
                                        color: "#ffffff"
                                        font.pixelSize: Math.round(10 * appController.uiFontScale)
                                        font.bold: true
                                    }
                                }

                                // GPS location pin overlay (bottom-left, scaled relative to thumbnail size)
                                Image {
                                    visible: !!modelData.hasGps
                                    source: "qrc:/resources/gps_pin.png"
                                    fillMode: Image.PreserveAspectFit
                                    height: Math.max(14, Math.min(26, Math.round(thumbCard.height * 0.13)))
                                    width: height
                                    smooth: true
                                    anchors.left: parent.left
                                    anchors.bottom: parent.bottom
                                    anchors.leftMargin: 6
                                    anchors.bottomMargin: thumbCard.captionVisible ? 25 : 6
                                    z: 4

                                    Behavior on anchors.bottomMargin { NumberAnimation { duration: 130 } }
                                }

                                // Capture date/time caption (always shown when captions are enabled, and on hover regardless)
                                Rectangle {
                                    opacity: thumbCard.captionVisible ? 1.0 : 0.0
                                    visible: opacity > 0.01
                                    color: "#b30f172a"
                                    height: 20
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    anchors.margins: 3
                                    z: 4

                                    Behavior on opacity { NumberAnimation { duration: 130 } }

                                    Label {
                                        anchors.fill: parent
                                        anchors.leftMargin: 6
                                        anchors.rightMargin: 6
                                        verticalAlignment: Text.AlignVCenter
                                        text: window.formatThumbnailCaption(modelData, window.thumbnailCaptionMode)
                                        color: "#f8fafc"
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    id: thumbMouseArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    property real pressX: 0
                                    property real pressY: 0
                                    property bool startedDrag: false

                                    onPressed: function(mouse) {
                                        startedDrag = false
                                        if (mouse.button === Qt.LeftButton) {
                                            pressX = mouse.x
                                            pressY = mouse.y
                                        }
                                    }
                                    onPositionChanged: function(mouse) {
                                        if (!(mouse.buttons & Qt.LeftButton)) return
                                        if (!startedDrag) {
                                            var dx = mouse.x - pressX
                                            var dy = mouse.y - pressY
                                            if (dx * dx + dy * dy >= 100) {
                                                startedDrag = true
                                                var pt = thumbMouseArea.mapToItem(window.contentItem, mouse.x, mouse.y)
                                                window.startMediaDrag(modelData, pt)
                                            }
                                        } else {
                                            var ptMove = thumbMouseArea.mapToItem(window.contentItem, mouse.x, mouse.y)
                                            window.updateMediaDrag(ptMove)
                                        }
                                    }
                                    onReleased: function(mouse) {
                                        if (startedDrag) {
                                            window.finishMediaDrag()
                                        }
                                    }
                                    onCanceled: {
                                        if (startedDrag) {
                                            window.cancelMediaDrag()
                                            startedDrag = false
                                        }
                                    }
                                    onDoubleClicked: window.openMediaItem(modelData)
                                    onClicked: function(mouse) {
                                        if (startedDrag) {
                                            startedDrag = false
                                            return
                                        }
                                        galleryView.forceActiveFocus()
                                        if (mouse.button === Qt.RightButton) {
                                            if (!thumbCard.isThumbSelected) {
                                                window.handleThumbnailClick(modelData, 0)
                                            }
                                            contextMenu.targetItem = modelData
                                            contextMenu.popup()
                                        } else {
                                            window.handleThumbnailClick(modelData, mouse.modifiers)
                                        }
                                    }
                                }

                                // Hover rounded 'Add' button at top-middle
                                Rectangle {
                                    id: addPill
                                    anchors.top: parent.top
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.topMargin: 8
                                    width: addPillLabel.implicitWidth + 18
                                    height: 24
                                    radius: 12
                                    color: addBtnArea.pressed ? "#1e40af" : (addBtnArea.containsMouse ? "#1d4ed8" : "#e62563eb")
                                    border.color: "#ffffff"
                                    border.width: 1
                                    opacity: thumbCard.isHovered ? 1.0 : 0.0
                                    visible: opacity > 0.01
                                    scale: addBtnArea.pressed ? 0.94 : 1.0
                                    z: 5

                                    Behavior on opacity { NumberAnimation { duration: 130 } }
                                    Behavior on scale { NumberAnimation { duration: 80 } }

                                    Label {
                                        id: addPillLabel
                                        anchors.centerIn: parent
                                        text: (thumbCard.isThumbSelected && window.selectedItemsList.length > 1)
                                              ? ("+ Add (" + window.selectedItemsList.length + ")")
                                              : "+ Add"
                                        color: "#ffffff"
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        font.bold: true
                                    }

                                    MouseArea {
                                        id: addBtnArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (thumbCard.isThumbSelected && window.selectedItemsList.length > 1) {
                                                for (var i = 0; i < window.selectedItemsList.length; ++i) {
                                                    appController.addToTray(window.selectedItemsList[i])
                                                }
                                            } else {
                                                appController.addToTray(modelData)
                                            }
                                            window.launchGhostToTray(thumbCard, modelData.thumbUrl, modelData.rotation)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    }
                }
            }

            Timer {
                id: fastScrollSettleTimer
                interval: 60
                repeat: false
                onTriggered: {
                    if (!galleryScrollBar.dragging && !galleryView.autoscrollActive) {
                        appController.setThumbnailScrollMode(0)
                        preloadTimer.restart()
                    }
                }
            }

            // Picasa 3-style floating Date & Folder HUD beside the scrollbar thumb while scrubbing
            Rectangle {
                id: scrollDateHud
                property bool hudActive: galleryScrollBar.dragging || galleryView.autoscrollActive
                property string hudTitle: ""
                property string hudSubtitle: ""
                // 0 = Normal (L1+L2+L3), 1 = CacheOnly (L1+L2 while slow/paused), 2 = Fast (L1 only while scrubbing fast)
                property int dragScrollMode: 0
                property real dragWindowStartTime: 0
                property real dragWindowStartY: 0

                function setDragMode(mode) {
                    if (dragScrollMode !== mode) {
                        dragScrollMode = mode
                        appController.setThumbnailScrollMode(mode)
                    }
                }

                function updateDragVelocity() {
                    var now = Date.now()
                    var curY = appController.galleryModel.scrollY
                    var dy = Math.abs(curY - dragWindowStartY)
                    var dt = now - dragWindowStartTime
                    var viewH = Math.max(1, galleryView.height)

                    // Immediate escalation on large jump (e.g. track click or rapid yank)
                    if (dy >= viewH * 0.5) {
                        dragWindowStartTime = now
                        dragWindowStartY = curY
                        setDragMode(2)
                        dragL2SettleTimer.restart()
                        return
                    }

                    if (dt < 40) {
                        return
                    }

                    var viewportsPerSec = (dy / viewH) / (dt / 1000.0)
                    dragWindowStartTime = now
                    dragWindowStartY = curY

                    if (viewportsPerSec > 2.5) {
                        setDragMode(2)
                        dragL2SettleTimer.restart()
                    } else if (dragScrollMode === 2 && viewportsPerSec <= 1.5) {
                        dragL2SettleTimer.stop()
                        setDragMode(1)
                    } else if (dragScrollMode === 2) {
                        dragL2SettleTimer.restart()
                    }
                }

                Timer {
                    id: dragL2SettleTimer
                    interval: 100
                    repeat: false
                    onTriggered: {
                        if (scrollDateHud.hudActive && scrollDateHud.dragScrollMode === 2) {
                            scrollDateHud.dragWindowStartTime = Date.now()
                            scrollDateHud.dragWindowStartY = appController.galleryModel.scrollY
                            scrollDateHud.setDragMode(1)
                        }
                    }
                }

                function refreshHud() {
                    var totalH = appController.galleryModel.totalContentHeight()
                    if (totalH <= 0) return
                    var probeY = Math.min(totalH - 1, appController.galleryModel.scrollY + Math.min(galleryView.height * 0.25, 120))
                    var info = appController.galleryModel.collectionSummaryAtY(probeY)
                    if (info && info.title) {
                        hudTitle = info.title
                        hudSubtitle = (info.dateText ? (info.dateText + "  •  ") : "") + (info.itemCount || 0) + qsTr(" items")
                    }
                }

                onHudActiveChanged: {
                    if (hudActive) {
                        refreshHud()
                        fastScrollSettleTimer.stop()
                        dragL2SettleTimer.stop()
                        dragWindowStartTime = Date.now()
                        dragWindowStartY = appController.galleryModel.scrollY
                        // Start in CacheOnly (L1+L2); escalate to Fast (L1 only) on rapid movement
                        dragScrollMode = 1
                        appController.setThumbnailScrollMode(1)
                    } else {
                        dragL2SettleTimer.stop()
                        dragScrollMode = 0
                        fastScrollSettleTimer.restart()
                    }
                }

                Connections {
                    target: appController.galleryModel
                    function onViewportChanged() {
                        if (scrollDateHud.hudActive) {
                            scrollDateHud.refreshHud()
                            scrollDateHud.updateDragVelocity()
                        }
                    }
                }

                anchors.right: galleryScrollBar.left
                anchors.rightMargin: 10
                y: Math.max(8, Math.min(parent.height - height - 8,
                                        galleryScrollBar.thumbY + galleryScrollBar.thumbHeight / 2 - height / 2))
                width: Math.min(340, Math.max(180, hudCol.implicitWidth + 28))
                height: hudCol.implicitHeight + 18
                radius: 8
                z: 9
                color: "#eb0f172a"
                border.color: "#475569"
                border.width: 1
                opacity: hudActive && hudTitle.length > 0 ? 1.0 : 0.0
                visible: opacity > 0.01

                Behavior on opacity { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

                ColumnLayout {
                    id: hudCol
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    anchors.topMargin: 9
                    anchors.bottomMargin: 9
                    spacing: 2

                    Label {
                        text: "📁 " + scrollDateHud.hudTitle
                        color: "#f8fafc"
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        font.bold: true
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: scrollDateHud.hudSubtitle
                        color: "#cbd5e1"
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            // Custom Dynamic Vertical Scrollbar (thumb size reflects current collection, minimum 8%)
            Item {
                id: galleryScrollBar
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                anchors.rightMargin: (window.inspectorVisible && window.inspectorPinned) ? inspectorOverlay.width : 0
                width: 16
                z: 8

                property bool dragging: false
                property real dragStartMouseY: 0.0
                property real dragStartThumbY: 0.0
                property real frozenThumbRatio: 0.08
                property real effectiveThumbRatio: dragging ? frozenThumbRatio : galleryView.currentCollectionThumbRatio

                Behavior on effectiveThumbRatio {
                    enabled: !galleryScrollBar.dragging
                    NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                }

                readonly property real trackTop: 2
                readonly property real trackHeight: Math.max(1, height - 4)
                readonly property real thumbHeight: Math.max(Math.round(trackHeight * 0.08),
                                                             Math.min(trackHeight, Math.round(trackHeight * effectiveThumbRatio)))
                readonly property real maxThumbOffset: Math.max(0, trackHeight - thumbHeight)
                readonly property real thumbY: trackTop + Math.round(galleryView.scrollProgress * maxThumbOffset)

                Rectangle {
                    anchors.fill: parent
                    color: "#dce1e8"
                }

                Rectangle {
                    id: scrollThumb
                    x: 2
                    y: galleryScrollBar.thumbY
                    width: parent.width - 4
                    height: galleryScrollBar.thumbHeight
                    radius: 6
                    color: galleryScrollBar.dragging ? "#334155" : (scrollBarMouseArea.containsMouse ? "#475569" : "#64748b")
                }

                MouseArea {
                    id: scrollBarMouseArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton

                    function applyThumbY(newThumbTop) {
                        var maxOff = galleryScrollBar.maxThumbOffset
                        if (maxOff <= 0) return
                        var clampedOff = Math.max(0, Math.min(newThumbTop - galleryScrollBar.trackTop, maxOff))
                        var progress = clampedOff / maxOff
                        var totalH = appController.galleryModel.totalContentHeight()
                        var maxModelY = Math.max(0, totalH - galleryView.height)
                        galleryView.jumpImmediateToModelY(progress * maxModelY)
                    }

                    onPressed: function(mouse) {
                        if (!window.settingsReady) {
                            window.cancelPendingRestore()
                        }
                        galleryView.stopAllScrolling()
                        galleryView.forceActiveFocus()
                        galleryScrollBar.frozenThumbRatio = galleryScrollBar.effectiveThumbRatio
                        if (mouse.y >= scrollThumb.y && mouse.y <= scrollThumb.y + scrollThumb.height) {
                            galleryView.lockCollectionFromScroll = false
                            galleryScrollBar.dragging = true
                            galleryScrollBar.dragStartMouseY = mouse.y
                            galleryScrollBar.dragStartThumbY = scrollThumb.y
                        } else {
                            galleryView.lockCollectionFromScroll = false
                            galleryScrollBar.dragging = true
                            var targetTop = mouse.y - galleryScrollBar.thumbHeight / 2
                            applyThumbY(targetTop)
                            galleryScrollBar.dragStartMouseY = mouse.y
                            galleryScrollBar.dragStartThumbY = galleryScrollBar.thumbY
                        }
                    }

                    onPositionChanged: function(mouse) {
                        if (!galleryScrollBar.dragging) return
                        var delta = mouse.y - galleryScrollBar.dragStartMouseY
                        applyThumbY(galleryScrollBar.dragStartThumbY + delta)
                    }

                    onReleased: {
                        galleryScrollBar.dragging = false
                    }

                    onCanceled: {
                        galleryScrollBar.dragging = false
                    }
                }
            }

            // Interactive OpenStreetMap Photo Map View (keeps left collections pane visible; EditViewOverlay opens above it)
            MapViewOverlay {
                id: mapOverlay
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: (window.inspectorVisible && window.inspectorPinned) ? inspectorOverlay.width : 0
                z: 8
                onVisibleChanged: {
                    if (visible) galleryView.stopAllScrolling()
                    appController.setIdleThumbnailsPaused(visible || editOverlay.visible || collageOverlay.visible)
                }
                onItemSelected: function(item) {
                    if (item && item.id !== undefined) {
                        var nextIds = {}
                        nextIds[item.id] = true
                        window.selectedIds = nextIds
                        window.selectedItemsList = [item]
                        window.lastSelectedItem = item
                        if (item.collectionId) {
                            window.lastCollectionId = item.collectionId
                        }
                    }
                }
                onOpenInEditRequested: function(item) {
                    if (item) {
                        editOverlay.openItem(item)
                    }
                }
                onShowInGalleryRequested: function(item) {
                    if (item && item.id !== undefined) {
                        mapOverlay.close()
                        var nextIds = {}
                        nextIds[item.id] = true
                        window.selectedIds = nextIds
                        window.selectedItemsList = [item]
                        window.lastSelectedItem = item
                        if (item.collectionId) {
                            window.lastCollectionId = item.collectionId
                        }
                        galleryView.ensureMediaVisible(item.id)
                        galleryView.forceActiveFocus()
                    }
                }
                onContextMenuRequested: function(item) {
                    if (item) {
                        contextMenu.targetItem = item
                        contextMenu.popup()
                    }
                }
                onClosed: {
                    galleryView.forceActiveFocus()
                }
            }

            // Non-Destructive Media Viewer & Editor (keeps left collections pane visible)
            EditViewOverlay {
                id: editOverlay
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: (window.inspectorVisible && window.inspectorPinned) ? inspectorOverlay.width : 0
                z: 10
                shortcutsEnabled: !searchBox.activeFocus
                                  && !newAlbumDialog.opened && !renameCollectionDialog.opened
                                  && !setCollectionDateDialog.opened && !editDescriptionDialog.opened
                                  && !folderManagerDialog.opened && !androidImportDialog.opened
                                  && !helpGuideDialog.opened && !licensesDialog.opened && !aboutDialog.opened
                                  && !moveToFolderDialog.opened && !createSubfolderDialog.opened
                                  && !deleteFolderConfirmDialog.opened && !organizeByDateDialog.opened
                                  && !exportHtmlDialog.opened && !collageOverlay.visible
                onVisibleChanged: {
                    if (visible) galleryView.stopAllScrolling()
                    appController.setIdleThumbnailsPaused(visible || mapOverlay.visible || collageOverlay.visible)
                }
                onItemChanged: function(item) {
                    if (item && item.id !== undefined) {
                        var nextIds = {}
                        nextIds[item.id] = true
                        window.selectedIds = nextIds
                        window.selectedItemsList = [item]
                        window.lastSelectedItem = item
                        if (item.collectionId) {
                            window.lastCollectionId = item.collectionId
                        }
                    }
                }
                onRequestMoveItem: function(item) {
                    if (item) {
                        moveToFolderDialog.openForMove([item], false)
                    }
                }
                onClosed: {
                    if (editOverlay.currentItem && editOverlay.currentItem.id !== undefined) {
                        galleryView.ensureMediaVisible(editOverlay.currentItem.id)
                    }
                    galleryView.forceActiveFocus()
                }
            }

            // Right Panel: Toggleable Inspector (Properties, Location, People)
            // Can float over the view (default) or be pinned to the right to resize gallery & media viewer
            Rectangle {
                id: inspectorOverlay
                property real panelWidth: 320
                visible: window.inspectorVisible
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: Math.min(panelWidth, Math.max(240, parent.width - (window.inspectorPinned ? 200 : 60)))
                z: 20
                color: "#f8fafc"
                border.color: "#cbd5e1"
                border.width: 1

                // Soft left drop shadow when floating so the overlay visually separates from thumbnails underneath
                Rectangle {
                    visible: !window.inspectorPinned
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.left
                    width: 8
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: "#00000000" }
                        GradientStop { position: 1.0; color: "#28000000" }
                    }
                }

                // Swallow clicks/scrolls so pointer events don't leak through to thumbnails behind the overlay
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.AllButtons
                    hoverEnabled: true
                    onWheel: function(wheel) { wheel.accepted = true }
                }

                // Draggable left-edge resize handle
                MouseArea {
                    id: inspectorResizeHandle
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    width: 6
                    z: 10
                    cursorShape: Qt.SizeHorCursor
                    property real startGlobalX: 0
                    property real startWidth: 320
                    onPressed: function(mouse) {
                        startGlobalX = mapToItem(window.contentItem, mouse.x, 0).x
                        startWidth = inspectorOverlay.panelWidth
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed) return
                        var curX = mapToItem(window.contentItem, mouse.x, 0).x
                        var delta = startGlobalX - curX
                        inspectorOverlay.panelWidth = Math.max(240, Math.min(640, startWidth + delta))
                    }
                    onReleased: window.scheduleSaveSettings()
                }

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 0

                        TabBar {
                            id: inspectorTabBar
                            Layout.fillWidth: true
                            currentIndex: window.inspectorTab
                            onCurrentIndexChanged: window.inspectorTab = currentIndex

                            TabButton { text: qsTr("Properties") }
                            TabButton { text: qsTr("Location") }
                            TabButton { text: qsTr("People") }
                        }

                        ToolButton {
                            id: pinInspectorBtn
                            text: "📌"
                            font.pixelSize: Math.round(13 * appController.uiFontScale)
                            checkable: true
                            checked: window.inspectorPinned
                            opacity: window.inspectorPinned ? 1.0 : 0.65
                            ToolTip.text: window.inspectorPinned
                                          ? "Unpin panel (float over view)"
                                          : "Pin panel to right (resize view)"
                            ToolTip.visible: hovered
                            onToggled: window.inspectorPinned = checked
                            background: Rectangle {
                                radius: 4
                                color: window.inspectorPinned
                                       ? "#dbeafe"
                                       : (pinInspectorBtn.hovered ? "#e2e8f0" : "transparent")
                                border.color: window.inspectorPinned ? "#60a5fa" : "transparent"
                                border.width: window.inspectorPinned ? 1 : 0
                            }
                        }

                        ToolButton {
                            text: "×"
                            font.bold: true
                            font.pixelSize: Math.round(15 * appController.uiFontScale)
                            ToolTip.text: qsTr("Close panel")
                            ToolTip.visible: hovered
                            onClicked: window.inspectorVisible = false
                        }
                    }

                    StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: inspectorTabBar.currentIndex

                    // 0: Properties (EXIF + File / Video Metadata)
                    ScrollView {
                        padding: 12
                        contentWidth: availableWidth
                        ColumnLayout {
                            width: parent.width
                            spacing: 6

                            Label {
                                text: window.activeMediaItem ? window.activeMediaItem.filename : qsTr("No item selected")
                                font.bold: true
                                font.pixelSize: Math.round(14 * appController.uiFontScale)
                                color: "#0f172a"
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }

                            Label {
                                visible: window.activeMediaItem === null
                                text: qsTr("Click a photo or video to view its EXIF and file properties.")
                                color: "#64748b"
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }

                            GridLayout {
                                visible: window.activeMediaItem !== null
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 5
                                Layout.fillWidth: true

                                Label { text: qsTr("Type:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { text: (window.activeMetadata.fileType || "") + (window.activeMetadata.fileExtension ? (" (" + window.activeMetadata.fileExtension + ")") : ""); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true; wrapMode: Text.Wrap }

                                Label { visible: !!window.activeMetadata.dimensions; text: qsTr("Dimensions:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.dimensions; text: window.activeMetadata.dimensions || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.fileSizeText; text: qsTr("File Size:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.fileSizeText; text: window.activeMetadata.fileSizeText || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.displayDate; text: qsTr("Date Taken:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.displayDate; text: window.activeMetadata.displayDate || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.camera; text: qsTr("Camera:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.camera; text: window.activeMetadata.camera || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true; wrapMode: Text.Wrap }

                                Label { visible: !!window.activeMetadata.focalLength; text: qsTr("Focal Length:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.focalLength; text: (window.activeMetadata.focalLength || "") + (window.activeMetadata.focalLength35mm ? (" (" + window.activeMetadata.focalLength35mm + qsTr(" eq)")) : ""); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.aperture; text: qsTr("Aperture:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.aperture; text: window.activeMetadata.aperture || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.shutterSpeed; text: qsTr("Exposure:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.shutterSpeed; text: window.activeMetadata.shutterSpeed || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.iso; text: qsTr("ISO:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.iso; text: window.activeMetadata.iso || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.videoCodec; text: qsTr("Video Codec:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.videoCodec; text: window.activeMetadata.videoCodec || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.duration; text: qsTr("Duration:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.duration; text: window.activeMetadata.duration || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { visible: !!window.activeMetadata.hasGps; text: qsTr("GPS:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { visible: !!window.activeMetadata.hasGps; text: window.activeMetadata.gpsText || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true }

                                Label { text: qsTr("Folder:"); font.bold: true; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#475569" }
                                Label { text: window.activeMetadata.folderName || ""; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#0f172a"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            }

                            Label {
                                visible: window.activeMediaItem !== null
                                text: window.activeMediaItem ? (qsTr("Path: ") + window.activeMediaItem.fullPath) : ""
                                color: "#64748b"
                                font.pixelSize: Math.round(10 * appController.uiFontScale)
                                wrapMode: Text.WrapAnywhere
                                Layout.topMargin: 8
                                Layout.fillWidth: true
                            }
                        }
                    }

                    // 1: Location (Embedded OpenStreetMap — supports single & multi-selection pins)
                    Item {
                        id: locationTabItem
                        readonly property bool hasAnyGeoPin: window.selectedGeoPins.length > 0
                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 0

                            OsmMapView {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                visible: locationTabItem.hasAnyGeoPin
                                hasLocation: locationTabItem.hasAnyGeoPin
                                pins: window.selectedGeoPins
                                latitude: window.selectedGeoPins.length > 0 ? window.selectedGeoPins[0].lat : 0.0
                                longitude: window.selectedGeoPins.length > 0 ? window.selectedGeoPins[0].lon : 0.0
                                recenterTooltip: window.selectedGeoPins.length > 1
                                                 ? qsTr("Fit selected locations")
                                                 : qsTr("Re-center on photo")
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                visible: !locationTabItem.hasAnyGeoPin

                                ColumnLayout {
                                    anchors.centerIn: parent
                                    width: parent.width - 24
                                    spacing: 8
                                    Label { text: qsTr("📍 Location"); font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); Layout.alignment: Qt.AlignHCenter }
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        wrapMode: Text.Wrap
                                        text: window.activeMediaItem
                                              ? qsTr("No GPS coordinates embedded in this item.")
                                              : qsTr("Select a photo or video to view its location on OpenStreetMap.")
                                        color: "#64748b"
                                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                                    }
                                    StyledButton {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: qsTr("Open Full Map View")
                                        onClicked: {
                                            editOverlay.visible = false
                                            mapOverlay.openAll()
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                visible: locationTabItem.hasAnyGeoPin
                                Layout.fillWidth: true
                                Layout.preferredHeight: 38
                                color: "#eef1f5"
                                border.color: "#cbd5e1"
                                border.width: 1

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    spacing: 6

                                    Label {
                                        text: window.selectedGeoPins.length > 1
                                              ? qsTr("%1 geotagged items").arg(window.selectedGeoPins.length)
                                              : (window.activeMetadata.gpsText
                                                 ? window.activeMetadata.gpsText
                                                 : (window.selectedGeoPins.length === 1
                                                    ? (window.selectedGeoPins[0].lat.toFixed(5) + ", " + window.selectedGeoPins[0].lon.toFixed(5))
                                                    : ""))
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        color: "#334155"
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }

                                    Button {
                                        text: qsTr("Map View")
                                        ToolTip.text: qsTr("Open in full interactive Map View")
                                        ToolTip.visible: hovered
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        onClicked: {
                                            var p = window.selectedGeoPins.length > 0 ? window.selectedGeoPins[0] : null
                                            if (p) {
                                                editOverlay.visible = false
                                                mapOverlay.openAtLocation(p.lat, p.lon, 15, window.activeMediaItem)
                                            }
                                        }
                                    }

                                    Button {
                                        text: qsTr("Browser")
                                        ToolTip.text: qsTr("Open coordinates on openstreetmap.org")
                                        ToolTip.visible: hovered
                                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                                        onClicked: {
                                            var p = window.selectedGeoPins.length > 0 ? window.selectedGeoPins[0] : null
                                            if (p) {
                                                appController.openExternalUrl("https://www.openstreetmap.org/?mlat=" + p.lat + "&mlon=" + p.lon + "#map=15/" + p.lat + "/" + p.lon)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // 2: People
                    Item {
                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 8
                            Label { text: qsTr("👤 People"); font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); Layout.alignment: Qt.AlignHCenter }
                            Label {
                                text: window.activeMediaItem ? qsTr("No faces detected.") : qsTr("Select a photo or video to view people.")
                                color: "#64748b"
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                            }
                        }
                    }
                }
            }
        }
        }
    }

    // Context Menu for Collection Folders / Albums
    Menu {
        id: collectionContextMenu
        width: 280
        property var targetColId: 0
        property string targetColType: ""
        property string targetColName: ""
        property string targetSourcePath: ""
        property int targetItemCount: 0
        property int targetGpsCount: 0
        property string targetDescription: ""
        property bool targetHasCustomDate: false
        property real targetDisplayDateEpoch: 0
        property bool targetIsHidden: false

        MenuItem {
            text: collectionContextMenu.targetColType === "folder" ? qsTr("Rename Folder...") : qsTr("Rename Album...")
            onTriggered: {
                renameCollectionDialog.targetColId = collectionContextMenu.targetColId
                renameCollectionDialog.targetColType = collectionContextMenu.targetColType
                renameCollectionDialog.targetSourcePath = collectionContextMenu.targetSourcePath
                renameField.text = collectionContextMenu.targetColName
                renameCollectionDialog.open()
            }
        }
        MenuItem {
            text: collectionContextMenu.targetColType === "folder"
                  ? qsTr("Set Folder Date...")
                  : qsTr("Edit Album Date...")
            onTriggered: setCollectionDateDialog.openForCollection(
                             collectionContextMenu.targetColId,
                             collectionContextMenu.targetColType,
                             collectionContextMenu.targetColName,
                             collectionContextMenu.targetHasCustomDate,
                             collectionContextMenu.targetDisplayDateEpoch)
        }
        MenuItem {
            text: collectionContextMenu.targetColType === "folder"
                  ? qsTr("Edit Folder Description...")
                  : qsTr("Edit Album Description...")
            onTriggered: editDescriptionDialog.openForCollection(
                             collectionContextMenu.targetColId,
                             collectionContextMenu.targetColType,
                             collectionContextMenu.targetColName,
                             collectionContextMenu.targetDescription)
        }
        MenuItem {
            visible: collectionContextMenu.targetGpsCount > 0
            height: visible ? implicitHeight : 0
            text: qsTr("Show on Map")
            onTriggered: {
                editOverlay.visible = false
                window.lastCollectionId = collectionContextMenu.targetColId
                mapOverlay.openForCollection(collectionContextMenu.targetColId,
                                             collectionContextMenu.targetColType,
                                             collectionContextMenu.targetColName)
            }
        }
        MenuItem {
            visible: collectionContextMenu.targetColType === "folder" && collectionContextMenu.targetSourcePath.length > 0
            height: visible ? implicitHeight : 0
            text: qsTr("Merge into Folder...")
            onTriggered: moveToFolderDialog.openForMerge(collectionContextMenu.targetColId,
                                                         collectionContextMenu.targetColName,
                                                         collectionContextMenu.targetSourcePath)
        }
        MenuItem {
            visible: collectionContextMenu.targetColType === "folder" && collectionContextMenu.targetSourcePath.length > 0
            height: visible ? implicitHeight : 0
            text: qsTr("Go to Folder on Disk")
            onTriggered: appController.openCollectionOnDisk(collectionContextMenu.targetSourcePath)
        }
        MenuItem {
            visible: collectionContextMenu.targetColType === "folder"
            height: visible ? implicitHeight : 0
            text: collectionContextMenu.targetIsHidden ? qsTr("Show Folder") : qsTr("Hide Folder")
            onTriggered: {
                var nextHidden = !collectionContextMenu.targetIsHidden
                if (nextHidden && !appController.showHidden && window.lastCollectionId === collectionContextMenu.targetColId) {
                    window.lastCollectionId = 0
                }
                appController.setCollectionHidden(collectionContextMenu.targetColId, nextHidden)
            }
        }
        MenuItem {
            visible: collectionContextMenu.targetColType === "folder" && collectionContextMenu.targetSourcePath.length > 0
            height: visible ? implicitHeight : 0
            text: qsTr("Delete Folder (Move to Recycle Bin)...")
            onTriggered: {
                deleteFolderConfirmDialog.targetColId = collectionContextMenu.targetColId
                deleteFolderConfirmDialog.targetColName = collectionContextMenu.targetColName
                deleteFolderConfirmDialog.targetSourcePath = collectionContextMenu.targetSourcePath
                deleteFolderConfirmDialog.targetItemCount = collectionContextMenu.targetItemCount
                deleteFolderConfirmDialog.folderInfo = appController.inspectFolderForDelete(collectionContextMenu.targetSourcePath)
                deleteFolderConfirmDialog.open()
            }
        }
        MenuItem {
            visible: collectionContextMenu.targetColType === "album"
            height: visible ? implicitHeight : 0
            text: qsTr("Delete Album")
            onTriggered: {
                if (collectionContextMenu.targetItemCount > 0) {
                    deleteAlbumConfirmDialog.targetColId = collectionContextMenu.targetColId
                    deleteAlbumConfirmDialog.targetColName = collectionContextMenu.targetColName
                    deleteAlbumConfirmDialog.targetItemCount = collectionContextMenu.targetItemCount
                    deleteAlbumConfirmDialog.open()
                } else {
                    if (window.lastCollectionId === collectionContextMenu.targetColId) {
                        window.lastCollectionId = 0
                    }
                    appController.deleteAlbum(collectionContextMenu.targetColId, collectionContextMenu.targetColName)
                }
            }
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Export to HTML File...")
            onTriggered: exportHtmlDialog.openForCollection(collectionContextMenu.targetColId)
        }
    }

    Dialog {
        id: deleteAlbumConfirmDialog
        property var targetColId: 0
        property string targetColName: ""
        property int targetItemCount: 0
        modal: true
        anchors.centerIn: parent
        width: 450
        padding: 0
        standardButtons: Dialog.NoButton

        onAccepted: {
            if (window.lastCollectionId === targetColId) {
                window.lastCollectionId = 0
            }
            appController.deleteAlbum(targetColId, targetColName)
        }

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: delAlbumLayout.implicitHeight

            ColumnLayout {
                id: delAlbumLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#fef2f2"; border.color: "#fecaca"; border.width: 1
                            Label { anchors.centerIn: parent; text: "🗑"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        Label {
                            text: qsTr("Delete Album")
                            font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 8
                    Label {
                        text: qsTr("Album \"") + deleteAlbumConfirmDialog.targetColName + "\" contains "
                              + deleteAlbumConfirmDialog.targetItemCount
                              + (deleteAlbumConfirmDialog.targetItemCount === 1 ? " item." : " items.")
                        font.bold: true
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        color: "#0f172a"
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("Are you sure you want to delete this album? Your original photos and videos on disk will not be deleted.")
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                        color: "#475569"
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: deleteAlbumConfirmDialog.reject() }
                        StyledButton { variant: "danger"; text: qsTr("Delete Album"); onClicked: deleteAlbumConfirmDialog.accept() }
                    }
                }
            }
        }
    }

    // Move to Folder / Move to New Folder / Merge Folder Dialog
    MoveToFolderDialog {
        id: moveToFolderDialog
        onMoveCompleted: function(res) {
            if (res && (res.moved > 0 || res.queued > 0)) {
                if (!editOverlay.visible) {
                    window.selectedIds = ({})
                    window.selectedItemsList = []
                }
            } else if (editOverlay.visible) {
                editOverlay.forceActiveFocus()
            }
        }
        onClosed: {
            if (editOverlay.visible) {
                editOverlay.forceActiveFocus()
            }
        }
    }

    // Create Subfolder Dialog
    Dialog {
        id: createSubfolderDialog
        property string parentDirPath: ""
        property string parentFolderName: ""
        modal: true
        anchors.centerIn: parent
        width: 450
        padding: 0
        standardButtons: Dialog.NoButton

        onAccepted: {
            var name = subfolderNameField.text.trim()
            if (name.length > 0 && parentDirPath.length > 0) {
                appController.createSubfolder(parentDirPath, name)
            }
        }

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: createSubLayout.implicitHeight

            ColumnLayout {
                id: createSubLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: "📁"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        Label {
                            text: qsTr("New Subfolder")
                            font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 10
                    Label {
                        text: qsTr("Create a new folder inside \"") + createSubfolderDialog.parentFolderName + "\":"
                        font.bold: true
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                        color: "#334155"
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                    StyledTextField {
                        id: subfolderNameField
                        Layout.fillWidth: true
                        placeholderText: qsTr("Subfolder name")
                        Keys.onReturnPressed: if (text.trim().length > 0) createSubfolderDialog.accept()
                        Keys.onEnterPressed: if (text.trim().length > 0) createSubfolderDialog.accept()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: createSubfolderDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Create Folder")
                            enabled: subfolderNameField.text.trim().length > 0
                            onClicked: createSubfolderDialog.accept()
                        }
                    }
                }
            }
        }
    }

    // Delete Folder Confirmation Dialog
    Dialog {
        id: deleteFolderConfirmDialog
        property var targetColId: 0
        property string targetColName: ""
        property string targetSourcePath: ""
        property int targetItemCount: 0
        property var folderInfo: ({ subfolderCount: 0, subfolderNames: [] })
        modal: true
        anchors.centerIn: parent
        width: 490
        padding: 0
        standardButtons: Dialog.NoButton

        onAccepted: {
            if (window.lastCollectionId === targetColId) {
                window.lastCollectionId = 0
            }
            if (appController.deleteFolderOnDisk(targetColId, targetSourcePath)) {
                window.selectedIds = ({})
                window.selectedItemsList = []
            }
        }

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true
            implicitHeight: delFolderLayout.implicitHeight

            ColumnLayout {
                id: delFolderLayout
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Rectangle {
                            width: 34; height: 34; radius: 8
                            color: "#fef2f2"; border.color: "#fecaca"; border.width: 1
                            Label { anchors.centerIn: parent; text: "🗑"; font.pixelSize: Math.round(16 * appController.uiFontScale) }
                        }
                        Label {
                            text: qsTr("Move Folder to Recycle Bin")
                            font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            Layout.fillWidth: true
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.margins: 18
                    spacing: 10
                    Label {
                        text: qsTr("Folder \"") + deleteFolderConfirmDialog.targetColName + qsTr("\" contains ")
                              + deleteFolderConfirmDialog.targetItemCount
                              + (deleteFolderConfirmDialog.targetItemCount === 1 ? qsTr(" indexed item.") : qsTr(" indexed items."))
                        font.bold: true
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        color: "#0f172a"
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: deleteFolderConfirmDialog.targetSourcePath
                        font.pixelSize: Math.round(11 * appController.uiFontScale)
                        color: "#64748b"
                        wrapMode: Text.WrapAnywhere
                        Layout.fillWidth: true
                    }

                    // Prominent Subfolder Warning Card
                    Rectangle {
                        visible: (deleteFolderConfirmDialog.folderInfo.subfolderCount || 0) > 0
                        Layout.fillWidth: true
                        implicitHeight: subWarnCol.implicitHeight + 20
                        radius: 8
                        color: "#fef2f2"
                        border.color: "#fca5a5"
                        border.width: 1

                        ColumnLayout {
                            id: subWarnCol
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 4

                            Label {
                                text: {
                                    var n = deleteFolderConfirmDialog.folderInfo.subfolderCount || 0
                                    return n === 1
                                           ? qsTr("⚠ Warning: This folder contains 1 subfolder which will ALSO be moved to the Recycle Bin:")
                                           : qsTr("⚠ Warning: This folder contains %1 subfolders which will ALSO be moved to the Recycle Bin:").arg(n)
                                }
                                font.bold: true
                                font.pixelSize: Math.round(12 * appController.uiFontScale)
                                color: "#991b1b"
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }

                            Label {
                                text: {
                                    var names = deleteFolderConfirmDialog.folderInfo.subfolderNames || []
                                    var total = deleteFolderConfirmDialog.folderInfo.subfolderCount || 0
                                    var lines = []
                                    for (var i = 0; i < names.length; ++i) {
                                        lines.push("• " + names[i])
                                    }
                                    if (total > names.length) {
                                        lines.push(qsTr("• ...and %1 more").arg(total - names.length))
                                    }
                                    return lines.join("\n")
                                }
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                color: "#7f1d1d"
                                wrapMode: Text.WrapAnywhere
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Label {
                        text: qsTr("Move this entire folder and its contents on disk to the Recycle Bin / Trash?")
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                        color: "#b91c1c"
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: deleteFolderConfirmDialog.reject() }
                        StyledButton { variant: "danger"; text: qsTr("Move to Recycle Bin"); onClicked: deleteFolderConfirmDialog.accept() }
                    }
                }
            }
        }
    }

    // Organize Folder by Date Dialog
    Dialog {
        id: organizeByDateDialog
        property var targetColId: 0
        property string targetColName: ""
        property string targetSourcePath: ""
        property string granularity: "month"
        property var previewData: ({ totalItems: 0, folderCount: 0, folders: [] })

        modal: true
        anchors.centerIn: parent
        width: 500
        height: 480
        padding: 0
        standardButtons: Dialog.NoButton

        function openForFolder(colId, colName, colPath) {
            targetColId = colId
            targetColName = colName || ""
            targetSourcePath = colPath || ""
            granularity = "month"
            granularityCombo.currentIndex = 0
            refreshPreview()
            open()
        }

        function refreshPreview() {
            previewData = appController.previewOrganizeFolderByDate(targetColId, granularity)
        }

        onAccepted: {
            if (targetColId > 0 && targetSourcePath.length > 0) {
                var res = appController.organizeFolderByDate(targetColId, targetSourcePath, granularity)
                if (res && res.moved > 0) {
                    window.selectedIds = ({})
                    window.selectedItemsList = []
                }
            }
        }

        background: Rectangle {
            color: "#f8fafc"
            border.color: "#cbd5e1"
            border.width: 1
            radius: 10
        }

        contentItem: Rectangle {
            color: "#f8fafc"
            radius: 10
            clip: true

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 64
                    color: "#ffffff"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 20
                        anchors.rightMargin: 20
                        spacing: 12
                        Rectangle {
                            width: 38; height: 38; radius: 10
                            color: "#eff6ff"; border.color: "#bfdbfe"; border.width: 1
                            Label { anchors.centerIn: parent; text: "📅"; font.pixelSize: Math.round(18 * appController.uiFontScale) }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                text: qsTr("Split Folder by Date")
                                font.bold: true; font.pixelSize: Math.round(15 * appController.uiFontScale); color: "#0f172a"
                            }
                            Label {
                                text: qsTr("Group files in \"") + organizeByDateDialog.targetColName + qsTr("\" into date subfolders (undoable with Ctrl+Z)")
                                font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#64748b"
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: "#e2e8f0" }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: 18
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label { text: qsTr("Group by:"); font.bold: true; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#334155" }
                        StyledComboBox {
                            id: granularityCombo
                            Layout.fillWidth: true
                            implicitHeight: 36
                            model: [qsTr("Month (YYYY-MM)"), qsTr("Year (YYYY)"), qsTr("Day (YYYY-MM-DD)")]
                            onActivated: function(idx) {
                                organizeByDateDialog.granularity = idx === 1 ? "year" : (idx === 2 ? "day" : "month")
                                organizeByDateDialog.refreshPreview()
                            }
                        }
                    }

                    Label {
                        text: qsTr("Preview: %1 item(s) → %2 subfolder(s)")
                              .arg(organizeByDateDialog.previewData.totalItems || 0)
                              .arg(organizeByDateDialog.previewData.folderCount || 0)
                        font.bold: true
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                        color: "#0f172a"
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: "#ffffff"
                        border.color: "#e2e8f0"
                        border.width: 1
                        radius: 8
                        clip: true

                        ListView {
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 6
                            clip: true
                            model: organizeByDateDialog.previewData.folders || []
                            ScrollBar.vertical: ScrollBar {}
                            delegate: RowLayout {
                                width: ListView.view.width - 14
                                Label { text: "📁 " + modelData.name; font.pixelSize: Math.round(12 * appController.uiFontScale); color: "#1e293b"; Layout.fillWidth: true }
                                Label { text: modelData.count + (modelData.count === 1 ? qsTr(" item") : qsTr(" items")); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 56
                    color: "#ffffff"
                    Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; height: 1; color: "#e2e8f0" }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 20
                        anchors.rightMargin: 20
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        StyledButton { text: qsTr("Cancel"); onClicked: organizeByDateDialog.reject() }
                        StyledButton {
                            variant: "primary"
                            text: qsTr("Organize Files")
                            enabled: (organizeByDateDialog.previewData.totalItems || 0) > 0
                            onClicked: organizeByDateDialog.accept()
                        }
                    }
                }
            }
        }
    }

    // Floating Drag-and-Drop Proxy Badge (lives above SplitView so dragging never clips)
    Item {
        id: mediaDragProxy
        parent: window.contentItem
        x: window.dragOverlayX
        y: window.dragOverlayY
        width: 1
        height: 1
        z: 9999
        visible: window.mediaDragActive
        Drag.active: window.mediaDragActive
        Drag.keys: ["picasa-media-items"]
        Drag.hotSpot.x: 0
        Drag.hotSpot.y: 0

        Rectangle {
            x: 12
            y: -14
            width: dragBadgeLabel.implicitWidth + 20
            height: 28
            radius: 14
            color: "#e61d4ed8"
            border.color: "#ffffff"
            border.width: 1.5

            Label {
                id: dragBadgeLabel
                anchors.centerIn: parent
                text: window.dragItemCount === 1
                      ? qsTr("📁 Move 1 item")
                      : qsTr("📁 Move %1 items").arg(window.dragItemCount)
                color: "#ffffff"
                font.pixelSize: Math.round(12 * appController.uiFontScale)
                font.bold: true
            }
        }
    }

    // Context Menu for Thumbnails
    Menu {
        id: contextMenu
        width: 300
        property var targetItem: null
        property bool hasVisibleItems: false
        property bool hasHiddenItems: false

        function activeSelectionItems() {
            if (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id]) {
                return window.selectedItemsList.slice()
            }
            return contextMenu.targetItem ? [contextMenu.targetItem] : []
        }

        onAboutToShow: {
            var items = activeSelectionItems()
            var anyVisible = false
            var anyHidden = false
            for (var i = 0; i < items.length; ++i) {
                if (items[i] && items[i].isHidden) anyHidden = true
                else if (items[i]) anyVisible = true
            }
            hasVisibleItems = anyVisible
            hasHiddenItems = anyHidden
        }

        MenuItem { text: qsTr("View and Edit"); onTriggered: if (contextMenu.targetItem) editOverlay.openItem(contextMenu.targetItem) }
        MenuItem {
            text: window.selectedItemsList.length > 1 ? (qsTr("Add to Selection (") + window.selectedItemsList.length + ")") : qsTr("Add to Selection")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                for (var i = 0; i < items.length; ++i) {
                    appController.addToTray(items[i])
                }
            }
        }
        Menu {
            id: contextAddToAlbumMenu
            title: window.selectedItemsList.length > 1 ? (qsTr("Add to Album (") + window.selectedItemsList.length + ")") : qsTr("Add to Album")

            Instantiator {
                model: appController.albums
                delegate: MenuItem {
                    text: modelData.name + " (" + modelData.itemCount + ")"
                    onTriggered: {
                        var items = contextMenu.activeSelectionItems()
                        var ids = []
                        for (var i = 0; i < items.length; ++i) {
                            ids.push(items[i].id)
                        }
                        appController.addMediaListToAlbum(modelData.id, ids)
                    }
                }
                onObjectAdded: function(index, object) { contextAddToAlbumMenu.insertItem(index, object) }
                onObjectRemoved: function(index, object) { contextAddToAlbumMenu.removeItem(object) }
            }

            MenuSeparator { visible: appController.albums.length > 0 }
            MenuItem {
                text: qsTr("New Album...")
                onTriggered: {
                    var items = contextMenu.activeSelectionItems()
                    for (var i = 0; i < items.length; ++i) {
                        appController.addToTray(items[i])
                    }
                    newAlbumDialog.linkTrayItems = true
                    newAlbumDialog.open()
                }
            }
        }
        MenuItem {
            visible: contextMenu.targetItem !== null && contextMenu.targetItem.collectionType === "album"
            height: visible ? implicitHeight : 0
            text: (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id])
                  ? ("Remove Selected (" + window.selectedItemsList.length + ") from Album")
                  : "Remove from Album"
            onTriggered: {
                if (!contextMenu.targetItem) return
                var colId = contextMenu.targetItem.collectionId
                var ids = []
                if (window.selectedItemsList.length > 1 && window.selectedIds[contextMenu.targetItem.id]) {
                    for (var i = 0; i < window.selectedItemsList.length; ++i) {
                        if (window.selectedItemsList[i].collectionId === colId) {
                            ids.push(window.selectedItemsList[i].id)
                        }
                    }
                } else {
                    ids.push(contextMenu.targetItem.id)
                }
                appController.removeMediaListFromAlbum(colId, ids)
            }
        }
        MenuSeparator {}
        MenuItem {
            text: (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id])
                  ? (qsTr("Move to Folder... (") + window.selectedItemsList.length + ")   Ctrl+M")
                  : qsTr("Move to Folder...   Ctrl+M")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                if (items.length > 0) moveToFolderDialog.openForMove(items, false)
            }
        }
        MenuItem {
            text: (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id])
                  ? (qsTr("Move to New Folder... (") + window.selectedItemsList.length + ")   Ctrl+Shift+M")
                  : qsTr("Move to New Folder...   Ctrl+Shift+M")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                if (items.length > 0) moveToFolderDialog.openForMove(items, true)
            }
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Rotate Clockwise")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                var ids = []
                for (var i = 0; i < items.length; ++i) ids.push(items[i].id)
                appController.rotateMediaList(ids, 90)
            }
        }
        MenuItem {
            text: qsTr("Rotate Counterclockwise")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                var ids = []
                for (var i = 0; i < items.length; ++i) ids.push(items[i].id)
                appController.rotateMediaList(ids, -90)
            }
        }
        MenuItem {
            text: qsTr("Toggle Star")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                appController.toggleStarList(items)
            }
        }
        MenuItem {
            visible: contextMenu.hasVisibleItems
            height: visible ? implicitHeight : 0
            text: qsTr("Hide")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                var idsToHide = []
                var hiddenMap = {}
                for (var i = 0; i < items.length; ++i) {
                    if (!items[i].isHidden) {
                        idsToHide.push(items[i].id)
                        hiddenMap[items[i].id] = true
                    }
                }
                if (idsToHide.length > 0) {
                    appController.hideMediaList(idsToHide, true)
                }
                if (window.selectedItemsList.length > 0) {
                    if (!appController.showHidden) {
                        var nextSel = []
                        var nextIds = {}
                        for (var k = 0; k < window.selectedItemsList.length; ++k) {
                            var s = window.selectedItemsList[k]
                            if (!hiddenMap[s.id]) {
                                nextSel.push(s)
                                nextIds[s.id] = true
                            }
                        }
                        window.selectedIds = nextIds
                        window.selectedItemsList = nextSel
                        if (window.lastSelectedItem && hiddenMap[window.lastSelectedItem.id]) {
                            window.lastSelectedItem = nextSel.length > 0 ? nextSel[nextSel.length - 1] : null
                        }
                    } else {
                        var updatedSel = []
                        for (var k2 = 0; k2 < window.selectedItemsList.length; ++k2) {
                            var s2 = Object.assign({}, window.selectedItemsList[k2])
                            if (hiddenMap[s2.id]) s2.isHidden = true
                            updatedSel.push(s2)
                        }
                        window.selectedItemsList = updatedSel
                    }
                }
            }
        }
        MenuItem {
            visible: contextMenu.hasHiddenItems
            height: visible ? implicitHeight : 0
            text: qsTr("Unhide")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                var idsToUnhide = []
                var unhiddenMap = {}
                for (var i = 0; i < items.length; ++i) {
                    if (items[i].isHidden) {
                        idsToUnhide.push(items[i].id)
                        unhiddenMap[items[i].id] = true
                    }
                }
                if (idsToUnhide.length > 0) {
                    appController.hideMediaList(idsToUnhide, false)
                }
                if (window.selectedItemsList.length > 0) {
                    var updatedSel = []
                    for (var k = 0; k < window.selectedItemsList.length; ++k) {
                        var s = Object.assign({}, window.selectedItemsList[k])
                        if (unhiddenMap[s.id]) s.isHidden = false
                        updatedSel.push(s)
                    }
                    window.selectedItemsList = updatedSel
                }
            }
        }
        MenuSeparator {}
        MenuItem {
            text: (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id])
                  ? (qsTr("Share (") + window.selectedItemsList.length + ")...")
                  : qsTr("Share...")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                if (items.length > 0) appController.shareItems(items)
            }
        }
        MenuItem { text: qsTr("Locate on Disk"); onTriggered: if (contextMenu.targetItem) appController.locateOnDisk(contextMenu.targetItem.fullPath) }
        MenuItem {
            text: (window.selectedItemsList.length > 1 && contextMenu.targetItem && window.selectedIds[contextMenu.targetItem.id])
                  ? (qsTr("Move to Recycle Bin (") + window.selectedItemsList.length + ")   Ctrl+D")
                  : qsTr("Move to Recycle Bin   Ctrl+D")
            onTriggered: {
                var items = contextMenu.activeSelectionItems()
                if (items.length > 1 || (items.length === 1 && window.selectedIds[items[0].id])) {
                    window.selectedIds = ({})
                    window.selectedItemsList = []
                    window.lastSelectedItem = null
                }
                appController.deleteItemsFromDisk(items)
            }
        }
    }

    // Compact Bottom Controls & Status Bar
    footer: ColumnLayout {
        spacing: 0

        // Slim Zoom & Inspector Controls Bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            color: "#eef1f5"

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: "#cbd5e1"
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 10
                spacing: 8

                Label {
                    text: {
                        var n = window.selectedItemsList.length
                        if (n === 1) {
                            var item = window.selectedItemsList[0]
                            var path = item ? (item.fullPath || item.filename || "") : ""
                            return path.length > 0 ? (qsTr("1 selected  •  ") + path) : qsTr("1 selected")
                        }
                        return n > 1 ? (n + qsTr(" selected")) : ""
                    }
                    color: "#334155"
                    font: statusBarTextLabel.font
                    elide: Text.ElideMiddle
                    verticalAlignment: Text.AlignVCenter
                    Layout.alignment: Qt.AlignVCenter
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }

                Label {
                    id: statusBarTextLabel
                    text: appController.statusText
                    color: "#334155"
                    font.pixelSize: Math.round(12 * window.fontScale)
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                    Layout.alignment: Qt.AlignVCenter
                }

                ToolSeparator {
                    Layout.alignment: Qt.AlignVCenter
                }

                // Segmented Fit / Fill / 1:1 controls (shown when viewing a media item)
                Rectangle {
                    visible: editOverlay.visible
                    Layout.alignment: Qt.AlignVCenter
                    implicitWidth: zoomModeRow.implicitWidth + 4
                    implicitHeight: 24
                    radius: 5
                    color: "#e2e8f0"
                    border.color: "#cbd5e1"
                    border.width: 1

                    RowLayout {
                        id: zoomModeRow
                        anchors.fill: parent
                        anchors.margins: 2
                        spacing: 2

                        // Fit
                        Rectangle {
                            property bool active: editOverlay.fitMode
                            implicitWidth: fitBtnLabel.implicitWidth + 14
                            Layout.fillHeight: true
                            radius: 3
                            color: active ? "#ffffff" : (fitBtnArea.containsMouse ? "#f1f5f9" : "transparent")
                            border.color: active ? "#94a3b8" : "transparent"
                            border.width: active ? 1 : 0

                            Label {
                                id: fitBtnLabel
                                anchors.centerIn: parent
                                text: qsTr("Fit")
                                font.pixelSize: Math.round(11 * window.fontScale)
                                font.bold: parent.active
                                color: parent.active ? "#1d4ed8" : "#334155"
                            }
                            MouseArea {
                                id: fitBtnArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: editOverlay.setFitMode()
                            }
                        }

                        // Fill (fills width of screen, cropping top/bottom if needed)
                        Rectangle {
                            property bool active: editOverlay.fillMode
                            implicitWidth: fillBtnLabel.implicitWidth + 14
                            Layout.fillHeight: true
                            radius: 3
                            color: active ? "#ffffff" : (fillBtnArea.containsMouse ? "#f1f5f9" : "transparent")
                            border.color: active ? "#94a3b8" : "transparent"
                            border.width: active ? 1 : 0

                            Label {
                                id: fillBtnLabel
                                anchors.centerIn: parent
                                text: qsTr("Fill")
                                font.pixelSize: Math.round(11 * window.fontScale)
                                font.bold: parent.active
                                color: parent.active ? "#1d4ed8" : "#334155"
                            }
                            MouseArea {
                                id: fillBtnArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: editOverlay.setFillMode()
                            }
                        }

                        // 1:1 (photos only)
                        Rectangle {
                            visible: !editOverlay.isVideo
                            property bool active: !editOverlay.fitMode && !editOverlay.fillMode && Math.abs(editOverlay.zoomFactor - 1.0) < 0.02
                            implicitWidth: oneToOneLabel.implicitWidth + 14
                            Layout.fillHeight: true
                            radius: 3
                            color: active ? "#ffffff" : (oneToOneArea.containsMouse ? "#f1f5f9" : "transparent")
                            border.color: active ? "#94a3b8" : "transparent"
                            border.width: active ? 1 : 0

                            Label {
                                id: oneToOneLabel
                                anchors.centerIn: parent
                                text: "1:1"
                                font.pixelSize: Math.round(11 * window.fontScale)
                                font.bold: parent.active
                                color: parent.active ? "#1d4ed8" : "#334155"
                            }
                            MouseArea {
                                id: oneToOneArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: editOverlay.setOneToOne()
                            }
                        }
                    }
                }

                Label {
                    text: qsTr("Zoom:")
                    color: "#334155"
                    opacity: zoomSlider.enabled ? 1.0 : 0.45
                    font.pixelSize: Math.round(12 * window.fontScale)
                    verticalAlignment: Text.AlignVCenter
                    Layout.alignment: Qt.AlignVCenter
                }

                Slider {
                    id: zoomSlider
                    Layout.preferredWidth: 118
                    Layout.preferredHeight: 24
                    Layout.alignment: Qt.AlignVCenter
                    enabled: editOverlay.visible ? !editOverlay.isVideo : !mapOverlay.visible
                    opacity: enabled ? 1.0 : 0.45
                    from: editOverlay.visible ? 0.1 : 110
                    to: editOverlay.visible ? 4.0 : 320
                    value: editOverlay.visible ? editOverlay.effectiveScale() : window.thumbZoomValue
                    onMoved: {
                        if (editOverlay.visible) {
                            if (!editOverlay.isVideo) {
                                editOverlay.applyZoom(value, false, 0, 0)
                            }
                        } else {
                            window.thumbZoomValue = value
                        }
                    }

                    background: Rectangle {
                        x: zoomSlider.leftPadding
                        y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - height / 2
                        width: zoomSlider.availableWidth
                        height: 4
                        radius: 2
                        color: "#cbd5e1"

                        Rectangle {
                            width: zoomSlider.visualPosition * parent.width
                            height: parent.height
                            radius: 2
                            color: "#2563eb"
                        }
                    }

                    handle: Rectangle {
                        x: zoomSlider.leftPadding + zoomSlider.visualPosition * (zoomSlider.availableWidth - width)
                        y: zoomSlider.topPadding + zoomSlider.availableHeight / 2 - height / 2
                        width: 14
                        height: 14
                        radius: 7
                        color: zoomSlider.pressed ? "#eff6ff" : "#ffffff"
                        border.color: zoomSlider.pressed ? "#1d4ed8" : "#2563eb"
                        border.width: 2
                    }
                }

                Label {
                    visible: editOverlay.visible && !editOverlay.isVideo
                    color: "#475569"
                    font.pixelSize: Math.round(12 * window.fontScale)
                    Layout.preferredWidth: 38
                    horizontalAlignment: Text.AlignRight
                    verticalAlignment: Text.AlignVCenter
                    Layout.alignment: Qt.AlignVCenter
                    text: Math.round(editOverlay.effectiveScale() * 100) + "%"
                }

                ToolSeparator {
                    Layout.alignment: Qt.AlignVCenter
                }

                ToolButton {
                    text: "ℹ"
                    ToolTip.text: qsTr("Properties")
                    ToolTip.visible: hovered
                    checkable: true
                    checked: window.inspectorVisible && window.inspectorTab === 0
                    onClicked: window.toggleInspector(0)
                }
                ToolButton {
                    text: "📍"
                    ToolTip.text: qsTr("Location")
                    ToolTip.visible: hovered
                    checkable: true
                    checked: window.inspectorVisible && window.inspectorTab === 1
                    onClicked: window.toggleInspector(1)
                }
                ToolButton {
                    text: "👤"
                    ToolTip.text: qsTr("People")
                    ToolTip.visible: hovered
                    checkable: true
                    checked: window.inspectorVisible && window.inspectorTab === 2
                    onClicked: window.toggleInspector(2)
                }
            }
        }
    }

    // Floating callout preview overlay shown below a hovered selection tray item
    Item {
        id: trayHoverCallout
        parent: window.contentItem
        z: 9999
        visible: activeItem !== null
        width: 248
        height: calloutArrow.height + calloutCard.implicitHeight

        property var activeItem: null
        property var itemMeta: ({})
        property real arrowCenterX: width / 2

        function showFor(anchorItem, mediaData) {
            if (!anchorItem || !mediaData) return
            activeItem = mediaData
            itemMeta = appController.getMediaMetadata(mediaData.fullPath, mediaData.mediaType)
            var pt = anchorItem.mapToItem(window.contentItem, anchorItem.width / 2, anchorItem.height)
            var desiredX = pt.x - width / 2
            var clampedX = Math.max(8, Math.min(desiredX, window.width - width - 8))
            x = clampedX
            y = pt.y + 4
            arrowCenterX = Math.max(18, Math.min(pt.x - clampedX, width - 18))
            calloutArrow.requestPaint()
        }

        function hideFor(mediaId) {
            if (activeItem && activeItem.id === mediaId) {
                activeItem = null
                itemMeta = ({})
            }
        }

        // Upward callout pointer triangle
        Canvas {
            id: calloutArrow
            x: Math.round(trayHoverCallout.arrowCenterX - width / 2)
            y: 0
            width: 18
            height: 10
            z: 2
            antialiasing: true
            onPaint: {
                var ctx = getContext("2d")
                ctx.clearRect(0, 0, width, height)
                ctx.beginPath()
                ctx.moveTo(1, height)
                ctx.lineTo(width / 2, 1)
                ctx.lineTo(width - 1, height)
                ctx.closePath()
                ctx.fillStyle = "#ffffff"
                ctx.fill()
                ctx.beginPath()
                ctx.moveTo(1, height)
                ctx.lineTo(width / 2, 1)
                ctx.lineTo(width - 1, height)
                ctx.strokeStyle = "#94a3b8"
                ctx.lineWidth = 1.2
                ctx.stroke()
            }
        }

        // Callout card body
        Rectangle {
            id: calloutCard
            anchors.top: calloutArrow.bottom
            anchors.topMargin: -1
            width: parent.width
            implicitHeight: calloutContent.implicitHeight + 18
            height: implicitHeight
            radius: 8
            color: "#ffffff"
            border.color: "#94a3b8"
            border.width: 1

            ColumnLayout {
                id: calloutContent
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 9
                spacing: 6

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 168
                    radius: 5
                    color: "#0f172a"
                    clip: true

                    Image {
                        anchors.fill: parent
                        anchors.margins: 2
                        source: trayHoverCallout.activeItem ? trayHoverCallout.activeItem.thumbUrl : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        rotation: (trayHoverCallout.activeItem && trayHoverCallout.activeItem.rotation)
                                  ? trayHoverCallout.activeItem.rotation : 0
                    }

                    Rectangle {
                        visible: !!(trayHoverCallout.activeItem && trayHoverCallout.activeItem.mediaType === 1)
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        anchors.margins: 6
                        radius: 4
                        color: "#cc0f172a"
                        width: calloutVidLbl.implicitWidth + 10
                        height: 18

                        Label {
                            id: calloutVidLbl
                            anchors.centerIn: parent
                            text: trayHoverCallout.itemMeta.duration
                                  ? ("▶ " + trayHoverCallout.itemMeta.duration)
                                  : qsTr("▶ Video")
                            color: "#ffffff"
                            font.pixelSize: Math.round(10 * appController.uiFontScale)
                            font.bold: true
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: trayHoverCallout.activeItem ? (trayHoverCallout.activeItem.filename || "") : ""
                    font.bold: true
                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                    color: "#0f172a"
                    elide: Text.ElideMiddle
                }

                Label {
                    Layout.fillWidth: true
                    visible: !!text
                    text: trayHoverCallout.itemMeta.displayDate || ""
                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                    color: "#475569"
                    elide: Text.ElideRight
                }

                Label {
                    Layout.fillWidth: true
                    visible: !!text
                    text: {
                        var parts = []
                        if (trayHoverCallout.itemMeta.dimensions) parts.push(trayHoverCallout.itemMeta.dimensions)
                        if (trayHoverCallout.itemMeta.fileSizeText) parts.push(trayHoverCallout.itemMeta.fileSizeText)
                        return parts.join("  •  ")
                    }
                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                    color: "#64748b"
                    elide: Text.ElideRight
                }

                Label {
                    Layout.fillWidth: true
                    visible: !!text
                    text: (trayHoverCallout.activeItem && trayHoverCallout.activeItem.collectionName)
                          ? ("📁 " + trayHoverCallout.activeItem.collectionName)
                          : (trayHoverCallout.itemMeta.folderName ? ("📁 " + trayHoverCallout.itemMeta.folderName) : "")
                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                    color: "#64748b"
                    elide: Text.ElideRight
                }
            }
        }
    }

    // Full-window Photo Collage Maker overlay (launched via Tools -> Create Collage from Tray...)
    CollageOverlay {
        id: collageOverlay
        anchors.fill: parent
        z: 50
        onVisibleChanged: {
            if (visible) galleryView.stopAllScrolling()
            appController.setIdleThumbnailsPaused(visible || editOverlay.visible || mapOverlay.visible)
        }
        onClosed: {
            galleryView.forceActiveFocus()
        }
    }
}
