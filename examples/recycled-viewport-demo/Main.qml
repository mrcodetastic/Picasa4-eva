import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// ============================================================================
// Minimal QML Frontend for the "Anchor + Recycled Viewport" Prototype
// ============================================================================
// Notice what is MISSING here: there is NO ListView and NO Flickable!
//
// Instead, the entire 100,000-photo gallery is:
//   1. A plain clipped Item (`galleryView`)
//   2. A Repeater bound to `demoModel` (which ALWAYS has rowCount() == 32)
//   3. A MouseArea / WheelHandler + custom ScrollBar that feed `scrollY`
//      directly into `demoModel`.
//
// Every visible row shows its physical `Slot #0..31` badge and its logical
// `Row #N` number, and flashes ORANGE when recycled vs GREEN when moved via
// the y-only Hot Path — so you can literally watch modular recycling happen!
// ============================================================================
ApplicationWindow {
    id: window
    width: 1120
    height: 760
    visible: true
    title: "Picasa 3 Anchor + Recycled Viewport Prototype (~100,000 Photos)"
    color: "#f0f2f5"

    property real thumbSize: 130

    // Recompute column count whenever the viewport width or thumb size changes.
    // Because the model is anchored on {collectionId, mediaIndex, pixelOffset},
    // resizing the window or dragging the Thumb Size slider keeps your current
    // photo pinned at the top of the screen in O(visible rows) time!
    function syncGridLayout() {
        var availW = Math.max(240, galleryView.width - 130) // leave room for slot badge column
        var cellW = window.thumbSize + 12
        var cols = Math.max(2, Math.floor(availW / cellW))
        demoModel.setGridLayout(cols, window.thumbSize)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ====================================================================
        // TOP TELEMETRY & STRESS-TEST HUD
        // ====================================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 96
            color: "#1e2430"

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                // Row 1: Live Anchor & Telemetry readouts
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16

                    Rectangle {
                        color: "#2c3649"
                        radius: 4
                        implicitHeight: 28
                        implicitWidth: anchorLabel.implicitWidth + 16
                        Text {
                            id: anchorLabel
                            anchors.centerIn: parent
                            color: "#7dd3fc"
                            font.pixelSize: 12
                            font.bold: true
                            text: "ANCHOR:  " + demoModel.anchorSummary
                        }
                    }

                    Text {
                        color: "#cbd5e1"
                        font.pixelSize: 12
                        text: "Library: " + demoModel.collectionCount + " collections / "
                              + demoModel.totalPhotoCount.toLocaleString() + " photos"
                    }

                    Text {
                        color: "#a7f3d0"
                        font.pixelSize: 12
                        text: "LRU Cache: " + demoModel.cachedCollectionCount + " / 16 loaded"
                              + "  (Total DB fetches: " + demoModel.totalDbFetches + ")"
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        color: "#fde68a"
                        font.pixelSize: 12
                        text: "Last frame:  " + demoModel.lastFrameHotUpdates + " hot (y-only)  |  "
                              + demoModel.lastFrameRecycled + " recycled"
                    }
                }

                // Row 2: Interactive controls to prove each architectural claim
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Button {
                        text: "+5,000 Photos Above (Col #1)"
                        onClicked: demoModel.insertPhotosAbove(5000)
                        ToolTip.visible: hovered
                        ToolTip.text: "Scroll down first, then click! Inserts 5,000 photos into Collection #1 — watch your current photo stay completely still."
                    }

                    Button {
                        text: "Jump Random Collection"
                        onClicked: demoModel.jumpToRandomCollection()
                    }

                    Button {
                        text: "Clear LRU Cache"
                        onClicked: demoModel.clearLruCache()
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        color: "#e2e8f0"
                        font.pixelSize: 12
                        text: "Thumb Size (" + Math.round(window.thumbSize) + "px, " + demoModel.columns + " cols):"
                    }

                    Slider {
                        id: zoomSlider
                        from: 80
                        to: 220
                        value: 130
                        implicitWidth: 180
                        onMoved: {
                            window.thumbSize = value
                            window.syncGridLayout()
                        }
                    }
                }
            }
        }

        // ====================================================================
        // MAIN VIEWPORT AREA: Recycled 32-Slot Pool + Custom Scrollbar
        // ====================================================================
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // The virtual viewport: just a plain clipped Item!
            Item {
                id: galleryView
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                onWidthChanged: window.syncGridLayout()
                onHeightChanged: demoModel.setViewportHeight(height)

                Component.onCompleted: {
                    demoModel.setViewportHeight(height)
                    window.syncGridLayout()
                }

                // Mouse wheel drives demoModel.scrollBy() directly
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: function(event) {
                        var delta = (event.pixelDelta && event.pixelDelta.y !== 0)
                            ? -event.pixelDelta.y
                            : -(event.angleDelta.y / 120.0) * 90.0
                        demoModel.scrollBy(delta)
                    }
                }

                // ------------------------------------------------------------
                // THE FIXED 32-SLOT POOL
                // ------------------------------------------------------------
                // `demoModel` permanently exposes 32 rows. QML creates these
                // 32 delegates ONCE at startup and NEVER destroys them.
                // Notice how each delegate is positioned purely by `y: model.slotY`.
                Repeater {
                    model: demoModel

                    delegate: Item {
                        id: slotDelegate
                        visible: model.slotVisible
                        x: 0
                        y: model.slotY
                        width: galleryView.width
                        height: model.rowHeight
                        readonly property bool rowIsHeader: model.isHeader
                        readonly property var rowItems: model.items

                        // Left-hand diagnostic gutter showing which physical
                        // slot (0..31) is currently displaying which logical row.
                        // ORANGE = just recycled on this frame
                        // GREEN  = hot-path y-only move (no content rebuilt!)
                        Rectangle {
                            id: slotBadge
                            x: 8
                            y: 4
                            width: 110
                            height: parent.height - 8
                            radius: 4
                            color: model.wasRecycled ? "#ffedd5" : "#dcfce7"
                            border.color: model.wasRecycled ? "#f97316" : "#22c55e"
                            border.width: 1

                            Column {
                                anchors.centerIn: parent
                                spacing: 2
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    font.pixelSize: 11
                                    font.bold: true
                                    color: model.wasRecycled ? "#9a3412" : "#166534"
                                    text: "Slot #" + model.slotIndex
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    font.pixelSize: 10
                                    color: "#475569"
                                    text: "Row #" + model.logicalRow
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    font.pixelSize: 9
                                    color: model.wasRecycled ? "#ea580c" : "#15803d"
                                    text: model.wasRecycled ? "RECYCLED" : "HOT (y-only)"
                                }
                            }
                        }

                        // --- CASE A: Collection Header Row ---
                        Rectangle {
                            visible: model.isHeader
                            x: 126
                            y: 6
                            width: parent.width - 138
                            height: parent.height - 12
                            radius: 6
                            color: "#e2e8f0"
                            border.color: "#cbd5e1"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                Text {
                                    text: model.title
                                    font.pixelSize: 15
                                    font.bold: true
                                    color: "#0f172a"
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: model.itemCount + " photos"
                                    font.pixelSize: 12
                                    color: "#475569"
                                }
                            }
                        }

                        // --- CASE B: Thumbnail Row (only 2-14 items in this row) ---
                        Row {
                            visible: !slotDelegate.rowIsHeader
                            x: 126
                            y: 7
                            spacing: 12

                            Repeater {
                                model: slotDelegate.visible && !slotDelegate.rowIsHeader ? slotDelegate.rowItems : []
                                delegate: Rectangle {
                                    width: window.thumbSize
                                    height: window.thumbSize
                                    radius: 5
                                    color: modelData.colorHex
                                    border.color: "#94a3b8"
                                    border.width: 1

                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        font.pixelSize: 11
                                        font.bold: true
                                        color: "#1e293b"
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ================================================================
            // CUSTOM SCROLLBAR DRIVING `demoModel.scrollY`
            // ================================================================
            Rectangle {
                id: scrollTrack
                Layout.preferredWidth: 20
                Layout.fillHeight: true
                color: "#e2e8f0"

                property real maxScroll: Math.max(1, demoModel.contentHeight - demoModel.viewportHeight)
                property real progress: Math.max(0, Math.min(1, demoModel.scrollY / maxScroll))
                property real thumbH: Math.max(36, scrollTrack.height * Math.min(1, demoModel.viewportHeight / Math.max(1, demoModel.contentHeight)))

                Rectangle {
                    id: scrollThumb
                    x: 3
                    width: parent.width - 6
                    height: scrollTrack.thumbH
                    y: scrollTrack.progress * (scrollTrack.height - height)
                    radius: 7
                    color: scrollDrag.pressed ? "#3b82f6" : "#64748b"
                }

                MouseArea {
                    id: scrollDrag
                    anchors.fill: parent
                    function jumpToMouseY(my) {
                        var usable = Math.max(1, scrollTrack.height - scrollTrack.thumbH)
                        var ratio = Math.max(0, Math.min(1, (my - scrollTrack.thumbH / 2) / usable))
                        demoModel.setScrollY(ratio * scrollTrack.maxScroll)
                    }
                    onPressed: function(mouse) { jumpToMouseY(mouse.y) }
                    onPositionChanged: function(mouse) { if (pressed) jumpToMouseY(mouse.y) }
                }
            }
        }
    }
}
