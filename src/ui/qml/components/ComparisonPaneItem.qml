pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ImageCompare 1.0

Item {
    id: root
    property string title: ""
    property string subtitle: ""
    property string entry_id: ""
    property alias source_path: pane_image.source_path
    property string visible_path: ""
    property alias image_pixel_size: pane_image.image_pixel_size
    property alias input_image: pane_image.input_image
    property bool is_source: false
    property alias apply_color_profile: pane_image.apply_color_profile
    property bool synchronization_locked: false
    property bool local_best_fit_active: false
    property bool active: false
    property bool can_move: true
    property var stack_entries: null
    property alias image_item: pane_image
    // From a label, because FluentWinUI3 only passes its own colors to controls.
    readonly property bool light_theme: title_label.palette.window.hslLightness > 0.5

    signal remove_requested(string entry_id)
    signal activate_requested(string entry_id)
    signal view_changed(var pane)
    signal viewport_changed()
    signal copy_path_requested(string path)
    signal open_folder_requested(string path)
    signal move_requested(string entry_id, int direction)
    signal export_heatmap_requested(string entry_id)
    signal synchronization_lock_toggle_requested(string entry_id)
    signal snapshot_changed(string entry_id, var image)
    signal load_failed(string message)

    // KDE's own tooltip text drops "&" and wraps after a few words.
    component PathToolTip: ToolTip {
        id: path_tool_tip
        delay: 300
        margins: 6
        contentItem: Text {
            text: path_tool_tip.text
            textFormat: Text.PlainText
            font: path_tool_tip.font
            color: path_tool_tip.palette.toolTipText
            wrapMode: Text.Wrap
        }
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: function(eventPoint, button) {
            root.activate_requested(root.entry_id)
            pane_context_menu.x = eventPoint.position.x
            pane_context_menu.y = eventPoint.position.y
            pane_context_menu.open()
        }
    }

    Menu {
        id: pane_context_menu
        // Fusion and FluentWinUI3 menus have a fixed width that cuts off longer items.
        width: {
            let widest = implicitWidth;
            for (let index = 0; index < count; ++index) {
                widest = Math.max(widest, itemAt(index).implicitWidth + leftPadding + rightPadding);
            }
            return widest;
        }

        MenuItem {
            text: "Lock synchronization (L)"
            checkable: true
            checked: root.synchronization_locked
            onTriggered: root.synchronization_lock_toggle_requested(root.entry_id)
        }

        MenuSeparator {}

        MenuItem {
            text: "Copy Path (Ctrl+C)"
            visible: root.is_source
            height: visible ? implicitHeight : 0
            onTriggered: root.copy_path_requested(root.visible_path)
        }

        MenuItem {
            text: "Open Containing Folder"
            visible: root.is_source
            height: visible ? implicitHeight : 0
            onTriggered: root.open_folder_requested(root.source_path)
        }

        MenuSeparator {
            visible: root.is_source
            height: visible ? implicitHeight : 0
        }

        MenuItem {
            text: "Move Left (Ctrl+Left)"
            enabled: root.can_move
            onTriggered: root.move_requested(root.entry_id, -1)
        }

        MenuItem {
            text: "Move Right (Ctrl+Right)"
            enabled: root.can_move
            onTriggered: root.move_requested(root.entry_id, 1)
        }

        MenuSeparator {
            visible: !root.is_source
            height: visible ? implicitHeight : 0
        }

        MenuItem {
            text: "Export Heatmap"
            visible: !root.is_source
            height: visible ? implicitHeight : 0
            // Later, so the menu closes before the file dialog opens.
            onTriggered: Qt.callLater(root.export_heatmap_requested, root.entry_id)
        }

        MenuSeparator {}

        MenuItem {
            text: "Close File (Ctrl+W)"
            onTriggered: root.remove_requested(root.entry_id)
        }
    }

    Item {
        id: pane_header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        implicitHeight: 26
        height: implicitHeight

        RowLayout {
            anchors.fill: parent
            spacing: 4

            Label {
                text: "[L]"
                visible: root.synchronization_locked
                color: root.light_theme ? "#a85000" : "orange"
                font.bold: true
                Accessible.name: ToolTip.text
                HoverHandler {
                    id: lock_hover
                }
                ToolTip.delay: 300
                ToolTip.visible: lock_hover.hovered
                ToolTip.text: "Synchronization locked"
            }

            Repeater {
                model: root.stack_entries

                delegate: Rectangle {
                    id: stack_entry
                    required property string entryId
                    required property string title
                    required property string visiblePath
                    readonly property bool current: entryId === root.entry_id

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    // A label's color, so it fits the text in an unfocused window on Windows 10.
                    color: current ? title_label.palette.highlight : "transparent"
                    radius: 2

                    Label {
                        anchors.fill: parent
                        anchors.leftMargin: 4
                        anchors.rightMargin: 4
                        verticalAlignment: Text.AlignVCenter
                        text: stack_entry.title
                        textFormat: Text.PlainText
                        color: stack_entry.current ? palette.highlightedText : palette.windowText
                        // File names mostly differ at the end, titles with a folder at the start.
                        elide: stack_entry.title.includes("/") ? Text.ElideRight : Text.ElideLeft
                    }

                    HoverHandler {
                        id: stack_entry_hover
                        cursorShape: Qt.PointingHandCursor
                    }

                    TapHandler {
                        onTapped: root.activate_requested(stack_entry.entryId)
                    }

                    PathToolTip {
                        visible: stack_entry_hover.hovered
                        text: stack_entry.visiblePath || stack_entry.title
                    }
                }
            }

            // Reserves the width of a large image's details, so the filenames don't shift when flipping between images.
            TextMetrics {
                id: stack_details_metrics
                font: stack_details.font
                text: "00000x00000 • 000.00 MB"
            }

            Label {
                id: stack_details
                visible: root.stack_entries !== null
                text: root.subtitle
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideLeft
                Layout.preferredWidth: stack_details_metrics.advanceWidth
                Layout.leftMargin: 12
            }

            RowLayout {
                visible: root.stack_entries === null
                spacing: 4

                HoverHandler {
                    id: title_hover
                }

                TapHandler {
                    onTapped: root.activate_requested(root.entry_id)
                }

                PathToolTip {
                    visible: title_hover.hovered
                    text: root.is_source ? root.visible_path + (details_label.truncated ? "\n" + root.subtitle : "")
                                         : root.title + " • " + root.subtitle
                }

                Label {
                    id: title_label
                    text: root.title
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                    Layout.maximumWidth: Math.ceil(implicitWidth)
                }

                // Shortened only once the name and the close button are down to 100 pixels.
                Label {
                    id: details_label
                    text: "• " + root.subtitle
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: Math.min(implicitWidth, pane_header.width - 100)
                }
            }

            ToolButton {
                text: "x"
                Layout.leftMargin: root.stack_entries !== null ? 8 : 0
                implicitWidth: 22
                implicitHeight: 22
                leftPadding: 0
                rightPadding: 0
                focusPolicy: Qt.NoFocus
                ToolTip.delay: 300
                ToolTip.visible: hovered
                ToolTip.text: "Remove image"
                onClicked: root.remove_requested(root.entry_id)
            }
        }
    }

    Rectangle {
        anchors.left: pane_header.left
        anchors.right: pane_header.right
        anchors.top: pane_header.bottom
        visible: root.active
        height: 1
        color: root.light_theme ? "#1f6feb" : "#6aa7ff"
        z: 2
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: pane_header.bottom
        anchors.topMargin: 4
        anchors.bottom: parent.bottom
        color: "#000000"
    }

    ImageItem {
        id: pane_image
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: pane_header.bottom
        anchors.topMargin: 4
        anchors.bottom: parent.bottom
        clip: true
        onActivated: root.activate_requested(root.entry_id)
        onSnapshot_changed: root.snapshot_changed(root.entry_id, pane_image.snapshot)
        onUser_view_changed: root.view_changed(root)
        onViewport_changed: root.viewport_changed()
        onLoad_failed: message => root.load_failed(message)
    }
}
