import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia

Rectangle {
    id: root
    color: "#e2e6eb"
    visible: false
    focus: visible

    property var currentItem: null
    property var collectionItems: []
    property int currentIndex: -1
    property var metadata: ({})
    property bool isVideo: currentItem !== null && currentItem.mediaType === 1
    property bool showBasicFixes: false

    // Non-destructive edit state
    property real brightness: 0.0
    property real contrast: 1.0
    property real fillLight: 0.0
    property real highlights: 0.0
    property real shadows: 0.0
    property real saturation: 0.0
    property real warmth: 0.0
    property bool feelingLucky: false
    property bool autoContrast: false
    property bool autoColor: false
    property bool grayscale: false
    property int userRotation: 0

    // Undo / Redo stacks
    property var undoStack: []
    property var redoStack: []

    // Zoom state
    property bool fitMode: true
    property bool fillMode: false
    // Session-wide Fit/Fill preference preserved across items (even after free zoom / 1:1).
    // Intentionally not persisted across app restarts.
    property bool preferredFillMode: false
    property bool pendingFillRecenter: false
    property real zoomFactor: 1.0
    property bool hasUserPanned: false
    property bool hasUserZoomed: false
    property bool shortcutsEnabled: true

    // Computed media URL (debounced via renderToken for smooth slider dragging)
    property string activeImageUrl: ""

    signal closed()
    signal itemChanged(var item)
    signal requestMoveItem(var item)

    onVisibleChanged: {
        if (!visible) {
            videoPlayer.stop()
            videoPlayer.source = ""
        }
    }

    Connections {
        target: appController
        function onMediaMetadataReady(fullPath, meta) {
            if (root.visible && root.currentItem && root.currentItem.fullPath === fullPath) {
                root.metadata = meta
            }
        }
    }

    MediaPlayer {
        id: videoPlayer
        audioOutput: AudioOutput {
            id: videoAudio
            volume: 1.0
            muted: false
        }
        videoOutput: videoSurface
    }

    function formatMs(ms) {
        var totalSec = Math.max(0, Math.floor(ms / 1000))
        var m = Math.floor(totalSec / 60)
        var s = totalSec % 60
        return m + ":" + (s < 10 ? "0" + s : s)
    }

    Timer {
        id: renderDebounce
        interval: 60
        onTriggered: root.updateImageUrl()
    }

    function scheduleRender() {
        renderDebounce.restart()
    }

    function buildEditState() {
        return {
            brightness: brightness,
            contrast: contrast,
            fillLight: fillLight,
            highlights: highlights,
            shadows: shadows,
            saturation: saturation,
            warmth: warmth,
            feelingLucky: feelingLucky,
            autoContrast: autoContrast,
            autoColor: autoColor,
            grayscale: grayscale
        }
    }

    function pushUndoState() {
        var stack = undoStack.slice()
        stack.push(buildEditState())
        if (stack.length > 30) stack.shift()
        undoStack = stack
        redoStack = []
    }

    function applyEditState(st) {
        brightness = st.brightness !== undefined ? st.brightness : 0.0
        contrast = st.contrast !== undefined ? st.contrast : 1.0
        fillLight = st.fillLight !== undefined ? st.fillLight : 0.0
        highlights = st.highlights !== undefined ? st.highlights : 0.0
        shadows = st.shadows !== undefined ? st.shadows : 0.0
        saturation = st.saturation !== undefined ? st.saturation : 0.0
        warmth = st.warmth !== undefined ? st.warmth : 0.0
        feelingLucky = !!st.feelingLucky
        autoContrast = !!st.autoContrast
        autoColor = !!st.autoColor
        grayscale = !!st.grayscale
        updateImageUrl()
    }

    function undoEdit() {
        if (undoStack.length === 0) return
        var rStack = redoStack.slice()
        rStack.push(buildEditState())
        redoStack = rStack
        var uStack = undoStack.slice()
        var prev = uStack.pop()
        undoStack = uStack
        applyEditState(prev)
    }

    function redoEdit() {
        if (redoStack.length === 0) return
        var uStack = undoStack.slice()
        uStack.push(buildEditState())
        undoStack = uStack
        var rStack = redoStack.slice()
        var next = rStack.pop()
        redoStack = rStack
        applyEditState(next)
    }

    function updateImageUrl() {
        if (!currentItem) {
            activeImageUrl = ""
            return
        }
        var base = currentItem.mediaUrlBase ? currentItem.mediaUrlBase : ("image://media/" + encodeURIComponent(currentItem.fullPath))
        var qs = "?b=" + brightness.toFixed(3)
               + "&c=" + contrast.toFixed(3)
               + "&fl=" + fillLight.toFixed(3)
               + "&hl=" + highlights.toFixed(3)
               + "&sh=" + shadows.toFixed(3)
               + "&sat=" + saturation.toFixed(3)
               + "&t=" + warmth.toFixed(3)
               + "&lucky=" + (feelingLucky ? "1" : "0")
               + "&ac=" + (autoContrast ? "1" : "0")
               + "&acl=" + (autoColor ? "1" : "0")
               + "&bw=" + (grayscale ? "1" : "0")
               + "&rot=" + (((userRotation % 360) + 360) % 360)
        activeImageUrl = base + qs
    }

    function computeFitScale() {
        if (mainImage.sourceSize.width <= 0 || mainImage.sourceSize.height <= 0) return 1.0
        var availW = Math.max(64, canvasFlickable.width - 36)
        var availH = Math.max(64, canvasFlickable.height - 36)
        return Math.min(availW / mainImage.sourceSize.width, availH / mainImage.sourceSize.height)
    }

    function computeFillScale() {
        if (mainImage.sourceSize.width <= 0 || canvasFlickable.width <= 0) return 1.0
        return Math.max(64, canvasFlickable.width) / mainImage.sourceSize.width
    }

    function effectiveScale() {
        if (fitMode) return computeFitScale()
        if (fillMode) return computeFillScale()
        return zoomFactor
    }

    function centerFillViewport() {
        Qt.callLater(function() {
            if (!root.fillMode) return
            canvasFlickable.cancelFlick()
            canvasFlickable.contentX = Math.max(0, (canvasFlickable.contentWidth - canvasFlickable.width) / 2.0)
            canvasFlickable.contentY = Math.max(0, (canvasFlickable.contentHeight - canvasFlickable.height) / 2.0)
        })
    }

    function setFitMode() {
        preferredFillMode = false
        fitMode = true
        fillMode = false
        pendingFillRecenter = false
        hasUserPanned = false
        hasUserZoomed = false
        canvasFlickable.cancelFlick()
        canvasFlickable.contentX = 0
        canvasFlickable.contentY = 0
    }

    function setFillMode() {
        preferredFillMode = true
        fitMode = false
        fillMode = true
        pendingFillRecenter = false
        hasUserPanned = false
        hasUserZoomed = false
        centerFillViewport()
    }

    function setOneToOne() {
        applyZoom(1.0, false, 0, 0)
    }

    // Zoom to newScale while anchoring a specific image point (u, v) to viewport point (viewX, viewY).
    // If useCursorAnchor is true, preserves the image point currently under (viewX, viewY).
    // Otherwise, on a fresh image (not yet panned/wheel-zoomed) zooms around (0.5, 1/3) of the image;
    // once panned/zoomed, zooms toward the center of the current viewport.
    function applyZoom(newScale, useCursorAnchor, viewX, viewY) {
        if (mainImage.status !== Image.Ready) return
        var clampedScale = Math.max(0.1, Math.min(4.0, newScale))
        var srcW = mainImage.sourceSize.width
        var srcH = mainImage.sourceSize.height
        var viewW = canvasFlickable.width
        var viewH = canvasFlickable.height

        if (srcW <= 0 || srcH <= 0 || viewW <= 0 || viewH <= 0) {
            return
        }

        var oldScale = effectiveScale()
        var oldScaledW = srcW * oldScale
        var oldScaledH = srcH * oldScale
        var oldPad = fillMode ? 0 : 36
        var oldContentW = Math.max(viewW, oldScaledW + oldPad)
        var oldContentH = Math.max(viewH, oldScaledH + oldPad)
        var oldImgLeft = (oldContentW - oldScaledW) / 2.0
        var oldImgTop = (oldContentH - oldScaledH) / 2.0

        var u = 0.5
        var v = 1.0 / 3.0
        var targetViewX = viewW * 0.5
        var targetViewY = viewH * 0.5

        if (useCursorAnchor) {
            targetViewX = viewX
            targetViewY = viewY
            u = (canvasFlickable.contentX + viewX - oldImgLeft) / Math.max(1.0, oldScaledW)
            v = (canvasFlickable.contentY + viewY - oldImgTop) / Math.max(1.0, oldScaledH)
            u = Math.max(0.0, Math.min(1.0, u))
            v = Math.max(0.0, Math.min(1.0, v))
            hasUserZoomed = true
        } else if (hasUserPanned || hasUserZoomed) {
            u = (canvasFlickable.contentX + viewW * 0.5 - oldImgLeft) / Math.max(1.0, oldScaledW)
            v = (canvasFlickable.contentY + viewH * 0.5 - oldImgTop) / Math.max(1.0, oldScaledH)
            u = Math.max(0.0, Math.min(1.0, u))
            v = Math.max(0.0, Math.min(1.0, v))
        }

        fitMode = false
        fillMode = false
        pendingFillRecenter = false
        zoomFactor = clampedScale

        var newScaledW = srcW * clampedScale
        var newScaledH = srcH * clampedScale
        var newContentW = Math.max(viewW, newScaledW + 36)
        var newContentH = Math.max(viewH, newScaledH + 36)
        var newImgLeft = (newContentW - newScaledW) / 2.0
        var newImgTop = (newContentH - newScaledH) / 2.0

        var maxX = Math.max(0.0, newContentW - viewW)
        var maxY = Math.max(0.0, newContentH - viewH)
        var desiredX = newImgLeft + u * newScaledW - targetViewX
        var desiredY = newImgTop + v * newScaledH - targetViewY

        canvasFlickable.cancelFlick()
        canvasFlickable.contentX = Math.max(0.0, Math.min(maxX, desiredX))
        canvasFlickable.contentY = Math.max(0.0, Math.min(maxY, desiredY))
    }

    function openItem(item) {
        if (!item) return
        currentItem = item
        if (item.collectionId !== undefined) {
            collectionItems = appController.galleryModel.itemsForCollection(item.collectionId)
        } else {
            collectionItems = [item]
        }

        var idx = -1
        for (var i = 0; i < collectionItems.length; ++i) {
            if (collectionItems[i].id === item.id) {
                idx = i
                break
            }
        }
        currentIndex = idx
        loadItemState(item)
        visible = true
        forceActiveFocus()
        if (currentIndex >= 0) {
            filmstripView.positionViewAtIndex(currentIndex, ListView.Center)
        }
    }

    function selectIndex(idx) {
        if (idx < 0 || idx >= collectionItems.length) return
        currentIndex = idx
        currentItem = collectionItems[idx]
        loadItemState(currentItem)
        filmstripView.positionViewAtIndex(currentIndex, ListView.Center)
    }

    function loadItemState(item) {
        videoPlayer.stop()
        if (item && item.mediaType === 1) {
            var p = item.fullPath.replace(/\\/g, "/")
            videoPlayer.source = (p.startsWith("/") ? "file://" : "file:///") + p
        } else {
            videoPlayer.source = ""
        }

        var prevImageUrl = activeImageUrl
        userRotation = item.rotation ? item.rotation : 0
        undoStack = []
        redoStack = []
        fitMode = !preferredFillMode
        fillMode = preferredFillMode
        pendingFillRecenter = preferredFillMode && !isVideo
        zoomFactor = 1.0
        hasUserPanned = false
        hasUserZoomed = false
        canvasFlickable.cancelFlick()
        canvasFlickable.contentX = 0
        canvasFlickable.contentY = 0

        var parsed = {}
        if (item.editStackJson && item.editStackJson.length > 0) {
            try { parsed = JSON.parse(item.editStackJson) } catch (e) { parsed = {} }
        }
        brightness = parsed.brightness !== undefined ? parsed.brightness : 0.0
        contrast = parsed.contrast !== undefined ? parsed.contrast : 1.0
        fillLight = parsed.fillLight !== undefined ? parsed.fillLight : 0.0
        highlights = parsed.highlights !== undefined ? parsed.highlights : 0.0
        shadows = parsed.shadows !== undefined ? parsed.shadows : 0.0
        saturation = parsed.saturation !== undefined ? parsed.saturation : 0.0
        warmth = parsed.warmth !== undefined ? parsed.warmth : 0.0
        feelingLucky = !!parsed.feelingLucky
        autoContrast = !!parsed.autoContrast
        autoColor = !!parsed.autoColor
        grayscale = !!parsed.grayscale

        metadata = appController.getMediaMetadata(item.fullPath, item.mediaType)
        updateImageUrl()
        if (pendingFillRecenter && activeImageUrl === prevImageUrl && mainImage.status === Image.Ready) {
            pendingFillRecenter = false
            centerFillViewport()
        }
        preloadNeighbors()
        itemChanged(item)
    }

    function preloadNeighbors() {
        if (!collectionItems || collectionItems.length === 0 || currentIndex < 0) return
        var offsets = [1, -1, 2, -2]
        var paths = []
        for (var i = 0; i < offsets.length; ++i) {
            var idx = currentIndex + offsets[i]
            if (idx >= 0 && idx < collectionItems.length) {
                var neighbor = collectionItems[idx]
                if (neighbor && neighbor.mediaType === 0 && neighbor.fullPath) {
                    paths.push(neighbor.fullPath)
                }
            }
        }
        if (paths.length > 0) {
            appController.preloadMedia(paths)
        }
    }

    function rotateCurrent(delta) {
        if (!currentItem) return
        userRotation = (((userRotation + delta) % 360) + 360) % 360
        appController.rotateMedia(currentItem.id, delta)
        updateImageUrl()
    }

    function removeCurrentFromFilmstrip() {
        if (!collectionItems || currentIndex < 0 || currentIndex >= collectionItems.length) return
        videoPlayer.stop()
        videoPlayer.source = ""
        var nextList = collectionItems.slice()
        nextList.splice(currentIndex, 1)
        collectionItems = nextList
        if (collectionItems.length === 0) {
            currentItem = null
            currentIndex = -1
            root.visible = false
            root.closed()
        } else {
            var nextIdx = Math.min(currentIndex, collectionItems.length - 1)
            selectIndex(nextIdx)
            root.forceActiveFocus()
        }
    }

    Shortcut {
        sequence: "Escape"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled
        onActivated: {
            root.visible = false
            root.closed()
        }
    }

    Shortcut {
        sequence: "Left"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled
        onActivated: selectIndex(currentIndex - 1)
    }

    Shortcut {
        sequence: "Right"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled
        onActivated: selectIndex(currentIndex + 1)
    }

    Shortcut {
        sequence: "Up"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && (!currentItem || currentItem.mediaType !== 1)
        onActivated: applyZoom(effectiveScale() * 1.2, false, 0, 0)
    }

    Shortcut {
        sequence: "Down"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && (!currentItem || currentItem.mediaType !== 1)
        onActivated: applyZoom(effectiveScale() / 1.2, false, 0, 0)
    }

    Shortcut {
        sequence: "Space"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && !!currentItem && currentItem.mediaType === 1
        onActivated: {
            if (videoPlayer.playbackState === MediaPlayer.PlayingState) {
                videoPlayer.pause()
            } else {
                videoPlayer.play()
            }
        }
    }

    Shortcut {
        sequence: "Ctrl+R"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled
        onActivated: rotateCurrent(90)
    }

    Shortcut {
        sequence: "Ctrl+M"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && !!currentItem
        onActivated: {
            videoPlayer.stop()
            videoPlayer.source = ""
            root.requestMoveItem(currentItem)
        }
    }

    Connections {
        target: appController
        function onMoveFinished(res) {
            if (!root.visible || !currentItem || !res || !res.movedIds) return
            if (res.movedIds.indexOf(currentItem.id) >= 0) {
                removeCurrentFromFilmstrip()
            } else {
                root.forceActiveFocus()
            }
        }
    }

    Shortcut {
        sequence: "Shift+M"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && !!currentItem && appController.lastMoveDestFolder.length > 0
        onActivated: {
            videoPlayer.stop()
            videoPlayer.source = ""
            appController.moveMediaToFolder([currentItem.id], appController.lastMoveDestFolder, false)
        }
    }

    Shortcut {
        sequence: "Ctrl+D"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled && !!currentItem
        onActivated: {
            var delId = currentItem.id
            var delPath = currentItem.fullPath
            videoPlayer.stop()
            videoPlayer.source = ""
            appController.deleteFromDisk(delId, delPath)
            removeCurrentFromFilmstrip()
        }
    }

    Shortcut {
        sequence: "Ctrl+Z"
        context: Qt.WindowShortcut
        enabled: root.visible && root.shortcutsEnabled
        onActivated: {
            if (undoStack.length > 0) {
                undoEdit()
            } else if (appController.canUndoMove) {
                appController.undoLastMove()
            }
        }
    }

    function handleCtrlWheel(event) {
        if (event.modifiers & Qt.ControlModifier) {
            if (event.angleDelta.y > 0) {
                selectIndex(currentIndex + 1)
            } else if (event.angleDelta.y < 0) {
                selectIndex(currentIndex - 1)
            }
            event.accepted = true
            return true
        }
        return false
    }

    // Swallow clicks/scrolls so pointer events don't leak through to the gallery behind the overlay
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        onWheel: function(wheel) {
            root.handleCtrlWheel(wheel)
            wheel.accepted = true
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top Filmstrip & Navigation Bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(54, Math.round(34 * appController.uiFontScale) + 16)
            color: "#eef1f5"
            border.color: "#cbd5e1"
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 8

                StyledButton {
                    text: qsTr("← Back to Library")
                    onClicked: {
                        videoPlayer.stop()
                        root.visible = false
                        root.closed()
                    }
                }

                StyledButton {
                    visible: !root.isVideo
                    text: root.showBasicFixes ? qsTr("✓ Basic Fixes") : qsTr("Basic Fixes")
                    variant: root.showBasicFixes ? "primary" : "secondary"
                    ToolTip.visible: hovered
                    ToolTip.text: root.showBasicFixes ? qsTr("Hide Basic Fixes panel") : qsTr("Show Basic Fixes panel")
                    onClicked: root.showBasicFixes = !root.showBasicFixes
                }

                StyledButton {
                    text: qsTr("Open External")
                    onClicked: if (currentItem) appController.openInExternalPlayer(currentItem.fullPath)
                }

                StyledButton {
                    text: qsTr("Move...")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Move to Folder (Ctrl+M) • Repeat Last Move (Shift+M)")
                    onClicked: {
                        if (currentItem) {
                            videoPlayer.stop()
                            videoPlayer.source = ""
                            root.requestMoveItem(currentItem)
                        }
                    }
                }

                StyledButton {
                    readonly property bool inTray: {
                        if (!root.currentItem) return false
                        var tray = appController.selectionTray
                        for (var i = 0; i < tray.length; i++) {
                            if (tray[i].id === root.currentItem.id) return true
                        }
                        return false
                    }
                    text: inTray ? qsTr("✓ In Tray") : qsTr("Add to Tray")
                    variant: inTray ? "primary" : "secondary"
                    enabled: root.currentItem !== null
                    ToolTip.visible: hovered
                    ToolTip.text: inTray ? qsTr("Remove current item from Selection Tray") : qsTr("Add current item to Selection Tray")
                    onClicked: if (root.currentItem) appController.toggleInTray(root.currentItem)
                }

                StyledButton {
                    text: qsTr("↗ Share")
                    enabled: root.currentItem !== null
                    ToolTip.visible: hovered
                    ToolTip.text: root.isVideo
                                  ? qsTr("Share video using Windows Share")
                                  : qsTr("Convert image to JPEG and share using Windows Share")
                    onClicked: {
                        if (!root.currentItem) return
                        var sharePayload = Object.assign({}, root.currentItem, {
                            rotation: root.userRotation,
                            editStackJson: JSON.stringify(root.buildEditState())
                        })
                        appController.shareItem(sharePayload)
                    }
                }

                Item { Layout.fillWidth: true }

                ToolButton {
                    id: filmstripPrevBtn
                    text: "◀"
                    enabled: currentIndex > 0
                    implicitWidth: 34
                    implicitHeight: 36
                    ToolTip.text: qsTr("Previous (Left Arrow)")
                    ToolTip.visible: hovered
                    background: Rectangle {
                        radius: 6
                        color: !filmstripPrevBtn.enabled
                               ? "#f4f6f9"
                               : (filmstripPrevBtn.down ? "#dbeafe" : (filmstripPrevBtn.hovered ? "#ffffff" : "#f8fafc"))
                    }
                    onClicked: selectIndex(currentIndex - 1)
                }

                // Mini-thumbnail filmstrip
                ListView {
                    id: filmstripView
                    Layout.preferredWidth: Math.min(440, Math.max(60, collectionItems.length * 46))
                    Layout.preferredHeight: 42
                    orientation: ListView.Horizontal
                    spacing: 4
                    clip: true
                    model: collectionItems

                    delegate: Rectangle {
                        width: 40
                        height: 40
                        radius: 2
                        color: "#1e293b"
                        border.color: index === root.currentIndex ? "#2563eb" : "#94a3b8"
                        border.width: index === root.currentIndex ? 2 : 1
                        clip: true

                        Image {
                            anchors.fill: parent
                            anchors.margins: 2
                            source: modelData.thumbUrl
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            rotation: modelData.rotation ? modelData.rotation : 0
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.selectIndex(index)
                        }
                    }
                }

                ToolButton {
                    id: filmstripNextBtn
                    text: "▶"
                    enabled: currentIndex >= 0 && currentIndex < collectionItems.length - 1
                    implicitWidth: 34
                    implicitHeight: 36
                    ToolTip.text: qsTr("Next (Right Arrow)")
                    ToolTip.visible: hovered
                    background: Rectangle {
                        radius: 6
                        color: !filmstripNextBtn.enabled
                               ? "#f4f6f9"
                               : (filmstripNextBtn.down ? "#dbeafe" : (filmstripNextBtn.hovered ? "#ffffff" : "#f8fafc"))
                    }
                    onClicked: selectIndex(currentIndex + 1)
                }

                Item { Layout.fillWidth: true }
            }
        }

        // Body: Left Touch-Up Sidebar + Main Image Canvas
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Left Edit Controls Sidebar (toggleable)
            Rectangle {
                visible: root.showBasicFixes && !root.isVideo
                Layout.preferredWidth: 252
                Layout.fillHeight: true
                color: "#f1f4f8"
                border.color: "#cbd5e1"
                border.width: 1

                component EditSlider: Slider {
                    id: editSlider
                    Layout.fillWidth: true
                    Layout.preferredHeight: 22
                    padding: 0
                    leftPadding: 7
                    rightPadding: 7

                    background: Rectangle {
                        x: editSlider.leftPadding
                        y: editSlider.topPadding + editSlider.availableHeight / 2 - height / 2
                        width: editSlider.availableWidth
                        height: 4
                        radius: 2
                        color: "#cbd5e1"

                        Rectangle {
                            width: editSlider.visualPosition * parent.width
                            height: parent.height
                            radius: 2
                            color: "#2563eb"
                        }
                    }

                    handle: Rectangle {
                        x: editSlider.leftPadding + editSlider.visualPosition * (editSlider.availableWidth - width)
                        y: editSlider.topPadding + editSlider.availableHeight / 2 - height / 2
                        width: 14
                        height: 14
                        radius: 7
                        color: editSlider.pressed ? "#eff6ff" : "#ffffff"
                        border.color: editSlider.pressed ? "#1d4ed8" : "#2563eb"
                        border.width: 2
                    }
                }

                component EditActionButton: Button {
                    id: editBtn
                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                    font.weight: checked || highlighted ? Font.DemiBold : Font.Normal
                    Layout.fillWidth: true
                    implicitHeight: 30
                    hoverEnabled: true

                    contentItem: Text {
                        text: editBtn.text
                        font: editBtn.font
                        color: !editBtn.enabled ? "#94a3b8"
                             : editBtn.highlighted ? "#ffffff"
                             : editBtn.checked ? "#1d4ed8" : "#1e293b"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }

                    background: Rectangle {
                        radius: 6
                        color: !editBtn.enabled ? "#e2e8f0"
                             : editBtn.highlighted ? (editBtn.pressed ? "#1d4ed8" : (editBtn.hovered ? "#1d4ed8" : "#2563eb"))
                             : editBtn.checked ? "#dbeafe"
                             : (editBtn.pressed ? "#e2e8f0" : (editBtn.hovered ? "#f8fafc" : "#ffffff"))
                        border.color: !editBtn.enabled ? "#cbd5e1"
                                    : editBtn.highlighted ? "#1d4ed8"
                                    : editBtn.checked ? "#2563eb" : "#cbd5e1"
                        border.width: 1
                    }
                }

                ScrollView {
                    anchors.fill: parent
                    clip: true
                    contentWidth: availableWidth

                    ColumnLayout {
                        width: parent.width
                        spacing: 10

                        Item { height: 4 }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 8

                            Label {
                                text: qsTr("Basic Fixes")
                                font.bold: true
                                font.pixelSize: Math.round(13 * appController.uiFontScale)
                                color: "#1e293b"
                                Layout.fillWidth: true
                            }

                            ToolButton {
                                id: closeFixesBtn
                                text: "✕"
                                implicitWidth: 24
                                implicitHeight: 24
                                font.pixelSize: Math.round(11 * appController.uiFontScale)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Hide Basic Fixes panel")
                                contentItem: Text {
                                    text: closeFixesBtn.text
                                    font: closeFixesBtn.font
                                    color: closeFixesBtn.hovered ? "#1e293b" : "#64748b"
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                background: Rectangle {
                                    radius: 4
                                    color: closeFixesBtn.down ? "#cbd5e1" : (closeFixesBtn.hovered ? "#e2e8f0" : "transparent")
                                }
                                onClicked: root.showBasicFixes = false
                            }
                        }

                        // Prominent Picasa 3 "I'm Feeling Lucky" 1-click toggle
                        EditActionButton {
                            text: qsTr("✨ I'm Feeling Lucky")
                            checkable: true
                            checked: root.feelingLucky
                            Layout.leftMargin: 10
                            Layout.rightMargin: 10
                            onClicked: {
                                pushUndoState()
                                root.feelingLucky = checked
                                updateImageUrl()
                            }
                        }

                        // Touch-up action grid
                        GridLayout {
                            columns: 2
                            columnSpacing: 6
                            rowSpacing: 6
                            Layout.fillWidth: true
                            Layout.leftMargin: 10
                            Layout.rightMargin: 10

                            EditActionButton {
                                text: qsTr("Auto Contrast")
                                checkable: true
                                checked: root.autoContrast
                                onClicked: {
                                    pushUndoState()
                                    root.autoContrast = checked
                                    updateImageUrl()
                                }
                            }

                            EditActionButton {
                                text: qsTr("Auto Colour")
                                checkable: true
                                checked: root.autoColor
                                onClicked: {
                                    pushUndoState()
                                    root.autoColor = checked
                                    updateImageUrl()
                                }
                            }

                            EditActionButton {
                                text: qsTr("Black & White")
                                checkable: true
                                checked: root.grayscale
                                Layout.columnSpan: 2
                                onClicked: {
                                    pushUndoState()
                                    root.grayscale = checked
                                    updateImageUrl()
                                }
                            }

                            EditActionButton {
                                text: qsTr("↺ Rotate CCW")
                                onClicked: rotateCurrent(-90)
                            }

                            EditActionButton {
                                text: qsTr("↻ Rotate CW")
                                onClicked: rotateCurrent(90)
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            height: 1
                            color: "#cbd5e1"
                        }

                        Label {
                            text: qsTr("Tuning")
                            font.bold: true
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#1e293b"
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                        }

                        // Fill Light Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Fill Light"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: Math.round(root.fillLight * 100) + "%"; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: 0.0; to: 1.0; value: root.fillLight
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.fillLight = value; scheduleRender() }
                            }
                        }

                        // Highlights Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Highlights"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: (root.highlights > 0.005 ? "+" : "") + Math.round(root.highlights * 200); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: -0.5; to: 0.5; value: root.highlights
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.highlights = value; scheduleRender() }
                            }
                        }

                        // Shadows Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Shadows"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: (root.shadows > 0.005 ? "+" : "") + Math.round(root.shadows * 200); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: -0.5; to: 0.5; value: root.shadows
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.shadows = value; scheduleRender() }
                            }
                        }

                        // Brightness Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Brightness"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: (root.brightness > 0.005 ? "+" : "") + Math.round(root.brightness * 100); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: -0.5; to: 0.5; value: root.brightness
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.brightness = value; scheduleRender() }
                            }
                        }

                        // Contrast Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Contrast"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: Math.round(root.contrast * 100) + "%"; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: 0.5; to: 1.8; value: root.contrast
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.contrast = value; scheduleRender() }
                            }
                        }

                        // Saturation Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Saturation"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: (root.saturation > 0.005 ? "+" : "") + Math.round(root.saturation * 100) + "%"; font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: -1.0; to: 1.0; value: root.saturation
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.saturation = value; scheduleRender() }
                            }
                        }

                        // Warmth Slider
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            RowLayout {
                                Label { text: qsTr("Warmth"); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#334155"; Layout.fillWidth: true }
                                Label { text: (root.warmth > 0.005 ? "+" : "") + Math.round(root.warmth * 100); font.pixelSize: Math.round(11 * appController.uiFontScale); color: "#64748b" }
                            }
                            EditSlider {
                                from: -0.5; to: 0.5; value: root.warmth
                                onPressedChanged: if (pressed) pushUndoState()
                                onMoved: { root.warmth = value; scheduleRender() }
                            }
                        }

                        // Undo / Redo
                        RowLayout {
                            spacing: 6
                            Layout.fillWidth: true
                            Layout.leftMargin: 10
                            Layout.rightMargin: 10

                            EditActionButton {
                                text: qsTr("Undo")
                                enabled: root.undoStack.length > 0
                                onClicked: undoEdit()
                            }
                            EditActionButton {
                                text: qsTr("Redo")
                                enabled: root.redoStack.length > 0
                                onClicked: redoEdit()
                            }
                        }

                        RowLayout {
                            spacing: 6
                            Layout.fillWidth: true
                            Layout.leftMargin: 10
                            Layout.rightMargin: 10

                            EditActionButton {
                                text: qsTr("Reset All")
                                onClicked: {
                                    pushUndoState()
                                    brightness = 0.0
                                    contrast = 1.0
                                    fillLight = 0.0
                                    highlights = 0.0
                                    shadows = 0.0
                                    saturation = 0.0
                                    warmth = 0.0
                                    feelingLucky = false
                                    autoContrast = false
                                    autoColor = false
                                    grayscale = false
                                    updateImageUrl()
                                }
                            }

                            EditActionButton {
                                text: qsTr("Save Edits")
                                highlighted: true
                                onClicked: {
                                    if (currentItem) {
                                        var stack = JSON.stringify(buildEditState())
                                        appController.saveEditStack(currentItem.id, stack)
                                    }
                                }
                            }
                        }

                        Item { height: 10 }
                    }
                }
            }

            // Center Canvas + Blue Info Bar
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Zoomable / Pannable Image Canvas + In-App Video Player
                Rectangle {
                    id: mediaViewport
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: root.isVideo ? "#0f172a" : "#7f858c"
                    clip: true

                    // Zero-latency underlay: immediately shows the already-cached L1 thumbnail
                    // pinned to the viewport center while the full-resolution image decodes asynchronously.
                    Image {
                        id: quickThumbUnderlay
                        visible: !root.isVideo && mainImage.status !== Image.Ready && root.currentItem !== null
                        anchors.centerIn: canvasFlickable
                        width: root.fillMode ? canvasFlickable.width : Math.max(64, canvasFlickable.width - 36)
                        height: root.fillMode ? canvasFlickable.height : Math.max(64, canvasFlickable.height - 36)
                        source: (!root.isVideo && root.currentItem && root.currentItem.thumbUrl) ? root.currentItem.thumbUrl : ""
                        fillMode: root.fillMode ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                        asynchronous: true
                        smooth: true
                        rotation: root.userRotation
                    }

                    Flickable {
                        id: canvasFlickable
                        visible: !root.isVideo
                        anchors.fill: parent
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        contentWidth: Math.max(width, root.fillMode ? scaledW : (scaledW + 36))
                        contentHeight: Math.max(height, root.fillMode ? scaledH : (scaledH + 36))

                        property real currentScale: root.effectiveScale()
                        property real scaledW: mainImage.sourceSize.width > 0 ? mainImage.sourceSize.width * currentScale : 0
                        property real scaledH: mainImage.sourceSize.height > 0 ? mainImage.sourceSize.height * currentScale : 0

                        onDraggingChanged: {
                            if (dragging) {
                                root.hasUserPanned = true
                            }
                        }

                        Item {
                            width: canvasFlickable.contentWidth
                            height: canvasFlickable.contentHeight

                            Rectangle {
                                visible: mainImage.status === Image.Ready
                                width: canvasFlickable.scaledW
                                height: canvasFlickable.scaledH
                                anchors.centerIn: parent
                                color: "#111827"
                                border.color: "#334155"
                                border.width: 1

                                Image {
                                    id: mainImage
                                    anchors.fill: parent
                                    source: root.isVideo ? "" : root.activeImageUrl
                                    asynchronous: true
                                    cache: false
                                    smooth: true
                                    fillMode: Image.Stretch
                                    onStatusChanged: {
                                        if (status === Image.Ready && root.pendingFillRecenter) {
                                            root.pendingFillRecenter = false
                                            if (root.fillMode) {
                                                root.centerFillViewport()
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Single click without drag/zoom hides compact side nav overlays
                        TapHandler {
                            acceptedButtons: Qt.LeftButton
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: {
                                if (mediaViewport.compactSideNav) {
                                    mediaViewport.hideSideNavByClick()
                                }
                            }
                        }
                    }

                    // Non-scrolling viewport wheel interceptor: guarantees wheel.x/wheel.y are exact
                    // canvasFlickable viewport coordinates and prevents Flickable from scrolling on wheel.
                    MouseArea {
                        anchors.fill: canvasFlickable
                        visible: !root.isVideo
                        z: 2
                        acceptedButtons: Qt.NoButton
                        onWheel: function(wheel) {
                            wheel.accepted = true
                            if (root.handleCtrlWheel(wheel)) return
                            if (wheel.angleDelta.y === 0) return
                            var cur = root.effectiveScale()
                            var factor = wheel.angleDelta.y > 0 ? 1.15 : (1.0 / 1.15)
                            root.applyZoom(cur * factor, true, wheel.x, wheel.y)
                        }
                    }

                    // In-App Video Player View
                    Item {
                        id: videoContainer
                        visible: root.isVideo
                        anchors.fill: parent

                        // Poster thumbnail shown before playback starts
                        Image {
                            id: videoPoster
                            visible: videoPlayer.playbackState === MediaPlayer.StoppedState
                            anchors.fill: parent
                            anchors.margins: root.fillMode ? 0 : 16
                            source: root.currentItem ? root.currentItem.thumbUrl : ""
                            fillMode: root.fillMode ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                            asynchronous: true
                        }

                        VideoOutput {
                            id: videoSurface
                            anchors.fill: parent
                            fillMode: root.fillMode ? VideoOutput.PreserveAspectCrop : VideoOutput.PreserveAspectFit
                        }

                        MouseArea {
                            id: videoHoverArea
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: {
                                if (videoPlayer.playbackState === MediaPlayer.PlayingState) {
                                    videoPlayer.pause()
                                } else {
                                    videoPlayer.play()
                                }
                            }
                        }

                        // Bottom Video Control Bar (Play/Pause, Stop, Mute/Volume, and Scrub Slider)
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 12
                            height: 52
                            radius: 10
                            color: "#e60f172a"
                            border.color: "#334155"
                            border.width: 1

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 14
                                spacing: 10

                                // Crisp Vector Play / Pause Button (36x36)
                                Rectangle {
                                    width: 36
                                    height: 36
                                    radius: 18
                                    color: bottomPlayArea.pressed
                                           ? "#1d4ed8"
                                           : (bottomPlayArea.containsMouse ? "#2563eb" : "#1e293b")
                                    border.color: bottomPlayArea.containsMouse ? "#60a5fa" : "#475569"
                                    border.width: 1
                                    Behavior on color { ColorAnimation { duration: 120 } }

                                    // Play triangle (pixel-aligned and optically centered)
                                    Canvas {
                                        visible: videoPlayer.playbackState !== MediaPlayer.PlayingState
                                        width: 14
                                        height: 14
                                        x: 12
                                        y: 11
                                        antialiasing: true
                                        onPaint: {
                                            var ctx = getContext("2d")
                                            ctx.clearRect(0, 0, width, height)
                                            ctx.fillStyle = "#ffffff"
                                            ctx.lineJoin = "round"
                                            ctx.lineWidth = 1.5
                                            ctx.strokeStyle = "#ffffff"
                                            ctx.beginPath()
                                            ctx.moveTo(2, 1.5)
                                            ctx.lineTo(12.5, 7)
                                            ctx.lineTo(2, 12.5)
                                            ctx.closePath()
                                            ctx.fill()
                                            ctx.stroke()
                                        }
                                    }

                                    // Pause bars (12x14 -> exact integer center inside 36x36)
                                    Row {
                                        visible: videoPlayer.playbackState === MediaPlayer.PlayingState
                                        x: 12
                                        y: 11
                                        spacing: 4
                                        Rectangle { width: 4; height: 14; radius: 1.5; color: "#ffffff" }
                                        Rectangle { width: 4; height: 14; radius: 1.5; color: "#ffffff" }
                                    }

                                    MouseArea {
                                        id: bottomPlayArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (videoPlayer.playbackState === MediaPlayer.PlayingState) {
                                                videoPlayer.pause()
                                            } else {
                                                videoPlayer.play()
                                            }
                                        }
                                    }
                                }

                                // Crisp Vector Stop Button (36x36 with exact 12x12 centered square)
                                Rectangle {
                                    width: 36
                                    height: 36
                                    radius: 18
                                    opacity: videoPlayer.playbackState !== MediaPlayer.StoppedState ? 1.0 : 0.45
                                    color: bottomStopArea.pressed && videoPlayer.playbackState !== MediaPlayer.StoppedState
                                           ? "#b91c1c"
                                           : (bottomStopArea.containsMouse && videoPlayer.playbackState !== MediaPlayer.StoppedState ? "#dc2626" : "#1e293b")
                                    border.color: bottomStopArea.containsMouse && videoPlayer.playbackState !== MediaPlayer.StoppedState ? "#f87171" : "#475569"
                                    border.width: 1
                                    Behavior on color { ColorAnimation { duration: 120 } }

                                    Rectangle {
                                        width: 12
                                        height: 12
                                        x: 12
                                        y: 12
                                        radius: 2
                                        color: "#ffffff"
                                    }

                                    MouseArea {
                                        id: bottomStopArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        enabled: videoPlayer.playbackState !== MediaPlayer.StoppedState
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: videoPlayer.stop()
                                    }
                                }

                                // Mute / Unmute Button
                                Rectangle {
                                    width: 34
                                    height: 34
                                    radius: 17
                                    color: muteArea.containsMouse ? "#334155" : "transparent"
                                    border.color: muteArea.containsMouse ? "#475569" : "transparent"
                                    border.width: 1
                                    Behavior on color { ColorAnimation { duration: 120 } }

                                    Label {
                                        anchors.centerIn: parent
                                        text: (videoAudio.muted || videoAudio.volume <= 0.001)
                                              ? "🔇"
                                              : (videoAudio.volume < 0.5 ? "🔉" : "🔊")
                                        color: (videoAudio.muted || videoAudio.volume <= 0.001) ? "#94a3b8" : "#f8fafc"
                                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                                    }

                                    MouseArea {
                                        id: muteArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (videoAudio.muted) {
                                                videoAudio.muted = false
                                                if (videoAudio.volume <= 0.001) {
                                                    videoAudio.volume = 0.7
                                                }
                                            } else {
                                                videoAudio.muted = true
                                            }
                                        }
                                    }
                                }

                                // Volume Slider
                                Slider {
                                    id: volumeSlider
                                    Layout.preferredWidth: 74
                                    Layout.preferredHeight: 24
                                    from: 0.0
                                    to: 1.0
                                    value: videoAudio.muted ? 0.0 : videoAudio.volume
                                    onMoved: {
                                        videoAudio.volume = value
                                        videoAudio.muted = (value <= 0.001)
                                    }

                                    background: Rectangle {
                                        x: volumeSlider.leftPadding
                                        y: volumeSlider.topPadding + volumeSlider.availableHeight / 2 - height / 2
                                        width: volumeSlider.availableWidth
                                        height: 4
                                        radius: 2
                                        color: "#334155"

                                        Rectangle {
                                            width: volumeSlider.visualPosition * parent.width
                                            height: parent.height
                                            radius: 2
                                            color: videoAudio.muted ? "#64748b" : "#3b82f6"
                                        }
                                    }

                                    handle: Rectangle {
                                        x: volumeSlider.leftPadding + volumeSlider.visualPosition * (volumeSlider.availableWidth - width)
                                        y: volumeSlider.topPadding + volumeSlider.availableHeight / 2 - height / 2
                                        width: 12
                                        height: 12
                                        radius: 6
                                        color: "#ffffff"
                                        border.color: videoAudio.muted ? "#64748b" : "#2563eb"
                                        border.width: 1.5
                                    }
                                }

                                Rectangle {
                                    width: 1
                                    height: 18
                                    color: "#334155"
                                }

                                Label {
                                    text: root.formatMs(videoPlayer.position)
                                    color: "#f8fafc"
                                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                                }

                                Slider {
                                    Layout.fillWidth: true
                                    enabled: videoPlayer.duration > 0
                                    from: 0
                                    to: Math.max(1, videoPlayer.duration)
                                    value: videoPlayer.position
                                    onMoved: videoPlayer.position = value
                                }

                                Label {
                                    text: root.formatMs(videoPlayer.duration)
                                    color: "#cbd5e1"
                                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                                }
                            }
                        }
                    }

                    // Floating Prev / Next buttons: large subtle buttons in the left/right dead space,
                    // switching to compact translucent overlays when media (image or video) fills the width.
                    readonly property real videoRenderedW: root.fillMode
                                                           ? videoContainer.width
                                                           : (videoPoster.paintedWidth > 0
                                                              ? videoPoster.paintedWidth
                                                              : (videoSurface.contentRect.width > 0 ? videoSurface.contentRect.width : videoContainer.width))
                    readonly property real sideDeadSpace: root.isVideo
                                                          ? (videoContainer.width - videoRenderedW) / 2
                                                          : (canvasFlickable.width - canvasFlickable.scaledW) / 2
                    readonly property bool compactSideNav: sideDeadSpace < 56
                    property bool sideNavOverlayActive: true
                    property real lastHideX: -1
                    property real lastHideY: -1

                    function revealSideNav() {
                        outsideHideTimer.stop()
                        sideNavOverlayActive = true
                    }

                    function hideSideNavByClick() {
                        outsideHideTimer.stop()
                        lastHideX = viewportHoverHandler.point.position.x
                        lastHideY = viewportHoverHandler.point.position.y
                        sideNavOverlayActive = false
                    }

                    onCompactSideNavChanged: {
                        if (!compactSideNav) {
                            revealSideNav()
                        } else if (!viewportHoverHandler.hovered) {
                            outsideHideTimer.restart()
                        }
                    }

                    Connections {
                        target: root
                        function onCurrentIndexChanged() { mediaViewport.revealSideNav() }
                    }

                    Timer {
                        id: outsideHideTimer
                        interval: 3000
                        repeat: false
                        onTriggered: {
                            if (mediaViewport.compactSideNav && !viewportHoverHandler.hovered) {
                                mediaViewport.sideNavOverlayActive = false
                            }
                        }
                    }

                    HoverHandler {
                        id: viewportHoverHandler
                        onPointChanged: {
                            if (!mediaViewport.sideNavOverlayActive) {
                                var dx = point.position.x - mediaViewport.lastHideX
                                var dy = point.position.y - mediaViewport.lastHideY
                                if ((dx * dx + dy * dy) >= 9) {
                                    mediaViewport.revealSideNav()
                                }
                            } else {
                                outsideHideTimer.stop()
                            }
                        }
                        onHoveredChanged: {
                            if (hovered) {
                                mediaViewport.revealSideNav()
                            } else if (mediaViewport.compactSideNav) {
                                outsideHideTimer.restart()
                            }
                        }
                    }

                    Rectangle {
                        id: prevImageBtn
                        visible: (root.isVideo || mainImage.status === Image.Ready) && root.currentIndex > 0
                        opacity: (!mediaViewport.compactSideNav || mediaViewport.sideNavOverlayActive || prevImgArea.containsMouse) ? 1.0 : 0.0
                        anchors.left: parent.left
                        anchors.leftMargin: mediaViewport.compactSideNav ? 12 : 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: mediaViewport.compactSideNav ? 44 : Math.min(82, Math.max(46, mediaViewport.sideDeadSpace - 24))
                        height: mediaViewport.compactSideNav ? 68 : Math.min(260, Math.max(120, parent.height * 0.45))
                        radius: mediaViewport.compactSideNav ? 12 : 12
                        z: 5
                        color: mediaViewport.compactSideNav
                               ? (prevImgArea.pressed ? "#cc0f172a" : (prevImgArea.containsMouse ? "#a80f172a" : "#660f172a"))
                               : (prevImgArea.pressed ? "#3dffffff" : (prevImgArea.containsMouse ? "#28ffffff" : "#14ffffff"))
                        border.color: mediaViewport.compactSideNav
                                      ? (prevImgArea.containsMouse ? "#80ffffff" : "#38ffffff")
                                      : (prevImgArea.containsMouse ? "#45ffffff" : "#22ffffff")
                        border.width: 1

                        Behavior on color { ColorAnimation { duration: 120 } }
                        Behavior on opacity { NumberAnimation { duration: 250; easing.type: Easing.InOutQuad } }

                        Canvas {
                            id: prevChevron
                            anchors.centerIn: parent
                            width: mediaViewport.compactSideNav ? 18 : 22
                            height: mediaViewport.compactSideNav ? 30 : 38
                            antialiasing: true
                            property color strokeColor: prevImgArea.containsMouse ? "#ffffff" : "#e2e8f0"
                            onStrokeColorChanged: requestPaint()
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                            onPaint: {
                                var ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                ctx.strokeStyle = strokeColor
                                ctx.lineWidth = mediaViewport.compactSideNav ? 2.6 : 3.0
                                ctx.lineCap = "round"
                                ctx.lineJoin = "round"
                                ctx.beginPath()
                                ctx.moveTo(width - 4, 3)
                                ctx.lineTo(4, height / 2)
                                ctx.lineTo(width - 4, height - 3)
                                ctx.stroke()
                            }
                        }

                        MouseArea {
                            id: prevImgArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onContainsMouseChanged: {
                                if (containsMouse) mediaViewport.revealSideNav()
                            }
                            onClicked: root.selectIndex(root.currentIndex - 1)
                        }
                    }

                    Rectangle {
                        id: nextImageBtn
                        visible: (root.isVideo || mainImage.status === Image.Ready) && root.currentIndex < root.collectionItems.length - 1
                        opacity: (!mediaViewport.compactSideNav || mediaViewport.sideNavOverlayActive || nextImgArea.containsMouse) ? 1.0 : 0.0
                        anchors.right: parent.right
                        anchors.rightMargin: mediaViewport.compactSideNav ? 12 : 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: mediaViewport.compactSideNav ? 44 : Math.min(82, Math.max(46, mediaViewport.sideDeadSpace - 24))
                        height: mediaViewport.compactSideNav ? 68 : Math.min(260, Math.max(120, parent.height * 0.45))
                        radius: mediaViewport.compactSideNav ? 12 : 12
                        z: 5
                        color: mediaViewport.compactSideNav
                               ? (nextImgArea.pressed ? "#cc0f172a" : (nextImgArea.containsMouse ? "#a80f172a" : "#660f172a"))
                               : (nextImgArea.pressed ? "#3dffffff" : (nextImgArea.containsMouse ? "#28ffffff" : "#14ffffff"))
                        border.color: mediaViewport.compactSideNav
                                      ? (nextImgArea.containsMouse ? "#80ffffff" : "#38ffffff")
                                      : (nextImgArea.containsMouse ? "#45ffffff" : "#22ffffff")
                        border.width: 1

                        Behavior on color { ColorAnimation { duration: 120 } }
                        Behavior on opacity { NumberAnimation { duration: 250; easing.type: Easing.InOutQuad } }

                        Canvas {
                            id: nextChevron
                            anchors.centerIn: parent
                            width: mediaViewport.compactSideNav ? 18 : 22
                            height: mediaViewport.compactSideNav ? 30 : 38
                            antialiasing: true
                            property color strokeColor: nextImgArea.containsMouse ? "#ffffff" : "#e2e8f0"
                            onStrokeColorChanged: requestPaint()
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                            onPaint: {
                                var ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                ctx.strokeStyle = strokeColor
                                ctx.lineWidth = mediaViewport.compactSideNav ? 2.6 : 3.0
                                ctx.lineCap = "round"
                                ctx.lineJoin = "round"
                                ctx.beginPath()
                                ctx.moveTo(4, 3)
                                ctx.lineTo(width - 4, height / 2)
                                ctx.lineTo(4, height - 3)
                                ctx.stroke()
                            }
                        }

                        MouseArea {
                            id: nextImgArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onContainsMouseChanged: {
                                if (containsMouse) mediaViewport.revealSideNav()
                            }
                            onClicked: root.selectIndex(root.currentIndex + 1)
                        }
                    }

                    BusyIndicator {
                        anchors.centerIn: parent
                        running: !root.isVideo && mainImage.status === Image.Loading
                    }
                }

                // Subtle Photo/Video Info Bar
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 28
                    color: "#e2e8f0"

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
                        anchors.rightMargin: 12
                        spacing: 12

                        Label {
                            color: "#334155"
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            font.bold: false
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            text: {
                                if (!root.currentItem) return ""
                                var parts = []
                                var folder = root.currentItem.collectionName || root.metadata.folderName || ""
                                parts.push((folder ? (folder + " > ") : "") + root.currentItem.filename)
                                if (root.metadata.displayDate) parts.push(root.metadata.displayDate)
                                if (root.metadata.dimensions) parts.push(root.metadata.dimensions)
                                else if (mainImage.sourceSize.width > 0) parts.push(mainImage.sourceSize.width + "x" + mainImage.sourceSize.height + " pixels")
                                if (root.metadata.duration) parts.push(root.metadata.duration)
                                if (root.metadata.fileSizeText) parts.push(root.metadata.fileSizeText)
                                if (root.collectionItems.length > 0 && root.currentIndex >= 0) {
                                    parts.push("(" + (root.currentIndex + 1) + " of " + root.collectionItems.length + ")")
                                }
                                return parts.join("   •   ")
                            }
                        }
                    }
                }
            }
        }
    }
}
