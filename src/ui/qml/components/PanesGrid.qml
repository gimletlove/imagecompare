pragma ComponentBehavior: Bound

import QtQuick
import ImageCompare 1.0

Item {
    id: root
    property var model
    property var controller
    property var startup_options
    // Stacked view: shows only the active image or heatmap.
    property bool overlay_mode_enabled: false
    property string active_entry_id: ""
    property alias match_zoom_enabled: interaction_controller.match_zoom_enabled
    readonly property string zoom_readout: active_zoom_readout()
    readonly property int pane_count: pane_repeater.count
    readonly property int source_pane_count: source_panes().length
    readonly property int unlocked_pane_count: interaction_controller.unlocked_panes().length
    readonly property bool can_best_fit_action: pane_count > 0
    readonly property bool can_overlay_action: pane_count > 1
    readonly property bool unlocked_pane_images_same_resolution: unlocked_panes_share_resolution()
    readonly property bool can_match_zoom_action: unlocked_pane_count > 1 && !unlocked_pane_images_same_resolution
    // Two or three images are always side by side, which makes them easier to compare.
    readonly property int column_count: overlay_mode_enabled ? 1 : pane_count === 3 ? 3 : Math.max(1, Math.ceil(Math.sqrt(pane_count)))
    readonly property int row_count: overlay_mode_enabled ? 1 : Math.max(1, Math.ceil(pane_count / column_count))

    function source_panes() {
        return interaction_controller.panes().filter(pane => pane.is_source);
    }

    function unlocked_panes_share_resolution(): bool {
        const sizes = interaction_controller.unlocked_panes().map(pane => pane.image_item.image_pixel_size);
        return sizes.length > 1 && sizes.every(size => size.width > 0 && size.height > 0
            && size.width === sizes[0].width && size.height === sizes[0].height);
    }

    function active_zoom_readout(): string {
        const pane = pane_for_entry_id(active_entry_id);
        const zoom = pane ? pane.image_item.zoom_factor : 1.0;
        return Math.round(zoom * 100.0) + "%";
    }

    function pane_for_entry_id(entry_id: string): var {
        return interaction_controller.panes().find(pane => pane.entry_id === entry_id) || null;
    }

    function step_image(step: int): void {
        const panes = interaction_controller.panes();
        const index = panes.findIndex(pane => pane.entry_id === active_entry_id);
        if (index >= 0) {
            active_entry_id = panes[(index + step + panes.length) % panes.length].entry_id;
        }
    }

    function toggle_match_zoom(): void {
        interaction_controller.toggle_match_zoom(pane_for_entry_id(active_entry_id));
    }

    function toggle_entry_lock(entry_id: string): void {
        const pane = pane_for_entry_id(entry_id);
        if (!pane) {
            return;
        }

        if (!pane.synchronization_locked) {
            pane.local_best_fit_active = interaction_controller.shared_best_fit_active;
            pane.synchronization_locked = true;
            return;
        }

        // With every other image locked, there is no view to follow.
        const keep_view = unlocked_pane_count === 0 && !pane.local_best_fit_active;
        pane.synchronization_locked = false;
        pane.local_best_fit_active = false;
        if (keep_view) {
            interaction_controller.share_view(pane);
        } else {
            interaction_controller.apply_shared_view(pane);
        }
    }

    function toggle_lock_active_pane(): void {
        toggle_entry_lock(active_entry_id);
    }

    function remove_entry(entry_id: string): void {
        const pane = pane_for_entry_id(entry_id);
        if (!pane) {
            return;
        }

        if (active_entry_id === entry_id) {
            // Closing an image also closes the heatmap, so only another image can become active.
            const candidates = pane.is_source ? source_panes() : interaction_controller.panes();
            const index = candidates.indexOf(pane);
            const neighbor = candidates[index + 1] || candidates[index - 1];
            active_entry_id = neighbor ? neighbor.entry_id : "";
        }
        root.controller.remove_workspace_entry_by_id(entry_id);
    }

    function remove_active_entry(): void {
        remove_entry(active_entry_id);
    }

    function move_entry(entry_id: string, direction: int): void {
        if (overlay_mode_enabled || !entry_id) {
            return;
        }
        if (root.controller.move_workspace_entry_by_id(String(entry_id), direction)) {
            active_entry_id = String(entry_id);
        }
    }

    function move_active_pane(direction: int): void {
        move_entry(active_entry_id, direction);
    }

    function copy_active_path(): void {
        const pane = pane_for_entry_id(active_entry_id);
        if (pane && pane.is_source) {
            root.controller.copy_path_to_clipboard(pane.visible_path);
        }
    }

    function toggle_zoom_fit(): void {
        interaction_controller.toggle_zoom_fit(pane_for_entry_id(active_entry_id));
    }

    function apply_startup_zoom(): void {
        if (startup_options.zoom_percent <= 0 || pane_count === 0) {
            return;
        }
        interaction_controller.set_zoom(pane_for_entry_id(active_entry_id), startup_options.zoom_percent / 100.0);
    }

    // Runs after the images exist: stacked view switches itself off while there are fewer than two.
    Component.onCompleted: {
        match_zoom_enabled = !startup_options.absolute_sync;
        overlay_mode_enabled = startup_options.stack && can_overlay_action;
        Qt.callLater(apply_startup_zoom);
    }

    onPane_countChanged: {
        if (pane_count < 2) {
            overlay_mode_enabled = false;
        }
        if (!pane_for_entry_id(active_entry_id)) {
            const first_pane = interaction_controller.panes()[0];
            active_entry_id = first_pane ? first_pane.entry_id : "";
        }
        Qt.callLater(interaction_controller.sync_current_view_now);
    }
    onUnlocked_pane_countChanged: {
        // With every image locked, a new heatmap has no view to follow.
        if (unlocked_pane_count === 0) {
            interaction_controller.shared_best_fit_active = true;
        }
    }
    onSource_pane_countChanged: {
        // Opening or closing an image starts over at best fit. A heatmap opening or closing keeps the view.
        interaction_controller.shared_best_fit_active = true;
    }

    PaneGridInteractionController {
        id: interaction_controller
        pane_repeater: pane_repeater
    }

    Grid {
        id: pane_grid
        anchors.fill: parent
        anchors.leftMargin: 2
        anchors.rightMargin: 2
        anchors.topMargin: 0
        anchors.bottomMargin: 2
        columns: root.column_count
        spacing: 3

        Repeater {
            id: pane_repeater
            model: root.model

            delegate: ComparisonPaneItem {
                id: pane_item
                required property var model

                title: model.title
                subtitle: model.subtitle
                entry_id: model.entryId
                source_path: model.sourcePath
                visible_path: model.visiblePath
                image_pixel_size: model.pixelSize
                input_image: model.heatmapImage
                is_source: model.isSource
                apply_color_profile: root.controller.workspace.apply_color_profile
                active: root.active_entry_id === entry_id
                can_move: !root.overlay_mode_enabled
                stack_entries: root.overlay_mode_enabled && active ? root.model : null
                visible: !root.overlay_mode_enabled || active
                width: (pane_grid.width - (pane_grid.columns - 1) * pane_grid.spacing) / pane_grid.columns
                height: (pane_grid.height - (root.row_count - 1) * pane_grid.spacing) / root.row_count
                clip: true
                Connections {
                    target: root.model
                    function onReload_requested() {
                        pane_item.image_item.reload();
                    }
                }
                Component.onCompleted: {
                    if (is_source || !root.overlay_mode_enabled) {
                        return;
                    }
                    // In stacked view, show a new heatmap right away, at the zoom and position of the other images.
                    interaction_controller.apply_shared_view(pane_item);
                    root.active_entry_id = entry_id;
                }
                onRemove_requested: entry_id => root.remove_entry(entry_id)
                onSnapshot_changed: (entry_id, image) => root.model.set_source_image(entry_id, image)
                onLoad_failed: message => {
                    root.controller.report_error(message);
                    root.remove_entry(entry_id);
                }
                onActivate_requested: entry_id => root.active_entry_id = entry_id
                onCopy_path_requested: path => root.controller.copy_path_to_clipboard(path)
                onOpen_folder_requested: path => root.controller.open_containing_folder(path)
                onMove_requested: (entry_id, direction) => root.move_entry(entry_id, direction)
                onExport_heatmap_requested: entry_id => root.controller.export_heatmap_by_id(entry_id)
                onSynchronization_lock_toggle_requested: entry_id => root.toggle_entry_lock(entry_id)
                onViewport_changed: interaction_controller.sync_current_view_now()
                onView_changed: pane => interaction_controller.share_view(pane)
            }
        }
    }
}
