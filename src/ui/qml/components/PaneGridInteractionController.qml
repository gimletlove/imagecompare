import QtQuick

QtObject {
    id: root

    property var pane_repeater
    property bool match_zoom_enabled: true
    property bool shared_best_fit_active: true
    // The view of all unlocked images while best fit is off: zoom and center in an image of shared_size. Stored apart from
    // the images, because each of them limits the position to its own edges.
    property real shared_zoom
    property point shared_center
    property size shared_size

    function panes() {
        const result = [];
        for (let index = 0; index < pane_repeater.count; ++index) {
            const pane = pane_repeater.itemAt(index);
            if (pane) {
                result.push(pane);
            }
        }
        return result;
    }

    function unlocked_panes() {
        return panes().filter(pane => !pane.synchronization_locked);
    }

    function apply_shared_view(pane): void {
        const image = pane.image_item;
        if (shared_best_fit_active) {
            image.set_best_fit();
            return;
        }

        let zoom = shared_zoom;
        let center = shared_center;
        if (match_zoom_enabled) {
            // Ratios first: images of the same size get exactly the same values.
            zoom *= image.best_fit_zoom() / image.best_fit_zoom(shared_size);
            const size = image.image_pixel_size;
            center = Qt.point(center.x * (size.width / shared_size.width), center.y * (size.height / shared_size.height));
        }
        image.zoom_factor = zoom;
        image.image_center = center;
    }

    function sync_current_view_now(): void {
        for (const pane of panes()) {
            if (!pane.synchronization_locked) {
                apply_shared_view(pane);
            } else if (pane.local_best_fit_active) {
                pane.image_item.set_best_fit();
            }
        }
    }

    function share_view(pane): void {
        if (pane.synchronization_locked) {
            pane.local_best_fit_active = false;
            return;
        }

        shared_best_fit_active = false;
        shared_zoom = pane.image_item.zoom_factor;
        shared_center = pane.image_item.image_center;
        shared_size = pane.image_item.image_pixel_size;
        sync_current_view_now();
    }

    function set_zoom(pane, zoom_value): void {
        pane.image_item.zoom_factor = zoom_value;
        share_view(pane);
    }

    function set_best_fit(pane): void {
        if (pane.synchronization_locked) {
            pane.local_best_fit_active = true;
        } else {
            shared_best_fit_active = true;
        }
        sync_current_view_now();
    }

    function toggle_zoom_fit(pane): void {
        // Decide from the best fit state, not the zoom: when best fit is about 100%, both are equal.
        if (pane.synchronization_locked ? pane.local_best_fit_active : shared_best_fit_active) {
            set_zoom(pane, 1.0);
        } else {
            set_best_fit(pane);
        }
    }

    // The active image keeps its view and the others adapt to it.
    function toggle_match_zoom(active_pane): void {
        match_zoom_enabled = !match_zoom_enabled;
        if (shared_best_fit_active || active_pane.synchronization_locked) {
            sync_current_view_now();
        } else {
            share_view(active_pane);
        }
    }
}
