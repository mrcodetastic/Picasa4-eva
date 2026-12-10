import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: root
    modal: true
    anchors.centerIn: parent
    width: Math.min(860, parent ? parent.width - 48 : 860)
    height: Math.min(680, parent ? parent.height - 48 : 680)
    padding: 0
    standardButtons: Dialog.NoButton

    property int currentSection: 0

    readonly property var sections: [
        { icon: "🖼", title: qsTr("Browsing & Selection") },
        { icon: "🗺", title: qsTr("Map View & Location") },
        { icon: "📁", title: qsTr("Organizing & Disk Moves") },
        { icon: "✨", title: qsTr("Edit View & Inspector") },
        { icon: "🎨", title: qsTr("Collage, Export & Import") },
        { icon: "⌨", title: qsTr("Keyboard Shortcuts") },
        { icon: "⚙", title: qsTr("Library & Maintenance") }
    ]

    onCurrentSectionChanged: {
        helpFlickable.contentY = 0
    }

    onOpened: {
        helpFlickable.contentY = 0
    }

    background: Rectangle {
        color: "#f8fafc"
        border.color: "#cbd5e1"
        border.width: 1
        radius: 10
    }

    // Reusable feature card component
    component FeatureCard: Rectangle {
        id: card
        property string heading: ""
        property string icon: ""
        property var bullets: []
        property string tipText: ""

        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + 28
        color: "#ffffff"
        border.color: "#e2e8f0"
        border.width: 1
        radius: 8

        ColumnLayout {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: card.heading.length > 0

                Label {
                    visible: card.icon.length > 0
                    text: card.icon
                    font.pixelSize: Math.round(15 * appController.uiFontScale)
                }
                Label {
                    text: card.heading
                    font.bold: true
                    font.pixelSize: Math.round(14 * appController.uiFontScale)
                    color: "#0f172a"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
            }

            Repeater {
                model: card.bullets
                delegate: RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Label {
                        text: "•"
                        color: "#2563eb"
                        font.bold: true
                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                        Layout.alignment: Qt.AlignTop
                    }

                    Label {
                        Layout.fillWidth: true
                        text: modelData
                        textFormat: Text.RichText
                        wrapMode: Text.Wrap
                        lineHeight: 1.32
                        color: "#334155"
                        font.pixelSize: Math.round(12.5 * appController.uiFontScale)
                    }
                }
            }

            Rectangle {
                visible: card.tipText.length > 0
                Layout.fillWidth: true
                Layout.topMargin: 2
                implicitHeight: tipRow.implicitHeight + 16
                radius: 6
                color: "#eff6ff"
                border.color: "#bfdbfe"
                border.width: 1

                RowLayout {
                    id: tipRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 8
                    spacing: 8

                    Label {
                        text: "💡"
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                        Layout.alignment: Qt.AlignTop
                    }
                    Label {
                        Layout.fillWidth: true
                        text: card.tipText
                        textFormat: Text.RichText
                        wrapMode: Text.Wrap
                        lineHeight: 1.3
                        color: "#1e3a8a"
                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                    }
                }
            }
        }
    }

    // Reusable shortcut group card
    component ShortcutCard: Rectangle {
        id: scCard
        property string heading: ""
        property var items: [] // [{ keys: "Ctrl+M", desc: "..." }]

        Layout.fillWidth: true
        implicitHeight: scCol.implicitHeight + 28
        color: "#ffffff"
        border.color: "#e2e8f0"
        border.width: 1
        radius: 8

        ColumnLayout {
            id: scCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 8

            Label {
                text: scCard.heading
                font.bold: true
                font.pixelSize: Math.round(14 * appController.uiFontScale)
                color: "#0f172a"
                Layout.fillWidth: true
            }

            Repeater {
                model: scCard.items
                delegate: ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Rectangle {
                        visible: index > 0
                        Layout.fillWidth: true
                        height: 1
                        color: "#f1f5f9"
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Rectangle {
                            Layout.preferredWidth: Math.max(128, keyLbl.implicitWidth + 16)
                            implicitHeight: keyLbl.implicitHeight + 8
                            radius: 5
                            color: "#f1f5f9"
                            border.color: "#cbd5e1"
                            border.width: 1

                            Label {
                                id: keyLbl
                                anchors.centerIn: parent
                                text: modelData.keys
                                font.family: "Consolas, monospace"
                                font.bold: true
                                font.pixelSize: Math.round(11.5 * appController.uiFontScale)
                                color: "#1e293b"
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: modelData.desc
                            wrapMode: Text.Wrap
                            lineHeight: 1.25
                            color: "#334155"
                            font.pixelSize: Math.round(12.5 * appController.uiFontScale)
                        }
                    }
                }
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
                implicitHeight: 68
                color: "#ffffff"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 12

                    Rectangle {
                        width: 40; height: 40; radius: 10
                        color: "#eff6ff"
                        border.color: "#bfdbfe"
                        border.width: 1
                        Image {
                            anchors.centerIn: parent
                            width: 26; height: 26
                            source: "qrc:/resources/luminaphoto.png"
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("Picasa 4 (ever) Help Guide")
                            font.bold: true
                            font.pixelSize: Math.round(16 * appController.uiFontScale)
                            color: "#0f172a"
                        }
                        Label {
                            text: qsTr("User Guide, Feature Reference & Keyboard Shortcuts")
                            font.pixelSize: Math.round(12 * appController.uiFontScale)
                            color: "#64748b"
                        }
                    }

                    Rectangle {
                        implicitWidth: verPill.implicitWidth + 16
                        implicitHeight: verPill.implicitHeight + 8
                        radius: 12
                        color: "#eff6ff"
                        border.color: "#bfdbfe"
                        border.width: 1

                        Label {
                            id: verPill
                            anchors.centerIn: parent
                            text: qsTr("v1.6.1")
                            font.bold: true
                            font.pixelSize: Math.round(11 * appController.uiFontScale)
                            color: "#1d4ed8"
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: "#e2e8f0"
                }
            }

            // Main Split Body: Left Topic Navigation + Right Scrollable Content
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Left Navigation Sidebar
                Rectangle {
                    Layout.preferredWidth: Math.max(198, Math.round(205 * appController.uiFontScale))
                    Layout.fillHeight: true
                    color: "#f1f5f9"

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 4

                        Label {
                            text: qsTr("TOPICS")
                            font.bold: true
                            font.pixelSize: Math.round(10 * appController.uiFontScale)
                            color: "#64748b"
                            Layout.leftMargin: 8
                            Layout.topMargin: 4
                            Layout.bottomMargin: 4
                        }

                        Repeater {
                            model: root.sections
                            delegate: Rectangle {
                                id: navItem
                                readonly property bool isActive: root.currentSection === index
                                Layout.fillWidth: true
                                implicitHeight: Math.max(36, Math.round(36 * appController.uiFontScale))
                                radius: 6
                                color: isActive ? "#dbeafe" : (navMouse.containsMouse ? "#e2e8f0" : "transparent")

                                Rectangle {
                                    visible: navItem.isActive
                                    anchors.left: parent.left
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.topMargin: 6
                                    anchors.bottomMargin: 6
                                    width: 3
                                    radius: 1.5
                                    color: "#2563eb"
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 8
                                    spacing: 8

                                    Label {
                                        text: modelData.icon
                                        font.pixelSize: Math.round(13 * appController.uiFontScale)
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        font.bold: navItem.isActive
                                        font.pixelSize: Math.round(12 * appController.uiFontScale)
                                        color: navItem.isActive ? "#1e40af" : "#334155"
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    id: navMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.currentSection = index
                                }
                            }
                        }

                        Item { Layout.fillHeight: true }
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        width: 1
                        color: "#e2e8f0"
                    }
                }

                // Right Scrollable Content Pane (Flickable guarantees exact contentHeight scrolling to the very bottom)
                Flickable {
                    id: helpFlickable
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: contentWrapper.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick

                    ScrollBar.vertical: ScrollBar {
                        id: vScrollBar
                        policy: ScrollBar.AsNeeded
                    }

                    Item {
                        id: contentWrapper
                        width: helpFlickable.width - (vScrollBar.visible ? vScrollBar.width + 4 : 0)
                        implicitHeight: sectionStack.implicitHeight + 36
                        height: implicitHeight

                        ColumnLayout {
                            id: sectionStack
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 18
                            spacing: 12

                            // 0: Browsing & Selection
                            ColumnLayout {
                                visible: root.currentSection === 0
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "🖼"
                                    heading: qsTr("Continuous Gallery & Thumbnail Controls")
                                    bullets: [
                                        qsTr("<b>Click</b> any thumbnail to select it — photos are speculatively pre-decoded in the background for instant opening."),
                                        qsTr("<b>Ctrl + Click</b> toggles individual items; <b>Shift + Click</b> selects a contiguous range; <b>Ctrl+A</b> selects all items in the current collection."),
                                        qsTr("<b>Arrow Keys</b> step across thumbnails, <b>Tab</b> switches focus between the sidebar and gallery, and <b>Page Up / Page Down</b> jump between folders."),
                                        qsTr("<b>Middle-click</b> inside the gallery to toggle smooth autoscroll; press <b>Esc</b> to stop autoscroll or clear selection."),
                                        qsTr("Customize persistent labels via <b>View → Thumbnail Caption</b> (<i>None</i>, <i>Date and Time</i>, <i>Filename</i>, <i>Resolution</i>, or <i>File Size</i>).")
                                    ]
                                }

                                FeatureCard {
                                    icon: "📥"
                                    heading: qsTr("Selection Tray")
                                    bullets: [
                                        qsTr("Hover over any thumbnail and click <b>+ Add</b> to collect photos and videos across different folders into the top Selection Tray."),
                                        qsTr("Use the tray to batch-export (<b>Ctrl+Shift+S</b>), email, add items to an album, open them on the Map, or launch the Photo Collage Maker."),
                                        qsTr("Right-click thumbnails to <b>Hide</b> items from normal browsing; enable <b>View → Show Hidden</b> and right-click again to <b>Unhide</b>.")
                                    ]
                                    tipText: qsTr("Hold <b>E</b> while hovering over any thumbnail in the Selection Tray to pop up a large preview card with resolution, date, and folder details.")
                                }

                                FeatureCard {
                                    icon: "🔍"
                                    heading: qsTr("Search, Filters & Sorting")
                                    bullets: [
                                        qsTr("The top-right search bar filters both <b>collection/album titles</b> and individual filenames."),
                                        qsTr("Combine instant toolbar filters for <b>🎬 Videos</b>, <b>★ Starred</b>, and <b>📍 Location</b> (items with embedded GPS coordinates)."),
                                        qsTr("Sort collections and thumbnails by <b>Date</b>, <b>Recent Changes</b>, <b>Size</b>, or <b>Name</b> (ascending or descending) from the <b>View</b> menu, with optional <b>Group Folders by Year</b>.")
                                    ]
                                }
                            }

                            // 1: Map View & Location
                            ColumnLayout {
                                visible: root.currentSection === 1
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "🗺"
                                    heading: qsTr("Interactive OpenStreetMap Photo Map (Ctrl+4)")
                                    bullets: [
                                        qsTr("Open Map View anytime via the top toolbar <b>🗺 Map</b> button, <b>View → Map View</b> (<b>Ctrl+4</b>), the <b>🗺 Map</b> button on geotagged collection headers, or right-clicking a geotagged folder/album → <b>Show on Map</b>."),
                                        qsTr("<b>Smart Clustering:</b> Nearby photos and videos automatically group into framed thumbnail clusters with item-count badges that split smoothly as you zoom in."),
                                        qsTr("<b>Left-click</b> a multi-item cluster to zoom into its area; <b>click</b> a single pin (or co-located cluster) to open the bottom photo filmstrip."),
                                        qsTr("Use the floating header bar to switch between <b>All Photos</b>, the <b>Selected Collection</b>, or your <b>Tray</b>, filter by <b>Year</b>, or click <b>Fit All</b>.")
                                    ]
                                    tipText: qsTr("<b>Right-click</b> any cluster marker on the map to peek at all photos inside it in the bottom filmstrip without zooming in.")
                                }

                                FeatureCard {
                                    icon: "🎞"
                                    heading: qsTr("Map Filmstrip & Navigation")
                                    bullets: [
                                        qsTr("Use the <b>Mouse Wheel</b> to zoom toward the cursor, drag to pan, and <b>double-click</b> the map to zoom in."),
                                        qsTr("Double-click any photo in the bottom filmstrip (or click <b>View &amp; Edit</b>) to open Edit View directly over the map — pressing <b>Esc</b> brings you right back."),
                                        qsTr("Click <b>Show in Gallery</b> to jump directly to that photo in its folder, or <b>+ Add All to Tray</b> to collect every photo at that location."),
                                        qsTr("While in <b>Selected Collection</b> scope, clicking any folder or album in the left sidebar immediately frames that collection on the map.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "📍"
                                    heading: qsTr("Location Inspector Panel")
                                    bullets: [
                                        qsTr("Open <b>View → Location</b> (or the bottom-right Inspector toggle) to view an embedded OpenStreetMap mini-map for the selected item(s)."),
                                        qsTr("Selecting <b>multiple geotagged thumbnails</b> displays all their pins together and automatically fits the zoom to cover them."),
                                        qsTr("Click <b>Map View</b> in the Location Inspector footer to jump straight to that location in the full interactive map, or <b>Browser</b> to open it on openstreetmap.org.")
                                    ]
                                }
                            }

                            // 2: Organizing & Disk Moves
                            ColumnLayout {
                                visible: root.currentSection === 2
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "📂"
                                    heading: qsTr("Fast Disk File Organization")
                                    bullets: [
                                        qsTr("<b>Ctrl+M (Move to Folder):</b> Type-to-filter existing folders, pick from pinned <b>Recent</b> destinations, or expand <b>+ New Folder</b> inline."),
                                        qsTr("<b>Ctrl+Shift+M (Move to New Folder):</b> Create a new folder directly on disk (with optional <b>+ Date</b> prefix) and move selected items into it."),
                                        qsTr("<b>Shift+M:</b> Quick-repeat move to the most recent destination folder with a single shortcut."),
                                        qsTr("<b>Drag &amp; Drop:</b> Drag selected thumbnail(s) directly onto any folder in the left sidebar to move them on disk."),
                                        qsTr("<b>Ctrl+D:</b> Move selected items to the OS Recycle Bin / Trash.")
                                    ]
                                    tipText: qsTr("Made a mistake? Press <b>Ctrl+Z</b> to undo the last disk move — including moves made by <b>Split Selected Folder by Date</b>.")
                                }

                                FeatureCard {
                                    icon: "🗂"
                                    heading: qsTr("Folder Actions & Date Splitting")
                                    bullets: [
                                        qsTr("<b>Right-click any folder</b> in the sidebar or gallery header for <i>Rename Folder</i>, <i>Set Folder Date</i>, <i>Edit Folder Description</i>, <i>Merge into Folder</i>, <i>Go to Folder on Disk</i>, or <i>Delete Folder</i>."),
                                        qsTr("<b>Tools → Split Selected Folder by Date...</b> (enabled when a folder is selected): previews and moves files inside that folder into Year, Month, or Day subfolders on disk.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "📚"
                                    heading: qsTr("Virtual Albums")
                                    bullets: [
                                        qsTr("Albums group photos and videos across multiple folders without duplicating files on disk."),
                                        qsTr("Create an album via <b>Ctrl+N</b>, <b>Tools → Create Album from Tray...</b>, or right-clicking selected thumbnails → <b>Add to Album</b>."),
                                        qsTr("Deleting an album only removes the virtual grouping — your original files on disk remain untouched.")
                                    ]
                                }
                            }

                            // 3: Edit View & Inspector
                            ColumnLayout {
                                visible: root.currentSection === 3
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "✨"
                                    heading: qsTr("Viewing & Non-Destructive Editing")
                                    bullets: [
                                        qsTr("<b>Double-click</b> a thumbnail, press <b>Enter</b>, or use <b>Ctrl+3</b> to open Edit View; press <b>Esc</b> to return."),
                                        qsTr("Step through media with <b>Left / Right Arrows</b> or <b>Ctrl + Mouse Wheel</b>; scroll with the <b>Mouse Wheel</b> to zoom at the cursor."),
                                        qsTr("Rotate 90° clockwise with <b>Ctrl+R</b>, or use the editing panel for non-destructive crop, straighten, exposure, color, and filter adjustments."),
                                        qsTr("All edits are stored non-destructively in the database and applied on export — original files on disk are never overwritten.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "⚡"
                                    heading: qsTr("Fast Triage in Edit View")
                                    bullets: [
                                        qsTr("Press <b>Ctrl+M</b> (Move), <b>Shift+M</b> (Repeat Last Move), or <b>Ctrl+D</b> (Recycle Bin) while reviewing full-screen to organize and auto-advance to the next item."),
                                        qsTr("Press <b>Ctrl+Z</b> to undo the last image edit (or the last disk move when no edit history applies).")
                                    ]
                                }

                                FeatureCard {
                                    icon: "ℹ"
                                    heading: qsTr("Properties, Location & People Inspector")
                                    bullets: [
                                        qsTr("Toggle the right-hand Inspector from the <b>View</b> menu or bottom-right bar to inspect EXIF camera settings, video codec/duration, GPS map location, and file paths."),
                                        qsTr("Pin the Inspector to resize the gallery, map, and viewer beside it, or keep it floating as a lightweight overlay.")
                                    ]
                                }
                            }

                            // 4: Collage, Export & Import
                            ColumnLayout {
                                visible: root.currentSection === 4
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "🎨"
                                    heading: qsTr("Photo Collage Maker")
                                    bullets: [
                                        qsTr("Add photos to the Selection Tray and open <b>Tools → Create Collage from Tray...</b>"),
                                        qsTr("Switch between <b>Polaroid</b>, <b>Mosaic</b>, and <b>Grid</b> styles with customizable spacing, borders, Polaroid captions, shadows, and aspect ratios."),
                                        qsTr("Directly drag, resize, rotate, reorder, or swap photos on the interactive canvas with full <b>Undo / Redo</b> support, and choose solid, average-color, or photo backgrounds before exporting high-resolution JPEGs.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "🌐"
                                    heading: qsTr("Export to HTML File & Sharing")
                                    bullets: [
                                        qsTr("<b>Tools → Export to HTML File...</b> packages any folder or album into a single self-contained HTML gallery with an interactive lightbox viewer — ready to share offline or upload anywhere."),
                                        qsTr("<b>File → Export Selection Tray</b> (<b>Ctrl+Shift+S</b>) or <b>Export Selected...</b> copies media (with edits applied) to a destination folder."),
                                        qsTr("<b>Email Selection Tray</b> / <b>Email Selected</b> prepares resized images for quick sharing via your email client.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "📱"
                                    heading: qsTr("Import from Android (MTP)")
                                    bullets: [
                                        qsTr("Open <b>Tools → Import from Android...</b> to detect connected Android devices and copy photos and videos straight into a new subfolder inside your default import folder."),
                                        qsTr("Supports automatic duplicate skipping via content fingerprinting and optional delete-from-device after import.")
                                    ]
                                }
                            }

                            // 5: Keyboard Shortcuts
                            ColumnLayout {
                                visible: root.currentSection === 5
                                Layout.fillWidth: true
                                spacing: 12

                                ShortcutCard {
                                    heading: qsTr("Views & Interface")
                                    items: [
                                        { keys: "Ctrl+1 / Ctrl+2", desc: qsTr("Small / Normal thumbnail sizes") },
                                        { keys: "Ctrl+3 / Enter", desc: qsTr("Open Edit View for the selected photo or video") },
                                        { keys: "Ctrl+4", desc: qsTr("Open interactive OpenStreetMap Photo Map View") },
                                        { keys: "Ctrl++ / Ctrl+-", desc: qsTr("Increase / Decrease interface font size") },
                                        { keys: "F1", desc: qsTr("Open this Help Guide") },
                                        { keys: "Esc", desc: qsTr("Close viewer/map, dismiss filmstrip, stop autoscroll, or clear selection") }
                                    ]
                                }

                                ShortcutCard {
                                    heading: qsTr("Browsing & Selection")
                                    items: [
                                        { keys: "Arrow Keys", desc: qsTr("Move selection across thumbnails (or Left/Right step in Edit View)") },
                                        { keys: "Tab", desc: qsTr("Switch keyboard focus between the collection sidebar and gallery") },
                                        { keys: "PgUp / PgDown", desc: qsTr("Jump to previous / next folder or album") },
                                        { keys: "Ctrl+A", desc: qsTr("Select all items in the current collection") },
                                        { keys: "Hold E (Tray)", desc: qsTr("Show large preview and metadata callout for hovered tray item") }
                                    ]
                                }

                                ShortcutCard {
                                    heading: qsTr("Organizing, Editing & Albums")
                                    items: [
                                        { keys: "Ctrl+M", desc: qsTr("Move selected item(s) to an existing or new folder") },
                                        { keys: "Ctrl+Shift+M", desc: qsTr("Create a new folder on disk and move selected item(s) into it") },
                                        { keys: "Shift+M", desc: qsTr("Repeat move to the last destination folder") },
                                        { keys: "Ctrl+D", desc: qsTr("Move selected item(s) to the Recycle Bin / Trash") },
                                        { keys: "Ctrl+Z", desc: qsTr("Undo last image edit or last disk move") },
                                        { keys: "Ctrl+R", desc: qsTr("Rotate 90° clockwise in Edit View") },
                                        { keys: "Ctrl+N", desc: qsTr("Create a new virtual album") },
                                        { keys: "Ctrl+Shift+S", desc: qsTr("Export Selection Tray to a folder") }
                                    ]
                                }
                            }

                            // 6: Library & Maintenance
                            ColumnLayout {
                                visible: root.currentSection === 6
                                Layout.fillWidth: true
                                spacing: 12

                                FeatureCard {
                                    icon: "👁"
                                    heading: qsTr("Watched Folders & Scanning")
                                    bullets: [
                                        qsTr("Manage your library roots in <b>Tools → Folder Manager</b>. Each folder can be set to <b>Scan Always</b> (live file watching), <b>Scan Once</b>, or <b>Disabled</b>."),
                                        qsTr("Designate a <b>Default Import Folder</b> for Android imports and default collage saves."),
                                        qsTr("Trigger a manual refresh anytime via <b>Tools → Rescan All Folders</b>; live scan progress appears in the bottom status bar.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "🚚"
                                    heading: qsTr("Relocating Libraries Without Losing Metadata")
                                    bullets: [
                                        qsTr("Open <b>Tools → Folder Manager</b> and click <b>Relocate...</b> to update a watched folder's root path (e.g., <code>C:\\Photos</code> → <code>D:\\Photos</code>) instantaneously with zero re-scan."),
                                        qsTr("Ad-hoc file moves and renames performed outside Picasa 4 (ever) are automatically re-attached via fast content fingerprinting, preserving stars, albums, edits, and descriptions.")
                                    ]
                                }

                                FeatureCard {
                                    icon: "🗄"
                                    heading: qsTr("Database & Cache Maintenance")
                                    bullets: [
                                        qsTr("Open <b>About → About Picasa 4 (ever)</b> to view live memory usage, open the local database folder directly, or <b>Vacuum Thumbnail Cache</b> to reclaim disk space from deleted items.")
                                    ]
                                }
                            }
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
                    spacing: 12

                    Label {
                        text: qsTr("Tip: Press F1 anytime to open this guide.")
                        font.pixelSize: Math.round(11.5 * appController.uiFontScale)
                        color: "#64748b"
                        Layout.fillWidth: true
                    }

                    StyledButton {
                        variant: "primary"
                        text: qsTr("Close")
                        onClicked: root.close()
                    }
                }
            }
        }
    }
}
