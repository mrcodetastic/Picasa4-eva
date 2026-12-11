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

    // Viewport state (direct center lat/lon + continuous fractional slippy tile zoom)
    property double centerLat: 20.0
    property double centerLon: 0.0
    property double zoomLevel: 14.0
    property int minZoom: 2
    property int maxZoom: 18

    // Control layout options
    property bool showZoomControls: true
    property bool showRecenterButton: true
    property real controlsTopMargin: 8
    property real controlsRightMargin: 8
    property string recenterTooltip: qsTr("Re-center map")

    readonly property bool animating: cameraAnim.running

    // Double-buffered slippy tile state:
    // frontLayer stays untouched while stagingLayer loads the next integer zoom;
    // once all visible staging tiles are Ready, the two layers swap atomically (zero blank frames).
    property int tileZoom: 14
    property bool frontIsA: true
    property bool stagingActive: false
    property bool stagingRevealPartial: false

    QtObject {
        id: animState
        property real progress: 0.0
        property int mode: 0 // 0 = idle, 1 = anchored zoom, 2 = flyTo
        property bool suppressHandler: false
        property double zoomStartZ: 14.0
        property double zoomTargetZ: 14.0
        property double anchorLat: 0.0
        property double anchorLon: 0.0
        property real anchorScreenX: 0.0
        property real anchorScreenY: 0.0
        property double flyStartZ: 14.0
        property double flyTargetZ: 14.0
        property double flyStartMx: 0.5
        property double flyStartMy: 0.5
        property double flyTargetMx: 0.5
        property double flyTargetMy: 0.5
        property double flyDmx: 0.0
        property double flyDmy: 0.0

        onProgressChanged: {
            if (suppressHandler || mode === 0) return
            if (mode === 1) {
                var z = zoomStartZ + (zoomTargetZ - zoomStartZ) * progress
                mapRoot.zoomLevel = z
                var ws = Math.pow(2.0, z) * 256.0
                var newCenterX = mapRoot.lonToWorldX(anchorLon, z) - (anchorScreenX - mapRoot.width * 0.5)
                var newCenterY = Math.max(0.0, Math.min(ws, mapRoot.latToWorldY(anchorLat, z) - (anchorScreenY - mapRoot.height * 0.5)))
                mapRoot.centerLon = mapRoot.worldXToLon(newCenterX, z)
                mapRoot.centerLat = mapRoot.worldYToLat(newCenterY, z)
                mapRoot.viewportChanged()
            } else if (mode === 2) {
                var u = progress
                var fz = flyStartZ + (flyTargetZ - flyStartZ) * u
                var mx, my
                if (flyTargetZ >= flyStartZ) {
                    var sfIn = Math.pow(2.0, flyStartZ - fz)
                    mx = flyTargetMx - flyDmx * (1.0 - u) * sfIn
                    my = flyTargetMy - flyDmy * (1.0 - u) * sfIn
                } else {
                    var sfOut = Math.pow(2.0, flyTargetZ - fz)
                    mx = flyStartMx + flyDmx * u * sfOut
                    my = flyStartMy + flyDmy * u * sfOut
                }
                mapRoot.zoomLevel = fz
                mapRoot.centerLon = mapRoot.normXToLon(mx)
                mapRoot.centerLat = mapRoot.normYToLat(my)
                mapRoot.viewportChanged()
            }
        }
    }

    signal viewportChanged()
    signal animationFinished()
    signal backgroundClicked()
    signal recenterRequested()

    Component.onCompleted: {
        var z = Math.max(minZoom, Math.min(maxZoom, Math.floor(zoomLevel)))
        tileZoom = z
        layerA.gridZoom = z
        layerB.gridZoom = z
        frontIsA = true
        stagingActive = false
        stagingRevealPartial = false
    }

    function clampLat(lat) {
        return Math.max(-85.05112878, Math.min(85.05112878, lat))
    }

    function wrapLon(lon) {
        return ((lon + 180.0) % 360.0 + 360.0) % 360.0 - 180.0
    }

    function lonToNormX(lon) {
        return (wrapLon(lon) + 180.0) / 360.0
    }

    function latToNormY(lat) {
        var clamped = clampLat(lat)
        var rad = clamped * Math.PI / 180.0
        return (1.0 - Math.log(Math.tan(rad) + 1.0 / Math.cos(rad)) / Math.PI) / 2.0
    }

    function normXToLon(nx) {
        return wrapLon(nx * 360.0 - 180.0)
    }

    function normYToLat(ny) {
        var clamped = Math.max(0.0, Math.min(1.0, ny))
        var n = Math.PI - 2.0 * Math.PI * clamped
        return clampLat(180.0 / Math.PI * Math.atan(0.5 * (Math.exp(n) - Math.exp(-n))))
    }

    function lonToWorldX(lon, z) {
        return lonToNormX(lon) * Math.pow(2.0, z) * 256.0
    }

    function latToWorldY(lat, z) {
        return latToNormY(lat) * Math.pow(2.0, z) * 256.0
    }

    function worldXToLon(wx, z) {
        return normXToLon(wx / (Math.pow(2.0, z) * 256.0))
    }

    function worldYToLat(wy, z) {
        var worldSize = Math.pow(2.0, z) * 256.0
        return normYToLat(wy / worldSize)
    }

    function latLonToScreen(lat, lon) {
        var worldSize = Math.pow(2.0, zoomLevel) * 256.0
        var dx = lonToWorldX(lon, zoomLevel) - centerPixelX
        if (dx > worldSize * 0.5) dx -= worldSize
        else if (dx < -worldSize * 0.5) dx += worldSize
        var dy = latToWorldY(lat, zoomLevel) - centerPixelY
        return { x: width * 0.5 + dx, y: height * 0.5 + dy }
    }

    function requestTileZoom(newZoom, immediate) {
        var z = Math.max(minZoom, Math.min(maxZoom, newZoom))
        tileZoom = z
        if (!layerA || !layerB) return

        var front = frontIsA ? layerA : layerB
        var staging = frontIsA ? layerB : layerA

        if (immediate && Math.abs(front.gridZoom - z) > 3) {
            stagingHoldTimer.stop()
            stagingActive = false
            stagingRevealPartial = false
            front.gridZoom = z
            return
        }

        if (front.gridZoom === z) {
            stagingHoldTimer.stop()
            stagingActive = false
            stagingRevealPartial = false
            return
        }

        if (stagingActive && staging.gridZoom === z) {
            Qt.callLater(checkStagingReady)
            return
        }

        staging.gridZoom = z
        stagingRevealPartial = false
        stagingActive = true
        stagingHoldTimer.restart()
        Qt.callLater(checkStagingReady)
    }

    function commitStagingLayer() {
        if (!stagingActive) return
        stagingHoldTimer.stop()
        // Promote staging to front FIRST so its `active` binding stays true uninterrupted
        // and none of its already-loaded tile Images reload; then deactivate the old front.
        frontIsA = !frontIsA
        stagingActive = false
        stagingRevealPartial = false
    }

    function checkStagingReady() {
        if (!stagingActive || !layerA || !layerB) return
        var staging = frontIsA ? layerB : layerA
        if (staging.isFullyLoaded()) {
            commitStagingLayer()
        }
    }

    function stopAnimation() {
        var wasRunning = cameraAnim.running || animState.mode !== 0
        animState.suppressHandler = true
        cameraAnim.stop()
        animState.mode = 0
        animState.suppressHandler = false
        tileZoomUpgradeTimer.stop()
        var desired = Math.max(minZoom, Math.min(maxZoom, Math.floor(zoomLevel)))
        requestTileZoom(desired, false)
        return wasRunning
    }

    function startCameraAnimation(mode, durationMs, easingType) {
        animState.suppressHandler = true
        cameraAnim.stop()
        animState.mode = 0
        animState.progress = 0.0
        animState.mode = mode
        cameraAnim.duration = Math.max(16, durationMs)
        cameraAnim.easing.type = easingType
        animState.suppressHandler = false
        cameraAnim.start()
    }

    function panByPixels(dx, dy) {
        stopAnimation()
        var worldSize = Math.pow(2.0, zoomLevel) * 256.0
        var nextPx = centerPixelX - dx
        var nextPy = Math.max(0.0, Math.min(worldSize, centerPixelY - dy))
        centerLon = worldXToLon(nextPx, zoomLevel)
        centerLat = worldYToLat(nextPy, zoomLevel)
        viewportChanged()
    }

    function zoomAtPoint(newZoom, sx, sy) {
        stopAnimation()
        var clampedZ = Math.max(minZoom, Math.min(maxZoom, newZoom))
        if (Math.abs(clampedZ - zoomLevel) < 0.0005) return

        var worldSizeOld = Math.pow(2.0, zoomLevel) * 256.0
        var ptWorldX = centerPixelX + (sx - width * 0.5)
        var ptWorldY = Math.max(0.0, Math.min(worldSizeOld, centerPixelY + (sy - height * 0.5)))
        var ptLon = worldXToLon(ptWorldX, zoomLevel)
        var ptLat = worldYToLat(ptWorldY, zoomLevel)

        zoomLevel = clampedZ
        var worldSizeNew = Math.pow(2.0, clampedZ) * 256.0
        var newCenterX = lonToWorldX(ptLon, clampedZ) - (sx - width * 0.5)
        var newCenterY = Math.max(0.0, Math.min(worldSizeNew, latToWorldY(ptLat, clampedZ) - (sy - height * 0.5)))
        centerLon = worldXToLon(newCenterX, clampedZ)
        centerLat = worldYToLat(newCenterY, clampedZ)
        viewportChanged()
    }

    function smoothZoomToAtPoint(targetZoom, sx, sy, durationMs) {
        var clampedZ = Math.max(minZoom, Math.min(maxZoom, targetZoom))
        if (Math.abs(clampedZ - zoomLevel) < 0.0005) {
            stopAnimation()
            return
        }

        // Capture the geographic point currently beneath (sx, sy) so it stays pinned under the cursor
        var worldSizeCur = Math.pow(2.0, zoomLevel) * 256.0
        var ptWorldX = centerPixelX + (sx - width * 0.5)
        var ptWorldY = Math.max(0.0, Math.min(worldSizeCur, centerPixelY + (sy - height * 0.5)))
        animState.anchorLon = worldXToLon(ptWorldX, zoomLevel)
        animState.anchorLat = worldYToLat(ptWorldY, zoomLevel)
        animState.anchorScreenX = sx
        animState.anchorScreenY = sy
        animState.zoomStartZ = zoomLevel
        animState.zoomTargetZ = clampedZ

        var dur = (durationMs !== undefined && durationMs > 0) ? durationMs : 200
        startCameraAnimation(1, dur, Easing.OutCubic)
    }

    function smoothZoomByAtPoint(deltaZoom, sx, sy, durationMs) {
        var baseZ = (cameraAnim.running && animState.mode === 1) ? animState.zoomTargetZ : zoomLevel
        var targetZ = Math.max(minZoom, Math.min(maxZoom, baseZ + deltaZoom))
        if (Math.abs(targetZ - zoomLevel) < 0.0005) return
        smoothZoomToAtPoint(targetZ, sx, sy, durationMs !== undefined ? durationMs : 180)
    }

    function flyTo(lat, lon, targetZoom, durationMs) {
        var clampedLat = clampLat(lat)
        var wrappedLon = wrapLon(lon)
        var clampedZ = Math.max(minZoom, Math.min(maxZoom, targetZoom))

        var startMx = lonToNormX(centerLon)
        var startMy = latToNormY(centerLat)
        var targetMx = lonToNormX(wrappedLon)
        var targetMy = latToNormY(clampedLat)

        var dmx = targetMx - startMx
        if (dmx > 0.5) dmx -= 1.0
        else if (dmx < -0.5) dmx += 1.0
        var dmy = targetMy - startMy

        if (Math.abs(clampedZ - zoomLevel) < 0.001 && Math.abs(dmx) < 1e-7 && Math.abs(dmy) < 1e-7) {
            setView(clampedLat, wrappedLon, clampedZ)
            animationFinished()
            return
        }

        animState.flyStartZ = zoomLevel
        animState.flyTargetZ = clampedZ
        animState.flyStartMx = startMx
        animState.flyStartMy = startMy
        animState.flyTargetMx = targetMx
        animState.flyTargetMy = targetMy
        animState.flyDmx = dmx
        animState.flyDmy = dmy

        var dur = (durationMs !== undefined && durationMs > 0) ? durationMs : 2000
        startCameraAnimation(2, dur, Easing.InOutCubic)
    }

    function setView(lat, lon, z) {
        stopAnimation()
        zoomLevel = Math.max(minZoom, Math.min(maxZoom, z))
        centerLat = clampLat(lat)
        centerLon = wrapLon(lon)
        requestTileZoom(Math.floor(zoomLevel), true)
        viewportChanged()
    }

    function fitBounds(minLat, maxLat, minLon, maxLon, paddingPx, maxFitZoom, animated, durationMs) {
        var pad = (paddingPx !== undefined && paddingPx >= 0) ? paddingPx : 48
        var zCap = (maxFitZoom !== undefined) ? Math.min(maxZoom, maxFitZoom) : 16
        var availW = Math.max(64, width - pad * 2)
        var availH = Math.max(64, height - pad * 2)

        var latSpan = Math.abs(maxLat - minLat)
        var lonSpan = Math.abs(maxLon - minLon)
        if (latSpan < 0.0001 && lonSpan < 0.0001) {
            var singleLat = (minLat + maxLat) * 0.5
            var singleLon = (minLon + maxLon) * 0.5
            var singleZ = Math.min(zCap, 15)
            if (animated) flyTo(singleLat, singleLon, singleZ, durationMs !== undefined ? durationMs : 700)
            else setView(singleLat, singleLon, singleZ)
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
        var midMy = (latToNormY(minLat) + latToNormY(maxLat)) * 0.5
        var midLat = normYToLat(midMy)
        var midLon = (minLon + maxLon) * 0.5
        if (animated) {
            flyTo(midLat, midLon, chosenZ, durationMs !== undefined ? durationMs : 700)
        } else {
            setView(midLat, midLon, chosenZ)
        }
    }

    function fitDefaultPins(animated) {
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
            fitBounds(minLat, maxLat, minLon, maxLon, 36, 15, !!animated, 600)
        } else if (pins && pins.length === 1) {
            if (animated) flyTo(pins[0].lat, pins[0].lon, 14, 600)
            else setView(pins[0].lat, pins[0].lon, 14)
        } else if (hasLocation) {
            if (animated) flyTo(latitude, longitude, 14, 600)
            else setView(latitude, longitude, 14)
        }
    }

    NumberAnimation {
        id: cameraAnim
        target: animState
        property: "progress"
        from: 0.0
        to: 1.0
        duration: 200
        easing.type: Easing.OutCubic
        onFinished: {
            animState.mode = 0
            tileZoomUpgradeTimer.stop()
            mapRoot.requestTileZoom(Math.floor(mapRoot.zoomLevel), false)
            mapRoot.animationFinished()
        }
    }

    Timer {
        id: tileZoomUpgradeTimer
        interval: 160
        repeat: false
        onTriggered: {
            mapRoot.requestTileZoom(Math.floor(mapRoot.zoomLevel), false)
        }
    }

    // Hold staging layer invisible for up to 120ms so cached/fast tiles swap atomically in 1 frame
    // without checkerboard pop-in; on slow networks, progressively paint ready tiles over frontLayer.
    Timer {
        id: stagingHoldTimer
        interval: 120
        repeat: false
        onTriggered: {
            if (mapRoot.stagingActive) {
                mapRoot.stagingRevealPartial = true
            }
        }
    }

    onZoomLevelChanged: {
        var desired = Math.max(minZoom, Math.min(maxZoom, Math.floor(zoomLevel)))
        if (desired < tileZoom) {
            // Zooming out: stage lower zoom immediately while frontLayer holds higher zoom underneath
            tileZoomUpgradeTimer.stop()
            requestTileZoom(desired, false)
        } else if (desired > tileZoom) {
            if (!cameraAnim.running) {
                tileZoomUpgradeTimer.stop()
                requestTileZoom(desired, false)
            } else if (!tileZoomUpgradeTimer.running) {
                tileZoomUpgradeTimer.start()
            }
        }
    }

    onHasLocationChanged: {
        if (showDefaultPins && hasLocation) {
            fitDefaultPins(false)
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
            fitDefaultPins(false)
        }
    }
    onWidthChanged: viewportChanged()
    onHeightChanged: viewportChanged()

    // Exact fractional-zoom center coordinates (used by latLonToScreen & panning)
    readonly property double centerPixelX: lonToWorldX(centerLon, zoomLevel)
    readonly property double centerPixelY: latToWorldY(centerLat, zoomLevel)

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

    // Toroidal (modulo-indexed) slippy tile grid: crossing tile boundaries during pan or off-center
    // cursor zoom only recycles the single off-screen edge row/column, leaving all on-screen tiles untouched.
    component TileGridLayer : Item {
        id: grid
        property int gridZoom: 14
        property bool isFront: true
        property bool active: false

        anchors.centerIn: parent
        transformOrigin: Item.TopLeft
        scale: Math.pow(2.0, mapRoot.zoomLevel - gridZoom)
        visible: active
        z: isFront ? 1 : 2
        opacity: isFront ? 1.0 : (mapRoot.stagingRevealPartial ? 1.0 : 0.0)

        readonly property int maxTile: Math.pow(2, gridZoom)
        readonly property double centerPx: mapRoot.lonToWorldX(mapRoot.centerLon, gridZoom)
        readonly property double centerPy: mapRoot.latToWorldY(mapRoot.centerLat, gridZoom)
        readonly property int minTileX: Math.floor(centerPx / 256.0) - mapRoot.halfCols
        readonly property int minTileY: Math.floor(centerPy / 256.0) - mapRoot.halfRows
        readonly property int minModX: ((minTileX % mapRoot.tileCols) + mapRoot.tileCols) % mapRoot.tileCols
        readonly property int minModY: ((minTileY % mapRoot.tileRows) + mapRoot.tileRows) % mapRoot.tileRows
        readonly property real scaledHalfW: (scale > 0.001) ? (mapRoot.width * 0.5 / scale) : 0.0
        readonly property real scaledHalfH: (scale > 0.001) ? (mapRoot.height * 0.5 / scale) : 0.0

        function isFullyLoaded() {
            if (!active || mapRoot.width <= 0 || mapRoot.height <= 0) return false
            var visibleCount = 0
            for (var i = 0; i < tileRepeater.count; ++i) {
                var item = tileRepeater.itemAt(i)
                if (!item || !item.isVisibleTile) continue
                visibleCount++
                if (item.status !== Image.Ready) return false
            }
            return visibleCount > 0
        }

        Repeater {
            id: tileRepeater
            model: mapRoot.tileCols * mapRoot.tileRows
            delegate: Image {
                readonly property int colSlot: index % mapRoot.tileCols
                readonly property int rowSlot: Math.floor(index / mapRoot.tileCols)
                readonly property int worldTileX: grid.minTileX + ((colSlot - grid.minModX + mapRoot.tileCols) % mapRoot.tileCols)
                readonly property int worldTileY: grid.minTileY + ((rowSlot - grid.minModY + mapRoot.tileRows) % mapRoot.tileRows)
                readonly property int tx: ((worldTileX % grid.maxTile) + grid.maxTile) % grid.maxTile
                readonly property int ty: worldTileY
                readonly property bool inBounds: ty >= 0 && ty < grid.maxTile
                readonly property bool isVisibleTile: inBounds
                    && (x + 256.0 > -grid.scaledHalfW) && (x < grid.scaledHalfW)
                    && (y + 256.0 > -grid.scaledHalfH) && (y < grid.scaledHalfH)

                x: worldTileX * 256.0 - grid.centerPx
                y: worldTileY * 256.0 - grid.centerPy
                width: 256
                height: 256
                smooth: true
                asynchronous: true
                opacity: status === Image.Ready ? 1.0 : 0.0
                source: (grid.active && inBounds)
                        ? ("image://osm/" + grid.gridZoom + "/" + tx + "/" + ty)
                        : ""
                onStatusChanged: {
                    if (status === Image.Ready && grid.active && !grid.isFront) {
                        mapRoot.checkStagingReady()
                    }
                }
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "#e2e8f0"
        clip: true

        // Double-buffered ping-pong slippy tile layers (A & B)
        TileGridLayer {
            id: layerA
            isFront: mapRoot.frontIsA
            active: mapRoot.hasLocation && (isFront || mapRoot.stagingActive)
        }

        TileGridLayer {
            id: layerB
            isFront: !mapRoot.frontIsA
            active: mapRoot.hasLocation && (isFront || mapRoot.stagingActive)
        }

        // Drag to pan + click detection + smooth double-click zoom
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
                if (mapRoot.animating) {
                    mapRoot.stopAnimation()
                }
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
                var nextZ = Math.min(mapRoot.maxZoom, Math.floor(mapRoot.zoomLevel + 0.001) + 1)
                mapRoot.smoothZoomToAtPoint(nextZ, mouse.x, mouse.y, 280)
            }
        }

        // Smooth cursor-anchored scroll-wheel zoom (fractional steps + eased glide)
        WheelHandler {
            enabled: mapRoot.hasLocation
            onWheel: function(event) {
                var deltaZ = 0.0
                if (event.angleDelta.y !== 0) {
                    deltaZ = (event.angleDelta.y / 120.0) * 0.5
                } else if (event.pixelDelta.y !== 0) {
                    deltaZ = (event.pixelDelta.y / 120.0) * 0.5
                }
                if (deltaZ === 0.0) return
                deltaZ = Math.max(-1.5, Math.min(1.5, deltaZ))
                mapRoot.smoothZoomByAtPoint(deltaZ, point.position.x, point.position.y, 180)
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
                onClicked: {
                    var baseZ = (mapRoot.animating && animState.mode === 1) ? animState.zoomTargetZ : mapRoot.zoomLevel
                    var nextZ = Math.min(mapRoot.maxZoom, Math.floor(baseZ + 0.001) + 1)
                    mapRoot.smoothZoomToAtPoint(nextZ, mapRoot.width * 0.5, mapRoot.height * 0.5, 240)
                }
            }
            Button {
                width: 30; height: 30; padding: 0
                text: "−"
                ToolTip.text: qsTr("Zoom out")
                ToolTip.visible: hovered
                onClicked: {
                    var baseZ = (mapRoot.animating && animState.mode === 1) ? animState.zoomTargetZ : mapRoot.zoomLevel
                    var nextZ = Math.max(mapRoot.minZoom, Math.ceil(baseZ - 0.001) - 1)
                    mapRoot.smoothZoomToAtPoint(nextZ, mapRoot.width * 0.5, mapRoot.height * 0.5, 240)
                }
            }
            Button {
                visible: mapRoot.showRecenterButton
                width: 30; height: 30; padding: 0
                text: "⌖"
                ToolTip.text: mapRoot.recenterTooltip
                ToolTip.visible: hovered
                onClicked: {
                    if (mapRoot.showDefaultPins) {
                        mapRoot.fitDefaultPins(true)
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
