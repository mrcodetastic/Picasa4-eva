import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: mapRoot

    // Backwards-compatible single-point API
    property double latitude: 0.0
    property double longitude: 0.0
    property bool hasLocation: false

    // Multi-pin API for inspector multi-selection: array of { lat, lon, active, label }
    property var pins: []
    property bool showDefaultPins: true

    // Viewport state (direct center lat/lon + slippy tile zoom)
    property double centerLat: 20.0
    property double centerLon: 0.0
    property int zoomLevel: 14
    property int minZoom: 2
    property int maxZoom: 18

    // Control layout options
    property bool showZoomControls: true
    property bool showRecenterButton: true
    property real controlsTopMargin: 8
    property real controlsRightMargin: 8
    property string recenterTooltip: qsTr("Re-center map")

    signal viewportChanged()
    signal backgroundClicked()
    signal recenterRequested()

    function clampLat(lat) {
        return Math.max(-85.05112878, Math.min(85.05112878, lat))
    }

    function wrapLon(lon) {
        return ((lon + 180.0) % 360.0 + 360.0) % 360.0 - 180.0
    }

    function lonToWorldX(lon, z) {
        return (lon + 180.0) / 360.0 * Math.pow(2, z) * 256.0
    }

    function latToWorldY(lat, z) {
        var clamped = clampLat(lat)
        var rad = clamped * Math.PI / 180.0
        return (1.0 - Math.log(Math.tan(rad) + 1.0 / Math.cos(rad)) / Math.PI) / 2.0 * Math.pow(2, z) * 256.0
    }

    function worldXToLon(wx, z) {
        return wrapLon((wx / (Math.pow(2, z) * 256.0)) * 360.0 - 180.0)
    }

    function worldYToLat(wy, z) {
        var worldSize = Math.pow(2, z) * 256.0
        var clampedY = Math.max(0.0, Math.min(worldSize, wy))
        var n = Math.PI - 2.0 * Math.PI * (clampedY / worldSize)
        return clampLat(180.0 / Math.PI * Math.atan(0.5 * (Math.exp(n) - Math.exp(-n))))
    }

    function latLonToScreen(lat, lon) {
        var worldSize = Math.pow(2, zoomLevel) * 256.0
        var dx = lonToWorldX(lon, zoomLevel) - centerPixelX
        if (dx > worldSize * 0.5) dx -= worldSize
        else if (dx < -worldSize * 0.5) dx += worldSize
        var dy = latToWorldY(lat, zoomLevel) - centerPixelY
        return { x: width * 0.5 + dx, y: height * 0.5 + dy }
    }

    function panByPixels(dx, dy) {
        var worldSize = Math.pow(2, zoomLevel) * 256.0
        var nextPx = centerPixelX - dx
        var nextPy = Math.max(0.0, Math.min(worldSize, centerPixelY - dy))
        centerLon = worldXToLon(nextPx, zoomLevel)
        centerLat = worldYToLat(nextPy, zoomLevel)
        viewportChanged()
    }

    function zoomAtPoint(newZoom, sx, sy) {
        var clampedZ = Math.max(minZoom, Math.min(maxZoom, newZoom))
        if (clampedZ === zoomLevel) return

        var worldSizeOld = Math.pow(2, zoomLevel) * 256.0
        var ptWorldX = centerPixelX + (sx - width * 0.5)
        var ptWorldY = Math.max(0.0, Math.min(worldSizeOld, centerPixelY + (sy - height * 0.5)))
        var ptLon = worldXToLon(ptWorldX, zoomLevel)
        var ptLat = worldYToLat(ptWorldY, zoomLevel)

        zoomLevel = clampedZ
        var worldSizeNew = Math.pow(2, clampedZ) * 256.0
        var newCenterX = lonToWorldX(ptLon, clampedZ) - (sx - width * 0.5)
        var newCenterY = Math.max(0.0, Math.min(worldSizeNew, latToWorldY(ptLat, clampedZ) - (sy - height * 0.5)))
        centerLon = worldXToLon(newCenterX, clampedZ)
        centerLat = worldYToLat(newCenterY, clampedZ)
        viewportChanged()
    }

    function setView(lat, lon, z) {
        zoomLevel = Math.max(minZoom, Math.min(maxZoom, z))
        centerLat = clampLat(lat)
        centerLon = wrapLon(lon)
        viewportChanged()
    }

    function fitBounds(minLat, maxLat, minLon, maxLon, paddingPx, maxFitZoom) {
        var pad = (paddingPx !== undefined && paddingPx >= 0) ? paddingPx : 48
        var zCap = (maxFitZoom !== undefined) ? Math.min(maxZoom, maxFitZoom) : 16
        var availW = Math.max(64, width - pad * 2)
        var availH = Math.max(64, height - pad * 2)

        var latSpan = Math.abs(maxLat - minLat)
        var lonSpan = Math.abs(maxLon - minLon)
        if (latSpan < 0.0001 && lonSpan < 0.0001) {
            setView((minLat + maxLat) * 0.5, (minLon + maxLon) * 0.5, Math.min(zCap, 15))
            return
        }

        var chosenZ = minZoom
        for (var z = zCap; z >= minZoom; --z) {
            var spanX = Math.abs(lonToWorldX(maxLon, z) - lonToWorldX(minLon, z))
            var spanY = Math.abs(latToWorldY(minLat, z) - latToWorldY(maxLat, z))
            if (spanX <= availW && spanY <= availH) {
                chosenZ = z
                break
            }
        }
        var midLat = (minLat + maxLat) * 0.5
        var midLon = (minLon + maxLon) * 0.5
        setView(midLat, midLon, chosenZ)
    }

    function fitDefaultPins() {
        if (pins && pins.length > 1) {
            var minLat = 90.0, maxLat = -90.0, minLon = 180.0, maxLon = -180.0
            for (var i = 0; i < pins.length; ++i) {
                var p = pins[i]
                if (!p) continue
                if (p.lat < minLat) minLat = p.lat
                if (p.lat > maxLat) maxLat = p.lat
                if (p.lon < minLon) minLon = p.lon
                if (p.lon > maxLon) maxLon = p.lon
            }
            fitBounds(minLat, maxLat, minLon, maxLon, 36, 15)
        } else if (pins && pins.length === 1) {
            setView(pins[0].lat, pins[0].lon, 14)
        } else if (hasLocation) {
            setView(latitude, longitude, 14)
        }
    }

    onHasLocationChanged: {
        if (showDefaultPins && hasLocation) {
            fitDefaultPins()
        }
    }
    onLatitudeChanged: {
        if (showDefaultPins && (!pins || pins.length <= 1) && hasLocation) {
            setView(latitude, longitude, zoomLevel)
        }
    }
    onLongitudeChanged: {
        if (showDefaultPins && (!pins || pins.length <= 1) && hasLocation) {
            setView(latitude, longitude, zoomLevel)
        }
    }
    onPinsChanged: {
        if (showDefaultPins && pins && pins.length > 0) {
            fitDefaultPins()
        }
    }
    onWidthChanged: viewportChanged()
    onHeightChanged: viewportChanged()

    readonly property int maxTile: Math.pow(2, zoomLevel)
    readonly property double centerPixelX: lonToWorldX(centerLon, zoomLevel)
    readonly property double centerPixelY: latToWorldY(centerLat, zoomLevel)
    readonly property int baseTileX: Math.floor(centerPixelX / 256.0)
    readonly property int baseTileY: Math.floor(centerPixelY / 256.0)
    readonly property real fracOffsetX: centerPixelX - baseTileX * 256.0
    readonly property real fracOffsetY: centerPixelY - baseTileY * 256.0

    // Dynamic slippy tile grid sized to cover any viewport (from inspector panel to 4K window)
    readonly property int tileCols: Math.max(3, Math.ceil(width / 256.0) + 2)
    readonly property int tileRows: Math.max(3, Math.ceil(height / 256.0) + 2)
    readonly property int halfCols: Math.floor(tileCols / 2)
    readonly property int halfRows: Math.floor(tileRows / 2)

    readonly property var effectivePins: {
        if (!showDefaultPins || !hasLocation) return []
        if (pins && pins.length > 0) return pins
        return [{ lat: latitude, lon: longitude, active: true }]
    }

    Rectangle {
        anchors.fill: parent
        color: "#e2e8f0"
        clip: true

        // Dynamic OpenStreetMap Slippy Tile Grid
        Item {
            id: tileLayer
            visible: mapRoot.hasLocation
            anchors.centerIn: parent

            Repeater {
                model: mapRoot.tileCols * mapRoot.tileRows
                delegate: Image {
                    property int dx: (index % mapRoot.tileCols) - mapRoot.halfCols
                    property int dy: Math.floor(index / mapRoot.tileCols) - mapRoot.halfRows
                    property int tx: ((mapRoot.baseTileX + dx) % mapRoot.maxTile + mapRoot.maxTile) % mapRoot.maxTile
                    property int ty: mapRoot.baseTileY + dy

                    x: dx * 256 - mapRoot.fracOffsetX
                    y: dy * 256 - mapRoot.fracOffsetY
                    width: 256
                    height: 256
                    asynchronous: true
                    source: (mapRoot.hasLocation && ty >= 0 && ty < mapRoot.maxTile)
                            ? ("image://osm/" + mapRoot.zoomLevel + "/" + tx + "/" + ty)
                            : ""
                }
            }
        }

        // Drag to pan + click detection + double-click zoom
        MouseArea {
            anchors.fill: parent
            enabled: mapRoot.hasLocation
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
            property real pressX: 0
            property real pressY: 0
            property real lastX: 0
            property real lastY: 0
            property bool dragged: false

            onPressed: function(mouse) {
                pressX = mouse.x
                pressY = mouse.y
                lastX = mouse.x
                lastY = mouse.y
                dragged = false
            }
            onPositionChanged: function(mouse) {
                if (pressed) {
                    var dx = mouse.x - lastX
                    var dy = mouse.y - lastY
                    if (!dragged && (Math.abs(mouse.x - pressX) > 4 || Math.abs(mouse.y - pressY) > 4)) {
                        dragged = true
                    }
                    if (dragged) {
                        mapRoot.panByPixels(dx, dy)
                    }
                    lastX = mouse.x
                    lastY = mouse.y
                }
            }
            onReleased: function(mouse) {
                if (!dragged) {
                    mapRoot.backgroundClicked()
                }
            }
            onDoubleClicked: function(mouse) {
                mapRoot.zoomAtPoint(mapRoot.zoomLevel + 1, mouse.x, mouse.y)
            }
        }

        // Cursor-anchored scroll-wheel zoom
        WheelHandler {
            enabled: mapRoot.hasLocation
            onWheel: function(event) {
                var sx = point.position.x
                var sy = point.position.y
                if (event.angleDelta.y > 0) {
                    mapRoot.zoomAtPoint(mapRoot.zoomLevel + 1, sx, sy)
                } else if (event.angleDelta.y < 0) {
                    mapRoot.zoomAtPoint(mapRoot.zoomLevel - 1, sx, sy)
                }
            }
        }

        // Default single/multi-pin layer (used by Inspector Location tab)
        Item {
            anchors.fill: parent
            visible: mapRoot.showDefaultPins && mapRoot.hasLocation
            z: 10

            Repeater {
                model: mapRoot.effectivePins
                delegate: Item {
                    property var pt: mapRoot.latLonToScreen(modelData.lat, modelData.lon)
                    property bool isActivePin: !!modelData.active
                    x: pt.x
                    y: pt.y
                    z: isActivePin ? 2 : 1

                    Rectangle {
                        width: isActivePin ? 18 : 14
                        height: width
                        radius: width / 2
                        x: -width / 2
                        y: -height / 2
                        color: isActivePin ? "#dc2626" : "#2563eb"
                        border.color: "#ffffff"
                        border.width: isActivePin ? 2.5 : 2
                    }
                    Rectangle {
                        width: isActivePin ? 6 : 4
                        height: width
                        radius: width / 2
                        x: -width / 2
                        y: -height / 2
                        color: "#ffffff"
                    }
                }
            }
        }

        // Zoom & Re-center Controls
        Column {
            visible: mapRoot.hasLocation && mapRoot.showZoomControls
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: mapRoot.controlsTopMargin
            anchors.rightMargin: mapRoot.controlsRightMargin
            spacing: 4
            z: 20

            Button {
                width: 30; height: 30; padding: 0
                text: "+"
                ToolTip.text: qsTr("Zoom in")
                ToolTip.visible: hovered
                onClicked: mapRoot.zoomAtPoint(mapRoot.zoomLevel + 1, mapRoot.width * 0.5, mapRoot.height * 0.5)
            }
            Button {
                width: 30; height: 30; padding: 0
                text: "−"
                ToolTip.text: qsTr("Zoom out")
                ToolTip.visible: hovered
                onClicked: mapRoot.zoomAtPoint(mapRoot.zoomLevel - 1, mapRoot.width * 0.5, mapRoot.height * 0.5)
            }
            Button {
                visible: mapRoot.showRecenterButton
                width: 30; height: 30; padding: 0
                text: "⌖"
                ToolTip.text: mapRoot.recenterTooltip
                ToolTip.visible: hovered
                onClicked: {
                    if (mapRoot.showDefaultPins) {
                        mapRoot.fitDefaultPins()
                    }
                    mapRoot.recenterRequested()
                }
            }
        }

        // OpenStreetMap attribution
        Rectangle {
            visible: mapRoot.hasLocation
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: 4
            width: attrLabel.implicitWidth + 8
            height: 16
            color: "#ccffffff"
            radius: 2
            z: 20

            Label {
                id: attrLabel
                anchors.centerIn: parent
                text: qsTr("© OpenStreetMap contributors")
                font.pixelSize: Math.round(9 * appController.uiFontScale)
                color: "#334155"
            }
        }
    }
}
