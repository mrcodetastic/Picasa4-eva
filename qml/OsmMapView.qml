import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: mapRoot

    property double latitude: 0.0
    property double longitude: 0.0
    property bool hasLocation: false
    property int zoomLevel: 14

    // Pan offset in pixels relative to the GPS coordinate
    property real panOffsetX: 0.0
    property real panOffsetY: 0.0

    onLatitudeChanged: { panOffsetX = 0; panOffsetY = 0 }
    onLongitudeChanged: { panOffsetX = 0; panOffsetY = 0 }

    function lonToTileX(lon, z) {
        return (lon + 180.0) / 360.0 * Math.pow(2, z)
    }

    function latToTileY(lat, z) {
        var rad = lat * Math.PI / 180.0
        return (1.0 - Math.log(Math.tan(rad) + 1.0 / Math.cos(rad)) / Math.PI) / 2.0 * Math.pow(2, z)
    }

    readonly property int maxTile: Math.pow(2, zoomLevel)
    readonly property double exactTileX: lonToTileX(longitude, zoomLevel)
    readonly property double exactTileY: latToTileY(latitude, zoomLevel)
    readonly property double centerPixelX: exactTileX * 256.0 - panOffsetX
    readonly property double centerPixelY: exactTileY * 256.0 - panOffsetY
    readonly property int baseTileX: Math.floor(centerPixelX / 256.0)
    readonly property int baseTileY: Math.floor(centerPixelY / 256.0)
    readonly property real fracOffsetX: (centerPixelX / 256.0 - baseTileX) * 256.0
    readonly property real fracOffsetY: (centerPixelY / 256.0 - baseTileY) * 256.0

    Rectangle {
        anchors.fill: parent
        color: "#e2e8f0"
        clip: true

        // 3x3 OpenStreetMap Slippy Tile Grid
        Item {
            id: tileLayer
            visible: mapRoot.hasLocation
            anchors.centerIn: parent

            Repeater {
                model: 9
                delegate: Image {
                    property int dx: (index % 3) - 1
                    property int dy: Math.floor(index / 3) - 1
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

            // GPS Pin Marker at exact coordinates
            Item {
                x: mapRoot.panOffsetX
                y: mapRoot.panOffsetY
                z: 10

                Rectangle {
                    width: 18
                    height: 18
                    radius: 9
                    x: -9
                    y: -9
                    color: "#dc2626"
                    border.color: "#ffffff"
                    border.width: 2.5
                }
                Rectangle {
                    width: 6
                    height: 6
                    radius: 3
                    x: -3
                    y: -3
                    color: "#ffffff"
                }
            }
        }

        // Drag to pan + wheel to zoom
        MouseArea {
            anchors.fill: parent
            enabled: mapRoot.hasLocation
            property real lastX: 0
            property real lastY: 0
            onPressed: function(mouse) {
                lastX = mouse.x
                lastY = mouse.y
            }
            onPositionChanged: function(mouse) {
                if (pressed) {
                    mapRoot.panOffsetX += (mouse.x - lastX)
                    mapRoot.panOffsetY += (mouse.y - lastY)
                    lastX = mouse.x
                    lastY = mouse.y
                }
            }
        }

        WheelHandler {
            enabled: mapRoot.hasLocation
            onWheel: function(event) {
                if (event.angleDelta.y > 0 && mapRoot.zoomLevel < 18) {
                    mapRoot.zoomLevel += 1
                    mapRoot.panOffsetX *= 2
                    mapRoot.panOffsetY *= 2
                } else if (event.angleDelta.y < 0 && mapRoot.zoomLevel > 2) {
                    mapRoot.zoomLevel -= 1
                    mapRoot.panOffsetX /= 2
                    mapRoot.panOffsetY /= 2
                }
            }
        }

        // Zoom & Re-center Controls
        Column {
            visible: mapRoot.hasLocation
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 8
            spacing: 4
            z: 20

            Button {
                width: 28; height: 28; padding: 0
                text: "+"
                onClicked: if (mapRoot.zoomLevel < 18) { mapRoot.zoomLevel += 1; mapRoot.panOffsetX *= 2; mapRoot.panOffsetY *= 2 }
            }
            Button {
                width: 28; height: 28; padding: 0
                text: "−"
                onClicked: if (mapRoot.zoomLevel > 2) { mapRoot.zoomLevel -= 1; mapRoot.panOffsetX /= 2; mapRoot.panOffsetY /= 2 }
            }
            Button {
                width: 28; height: 28; padding: 0
                text: "⌖"
                ToolTip.text: qsTr("Re-center on photo")
                ToolTip.visible: hovered
                onClicked: { mapRoot.panOffsetX = 0; mapRoot.panOffsetY = 0 }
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
