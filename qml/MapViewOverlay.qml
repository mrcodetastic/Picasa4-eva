import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    visible: false
    clip: true

    property string scope: "all" // "all", "collection", "tray"
    property var collectionId: 0
    property string collectionType: "folder"
    property string collectionName: ""

    property var filmstripItems: []
    property string filmstripTitle: ""
    property string filmstripCoords: ""
    property double filmstripLat: 0.0
    property double filmstripLon: 0.0
    property var selectedClusterMediaId: 0
    property var selectedFilmstripItem: null
    readonly property bool hasOpenFilmstrip: filmstripItems.length > 0

    signal closed()
    signal itemSelected(var item)
    signal openInEditRequested(var item)
    signal showInGalleryRequested(var item)
    signal contextMenuRequested(var item)

    function formatBadgeCount(n) {
        if (n >= 10000) return Math.round(n / 1000) + "k"
        if (n >= 1000) return (n / 1000).toFixed(1) + "k"
        return String(n)
    }

    function dismissFilmstrip() {
        filmstripItems = []
        selectedFilmstripItem = null
        selectedClusterMediaId = 0
    }

    property double lastSyncedZoom: -1.0
    property double lastSyncedCenterLat: 0.0
    property double lastSyncedCenterLon: 0.0

    function close() {
        mapView.stopAnimation()
        dismissFilmstrip()
        visible = false
        appController.clearMapData()
        closed()
    }

    function syncViewportToModel() {
        if (!visible) return
        if (mapView.width <= 1 || mapView.height <= 1) return
        lastSyncedZoom = mapView.zoomLevel
        lastSyncedCenterLat = mapView.centerLat
        lastSyncedCenterLon = mapView.centerLon
        appController.mapClusterModel.updateViewport(
            mapView.centerLat,
            mapView.centerLon,
            mapView.zoomLevel,
            mapView.width,
            mapView.height,
            76.0
        )
    }

    function fitAllPoints(animated) {
        var b = appController.mapClusterModel.activeBounds()
        if (b && b.valid) {
            var topPad = 76
            var sidePad = 64
            mapView.fitBounds(b.minLat, b.maxLat, b.minLon, b.maxLon,
                              Math.max(topPad, sidePad), 16, !!animated, 700)
        } else {
            if (animated) mapView.flyTo(20.0, 0.0, 2, 700)
            else mapView.setView(20.0, 0.0, 2)
        }
        if (!animated) {
            syncViewportToModel()
        }
    }

    function refreshData(refitBounds) {
        if (!visible) return
        dismissFilmstrip()
        appController.loadMapData(
            scope,
            collectionId ? Number(collectionId) : 0,
            collectionType,
            appController.starredOnly,
            appController.videosOnly,
            appController.showHidden,
            appController.searchFilter
        )
        rebuildYearChoices()
        if (refitBounds) {
            fitAllPoints()
        } else {
            syncViewportToModel()
        }
    }

    function openAll() {
        scope = "all"
        visible = true
        appController.mapClusterModel.yearFilter = 0
        refreshData(true)
        forceActiveFocus()
    }

    function openForCollection(colId, colType, colName) {
        collectionId = colId || 0
        collectionType = colType || "folder"
        collectionName = colName || ""
        scope = collectionId > 0 ? "collection" : "all"
        visible = true
        appController.mapClusterModel.yearFilter = 0
        refreshData(true)
        forceActiveFocus()
    }

    function openForTray() {
        scope = "tray"
        visible = true
        appController.mapClusterModel.yearFilter = 0
        refreshData(true)
        forceActiveFocus()
    }

    function openAtLocation(lat, lon, zoom, item) {
        scope = "all"
        visible = true
        appController.mapClusterModel.yearFilter = 0
        refreshData(false)
        mapView.setView(lat, lon, zoom !== undefined ? zoom : 15)
        syncViewportToModel()
        if (item) {
            filmstripItems = [item]
            selectedFilmstripItem = item
            selectedClusterMediaId = item.id || 0
            filmstripLat = lat
            filmstripLon = lon
            filmstripCoords = lat.toFixed(5) + ", " + lon.toFixed(5)
            filmstripTitle = item.filename || qsTr("1 item")
            itemSelected(item)
        }
        forceActiveFocus()
    }

    function syncActiveCollection(colId, colType, colName) {
        collectionId = colId || 0
        collectionType = colType || "folder"
        collectionName = colName || ""
        if (visible && scope === "collection" && collectionId > 0) {
            refreshData(true)
        }
    }

    function openClusterFilmstrip(clusterIndex, lat, lon, colName, fallbackFilename) {
        var items = appController.mapClusterModel.itemsForCluster(clusterIndex)
        if (!items || items.length === 0) return
        filmstripItems = items
        selectedFilmstripItem = items[0]
        selectedClusterMediaId = items[0].id || 0
        filmstripLat = lat
        filmstripLon = lon
        filmstripCoords = lat.toFixed(5) + ", " + lon.toFixed(5)
        if (items.length === 1) {
            filmstripTitle = items[0].filename || fallbackFilename || qsTr("1 item")
        } else {
            filmstripTitle = qsTr("%1 items at this location").arg(items.length)
                + (colName ? ("  •  " + colName) : "")
        }
        itemSelected(items[0])
    }

    property var yearChoiceLabels: [qsTr("All Years")]
    property var yearChoiceValues: [0]

    function rebuildYearChoices() {
        var labels = [qsTr("All Years")]
        var vals = [0]
        var yrs = appController.mapClusterModel.availableYears
        for (var i = 0; i < yrs.length; ++i) {
            labels.push(String(yrs[i]))
            vals.push(Number(yrs[i]))
        }
        yearChoiceLabels = labels
        yearChoiceValues = vals

        var curYr = appController.mapClusterModel.yearFilter
        var targetIdx = vals.indexOf(curYr)
        yearCombo.currentIndex = targetIdx >= 0 ? targetIdx : 0
    }

    Connections {
        target: appController
        function onFilterChanged() {
            if (root.visible) {
                root.refreshData(false)
            }
        }
        function onSelectionTrayChanged() {
            if (root.visible && root.scope === "tray") {
                root.refreshData(false)
            }
        }
    }

    // Re-run clustering shortly after manual pan/resize settles
    Timer {
        id: viewportSyncTimer
        interval: 40
        repeat: false
        onTriggered: root.syncViewportToModel()
    }

    // Base OpenStreetMap slippy tile canvas
    OsmMapView {
        id: mapView
        anchors.fill: parent
        hasLocation: true
        showDefaultPins: false
        controlsTopMargin: topBar.height + 20
        controlsRightMargin: 12
        recenterTooltip: qsTr("Fit all geotagged media")
        zoomLevel: 3

        onViewportChanged: {
            if (!root.visible) return
            if (mapView.animating) {
                // Recluster roughly once per zoom level mid-flight so clusters visibly split
                // as the camera glides in, while markers stay locked at 60 FPS via latLonToScreen
                if (root.lastSyncedZoom < 0 || Math.abs(mapView.zoomLevel - root.lastSyncedZoom) >= 0.85) {
                    viewportSyncTimer.stop()
                    root.syncViewportToModel()
                }
            } else if (root.lastSyncedZoom >= 0 && Math.abs(mapView.zoomLevel - root.lastSyncedZoom) >= 0.85) {
                viewportSyncTimer.stop()
                root.syncViewportToModel()
            } else {
                var prevPos = mapView.latLonToScreen(root.lastSyncedCenterLat, root.lastSyncedCenterLon)
                var panDistX = Math.abs(prevPos.x - mapView.width * 0.5)
                var panDistY = Math.abs(prevPos.y - mapView.height * 0.5)
                if (panDistX > 110 || panDistY > 110) {
                    viewportSyncTimer.stop()
                    root.syncViewportToModel()
                } else {
                    viewportSyncTimer.restart()
                }
            }
        }
        onAnimatingChanged: {
            if (!mapView.animating && root.visible) {
                viewportSyncTimer.stop()
                root.syncViewportToModel()
            }
        }
        onBackgroundClicked: root.dismissFilmstrip()
        onRecenterRequested: root.fitAllPoints(true)
    }

    // Clustered Photo Markers Layer
    Item {
        id: clusterLayer
        anchors.fill: parent
        z: 10
        clip: true

        Repeater {
            model: appController.mapClusterModel
            delegate: Item {
                id: markerRoot
                readonly property bool isCluster: model.count > 1
                readonly property bool isSelected: root.hasOpenFilmstrip && root.selectedClusterMediaId === model.mediaId
                readonly property bool isHovered: markerMouse.containsMouse
                readonly property int cardSize: isCluster ? 54 : 46
                readonly property var screenPos: mapView.latLonToScreen(model.lat, model.lon)

                width: cardSize + 14
                height: cardSize + 14
                x: screenPos.x - width * 0.5
                y: screenPos.y - height
                z: isHovered ? 200 : (isSelected ? 150 : (isCluster ? 10 : 5))
                scale: isHovered ? 1.08 : 1.0
                Behavior on scale { NumberAnimation { duration: 100 } }

                // Stacked-card illusion for multi-item clusters
                Rectangle {
                    visible: markerRoot.isCluster
                    width: markerRoot.cardSize
                    height: markerRoot.cardSize
                    x: (parent.width - width) * 0.5 + 3
                    y: 1
                    radius: 7
                    color: "#e2e8f0"
                    border.color: "#94a3b8"
                    border.width: 1
                }

                // Bottom pointer stem
                Rectangle {
                    width: 10
                    height: 10
                    rotation: 45
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: markerRoot.cardSize - 1
                    color: markerRoot.isSelected ? "#2563eb" : "#ffffff"
                    border.color: markerRoot.isSelected ? "#1d4ed8" : "#64748b"
                    border.width: 1
                }

                // Main white framed thumbnail card
                Rectangle {
                    id: thumbFrame
                    width: markerRoot.cardSize
                    height: markerRoot.cardSize
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 4
                    radius: 7
                    color: markerRoot.isSelected ? "#2563eb" : "#ffffff"
                    border.color: markerRoot.isSelected ? "#1d4ed8" : (markerRoot.isHovered ? "#2563eb" : "#475569")
                    border.width: markerRoot.isSelected || markerRoot.isHovered ? 2 : 1.5

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 3
                        radius: 4
                        color: "#1e293b"
                        clip: true

                        Image {
                            anchors.fill: parent
                            source: model.thumbUrl
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            rotation: model.rotation
                        }

                        // Small video indicator on single video pin
                        Rectangle {
                            visible: model.isSingle && model.isVideo
                            anchors.left: parent.left
                            anchors.bottom: parent.bottom
                            anchors.margins: 2
                            width: 14; height: 14; radius: 7
                            color: "#cc0f172a"
                            Label {
                                anchors.centerIn: parent
                                text: "▶"
                                color: "#ffffff"
                                font.pixelSize: 8
                            }
                        }

                        // Small star indicator
                        Label {
                            visible: model.isSingle && model.isStarred
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 2
                            text: "★"
                            color: "#facc15"
                            font.pixelSize: 10
                        }
                    }
                }

                // Cluster count pill badge (top-right)
                Rectangle {
                    visible: markerRoot.isCluster
                    anchors.top: thumbFrame.top
                    anchors.right: thumbFrame.right
                    anchors.topMargin: -6
                    anchors.rightMargin: -8
                    width: Math.max(22, badgeLbl.implicitWidth + 10)
                    height: 20
                    radius: 10
                    color: markerRoot.isSelected ? "#1d4ed8" : "#2563eb"
                    border.color: "#ffffff"
                    border.width: 1.5
                    z: 5

                    Label {
                        id: badgeLbl
                        anchors.centerIn: parent
                        text: root.formatBadgeCount(model.count)
                        color: "#ffffff"
                        font.pixelSize: Math.round(10 * appController.uiFontScale)
                        font.bold: true
                    }
                }

                MouseArea {
                    id: markerMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor

                    ToolTip.visible: containsMouse
                    ToolTip.delay: 350
                    ToolTip.text: markerRoot.isCluster
                        ? (model.canExpand
                           ? qsTr("%1 items (click to zoom in, right-click to preview)").arg(model.count)
                           : qsTr("%1 items at this location (click to view)").arg(model.count))
                        : (model.filename + (model.dateText ? ("  •  " + model.dateText) : ""))

                    onClicked: function(mouse) {
                        if (mouse.button === Qt.RightButton) {
                            root.openClusterFilmstrip(model.clusterIndex, model.lat, model.lon,
                                                      model.collectionName, model.filename)
                            return
                        }
                        if (model.canExpand) {
                            var target = appController.mapClusterModel.clusterExpansionTarget(
                                model.clusterIndex,
                                mapView.zoomLevel,
                                mapView.width,
                                mapView.height,
                                110.0
                            )
                            root.dismissFilmstrip()
                            if (target && target.valid) {
                                mapView.flyTo(target.lat, target.lon, target.zoom, target.durationMs)
                            } else {
                                var fallbackZ = Math.min(18.0, Math.floor(mapView.zoomLevel) + 2.0)
                                mapView.flyTo(model.lat, model.lon, fallbackZ, 1800)
                            }
                        } else {
                            root.openClusterFilmstrip(model.clusterIndex, model.lat, model.lon,
                                                      model.collectionName, model.filename)
                        }
                    }

                    onDoubleClicked: function(mouse) {
                        if (model.isSingle) {
                            var item = appController.mapClusterModel.itemById(model.mediaId)
                            if (item && item.id) {
                                root.openInEditRequested(item)
                            }
                        }
                    }
                }
            }
        }
    }

    // Floating Top Control Bar
    Rectangle {
        id: topBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 10
        height: Math.max(48, Math.round(48 * appController.uiFontScale))
        radius: 8
        color: "#f2ffffff"
        border.color: "#cbd5e1"
        border.width: 1
        z: 30

        readonly property int controlHeight: Math.max(34, Math.round(34 * appController.uiFontScale))

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 8

            StyledButton {
                text: qsTr("← Gallery")
                implicitHeight: topBar.controlHeight
                onClicked: root.close()
            }

            Rectangle { width: 1; height: 22; color: "#cbd5e1" }

            // Scope segmented control: Entire Library | Selected Collection | Selection Tray
            Rectangle {
                height: topBar.controlHeight
                radius: 6
                color: "#eef2f7"
                border.color: "#cbd5e1"
                border.width: 1
                Layout.preferredWidth: scopeRow.implicitWidth + 6
                Layout.maximumWidth: Math.max(240, topBar.width - 420)
                clip: true

                RowLayout {
                    id: scopeRow
                    anchors.fill: parent
                    anchors.margins: 3
                    spacing: 2

                    Button {
                        text: qsTr("Entire Library")
                        implicitHeight: topBar.controlHeight - 6
                        leftPadding: 12; rightPadding: 12
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        font.bold: root.scope === "all"
                        onClicked: {
                            if (root.scope !== "all") {
                                root.scope = "all"
                                root.refreshData(true)
                            }
                        }
                        background: Rectangle {
                            radius: 4
                            color: root.scope === "all" ? "#2563eb" : (parent.hovered ? "#e2e8f0" : "transparent")
                        }
                        contentItem: Label {
                            text: parent.text
                            font: parent.font
                            color: root.scope === "all" ? "#ffffff" : "#334155"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        enabled: root.collectionId > 0
                        text: root.collectionName ? root.collectionName : qsTr("Selected Collection")
                        implicitHeight: topBar.controlHeight - 6
                        leftPadding: 12; rightPadding: 12
                        Layout.fillWidth: true
                        Layout.preferredWidth: implicitWidth
                        Layout.minimumWidth: 80
                        Layout.maximumWidth: Math.max(140, Math.min(460, topBar.width * 0.42))
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        font.bold: root.scope === "collection"
                        ToolTip.visible: hovered && root.collectionName.length > 0
                        ToolTip.text: root.collectionName
                        onClicked: {
                            if (root.collectionId > 0 && root.scope !== "collection") {
                                root.scope = "collection"
                                root.refreshData(true)
                            }
                        }
                        background: Rectangle {
                            radius: 4
                            color: root.scope === "collection" ? "#2563eb" : (parent.hovered && parent.enabled ? "#e2e8f0" : "transparent")
                        }
                        contentItem: Label {
                            text: parent.text
                            font: parent.font
                            elide: Text.ElideRight
                            color: !parent.enabled ? "#94a3b8" : (root.scope === "collection" ? "#ffffff" : "#334155")
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        enabled: appController.selectionTray.length > 0
                        text: qsTr("Tray (%1)").arg(appController.selectionTray.length)
                        implicitHeight: topBar.controlHeight - 6
                        leftPadding: 12; rightPadding: 12
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        font.bold: root.scope === "tray"
                        onClicked: {
                            if (appController.selectionTray.length > 0 && root.scope !== "tray") {
                                root.scope = "tray"
                                root.refreshData(true)
                            }
                        }
                        background: Rectangle {
                            radius: 4
                            color: root.scope === "tray" ? "#2563eb" : (parent.hovered && parent.enabled ? "#e2e8f0" : "transparent")
                        }
                        contentItem: Label {
                            text: parent.text
                            font: parent.font
                            color: !parent.enabled ? "#94a3b8" : (root.scope === "tray" ? "#ffffff" : "#334155")
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            // Year Filter ComboBox
            StyledComboBox {
                id: yearCombo
                visible: root.yearChoiceLabels.length > 1
                Layout.preferredWidth: 118
                implicitHeight: topBar.controlHeight
                model: root.yearChoiceLabels
                onActivated: function(idx) {
                    if (idx >= 0 && idx < root.yearChoiceValues.length) {
                        appController.mapClusterModel.yearFilter = root.yearChoiceValues[idx]
                        root.dismissFilmstrip()
                        root.fitAllPoints(true)
                    }
                }
            }

            Item { Layout.fillWidth: true }

            // Geotagged summary badge
            Label {
                text: {
                    var total = appController.mapClusterModel.filteredPointCount
                    var vis = appController.mapClusterModel.visiblePointCount
                    if (total === 0) return qsTr("No geotagged items")
                    return qsTr("%1 geotagged (%2 in view)").arg(total).arg(vis)
                }
                font.pixelSize: Math.round(12 * appController.uiFontScale)
                color: "#475569"
            }

            StyledButton {
                text: qsTr("Fit All")
                implicitHeight: topBar.controlHeight
                enabled: appController.mapClusterModel.filteredPointCount > 0
                onClicked: root.fitAllPoints(true)
            }
        }
    }

    // Friendly empty state card when no geotagged items match
    Rectangle {
        visible: appController.mapClusterModel.filteredPointCount === 0 && root.scope !== "collection"
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 48)
        height: emptyCol.implicitHeight + 36
        radius: 10
        color: "#f5ffffff"
        border.color: "#cbd5e1"
        border.width: 1
        z: 25

        ColumnLayout {
            id: emptyCol
            anchors.fill: parent
            anchors.margins: 18
            spacing: 10

            Label {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("🗺 No Geotagged Media Found")
                font.bold: true
                font.pixelSize: Math.round(15 * appController.uiFontScale)
                color: "#0f172a"
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: root.scope === "collection"
                      ? qsTr("This collection does not contain any photos or videos with embedded GPS coordinates matching the current filters.")
                      : (root.scope === "tray"
                         ? qsTr("None of the items in your Selection Tray have embedded GPS coordinates.")
                         : qsTr("No photos or videos in your library have embedded GPS coordinates matching the current filters."))
                font.pixelSize: Math.round(12 * appController.uiFontScale)
                color: "#64748b"
            }
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                spacing: 8
                StyledButton {
                    visible: root.scope !== "all"
                    variant: "primary"
                    text: qsTr("Show Entire Library")
                    onClicked: root.openAll()
                }
                StyledButton {
                    text: qsTr("Back to Gallery")
                    onClicked: root.close()
                }
            }
        }
    }

    // Bottom Cluster Filmstrip Drawer (opens when clicking a single pin or co-located cluster)
    Rectangle {
        id: filmstripDrawer
        visible: root.hasOpenFilmstrip
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 10
        height: 164
        radius: 8
        color: "#f7ffffff"
        border.color: "#cbd5e1"
        border.width: 1
        z: 35

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: "📍 " + root.filmstripTitle
                    font.bold: true
                    font.pixelSize: Math.round(12 * appController.uiFontScale)
                    color: "#0f172a"
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Label {
                    text: root.filmstripCoords
                    font.pixelSize: Math.round(11 * appController.uiFontScale)
                    color: "#64748b"
                }

                StyledButton {
                    visible: root.selectedFilmstripItem !== null
                    implicitHeight: 26
                    text: qsTr("View & Edit")
                    onClicked: if (root.selectedFilmstripItem) root.openInEditRequested(root.selectedFilmstripItem)
                }

                StyledButton {
                    visible: root.selectedFilmstripItem !== null
                    implicitHeight: 26
                    text: qsTr("Show in Gallery")
                    onClicked: if (root.selectedFilmstripItem) root.showInGalleryRequested(root.selectedFilmstripItem)
                }

                StyledButton {
                    visible: root.filmstripItems.length > 1
                    implicitHeight: 26
                    text: qsTr("+ Add All to Tray")
                    onClicked: {
                        for (var i = 0; i < root.filmstripItems.length; ++i) {
                            appController.addToTray(root.filmstripItems[i])
                        }
                    }
                }

                StyledButton {
                    implicitWidth: 28
                    implicitHeight: 26
                    text: "✕"
                    ToolTip.text: qsTr("Close preview strip")
                    ToolTip.visible: hovered
                    onClicked: root.dismissFilmstrip()
                }
            }

            ListView {
                id: filmstripList
                Layout.fillWidth: true
                Layout.fillHeight: true
                orientation: ListView.Horizontal
                spacing: 8
                clip: true
                model: root.filmstripItems
                ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    id: stripCard
                    readonly property bool isSelected: root.selectedFilmstripItem !== null && root.selectedFilmstripItem.id === modelData.id
                    readonly property bool isHovered: stripMouse.containsMouse || stripAddMouse.containsMouse
                    width: 112
                    height: filmstripList.height
                    radius: 5
                    color: isSelected ? "#dbeafe" : "#f8fafc"
                    border.color: isSelected ? "#2563eb" : (isHovered ? "#60a5fa" : "#cbd5e1")
                    border.width: isSelected ? 2 : 1
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 4
                        spacing: 3

                        Item {
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            Image {
                                anchors.fill: parent
                                source: modelData.thumbUrl
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                rotation: modelData.rotation || 0
                            }

                            Label {
                                visible: !!modelData.isStarred
                                anchors.top: parent.top
                                anchors.right: parent.right
                                anchors.margins: 3
                                text: "★"
                                color: "#facc15"
                                font.pixelSize: 12
                            }

                            Rectangle {
                                visible: modelData.mediaType === 1
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                anchors.margins: 3
                                width: 18; height: 14; radius: 3
                                color: "#cc0f172a"
                                Label {
                                    anchors.centerIn: parent
                                    text: "▶"
                                    color: "#ffffff"
                                    font.pixelSize: 8
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: modelData.captureDateText ? modelData.captureDateText : (modelData.filename || "")
                            font.pixelSize: Math.round(9 * appController.uiFontScale)
                            color: "#334155"
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }

                    MouseArea {
                        id: stripMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        z: 1
                        onClicked: function(mouse) {
                            root.selectedFilmstripItem = modelData
                            root.itemSelected(modelData)
                            if (mouse.button === Qt.RightButton) {
                                root.contextMenuRequested(modelData)
                            }
                        }
                        onDoubleClicked: {
                            root.selectedFilmstripItem = modelData
                            root.openInEditRequested(modelData)
                        }
                    }

                    // Hover + Add to Tray pill (sibling above stripMouse so clicks work)
                    Rectangle {
                        visible: stripCard.isHovered
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.margins: 7
                        width: stripAddLbl.implicitWidth + 10
                        height: 18
                        radius: 9
                        color: stripAddMouse.containsMouse ? "#1d4ed8" : "#e62563eb"
                        border.color: "#ffffff"
                        border.width: 1
                        z: 5

                        Label {
                            id: stripAddLbl
                            anchors.centerIn: parent
                            text: qsTr("+ Add")
                            color: "#ffffff"
                            font.pixelSize: 9
                            font.bold: true
                        }

                        MouseArea {
                            id: stripAddMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: appController.addToTray(modelData)
                        }
                    }
                }
            }
        }
    }

    Keys.onEscapePressed: function(event) {
        if (root.hasOpenFilmstrip) {
            root.dismissFilmstrip()
        } else {
            root.close()
        }
        event.accepted = true
    }
}
