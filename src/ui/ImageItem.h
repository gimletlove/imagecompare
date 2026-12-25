#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QImage>
#include <QPointF>
#include <QQuickItem>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QtGlobal>

class ImageItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    // Set once, on creation: a file to decode or an image to show, and its size.
    Q_PROPERTY(QString source_path MEMBER m_source_path)
    Q_PROPERTY(QImage input_image MEMBER m_input_image)
    Q_PROPERTY(QSize image_pixel_size MEMBER m_pixel_size NOTIFY image_pixel_size_changed)
    Q_PROPERTY(bool apply_color_profile MEMBER m_apply_color_profile)
    Q_PROPERTY(double zoom_factor READ zoom_factor WRITE set_zoom_factor NOTIFY zoom_factor_changed)
    Q_PROPERTY(QPointF image_center READ image_center WRITE set_image_center)
    Q_PROPERTY(QImage snapshot READ snapshot NOTIFY snapshot_changed)

   public:
    explicit ImageItem(QQuickItem* parent = nullptr);

    [[nodiscard]] double zoom_factor() const noexcept { return m_zoom_factor; }
    void set_zoom_factor(double value);
    [[nodiscard]] QPointF image_center() const noexcept { return m_image_center; }
    void set_image_center(const QPointF& center_point);
    [[nodiscard]] QImage snapshot() const { return m_image; }
    Q_INVOKABLE void set_best_fit();
    Q_INVOKABLE void reload();
    [[nodiscard]] Q_INVOKABLE double best_fit_zoom() const noexcept { return best_fit_zoom(m_pixel_size); }
    [[nodiscard]] Q_INVOKABLE double best_fit_zoom(const QSizeF& image_size) const noexcept;

   Q_SIGNALS:
    void zoom_factor_changed();
    void image_pixel_size_changed();
    void snapshot_changed();
    void activated();
    // Wheel zoom or drag pan, as opposed to resizes, loads and programmatic changes.
    void user_view_changed();
    // Size, device pixel ratio or image size changed, which changes the best fit zoom.
    void viewport_changed();
    void load_failed(const QString& message);

   protected:
    void componentComplete() override;
    QSGNode* updatePaintNode(QSGNode* old_node, UpdatePaintNodeData*) override;
    void geometryChange(const QRectF& new_geometry, const QRectF& old_geometry) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

   private:
    void request_decode();
    void finish_decode(const QImage& image, const QString& error);
    void update_viewport_size();
    bool set_view(double zoom, QPointF center);
    void center_on(QPointF image_point);
    [[nodiscard]] QPointF image_middle() const;
    [[nodiscard]] QPointF viewport_center() const;
    [[nodiscard]] QPointF viewport_to_image_point(const QPointF& viewport_point) const;

    QString m_source_path;
    QImage m_input_image;
    bool m_apply_color_profile = true;
    QSize m_pixel_size;
    double m_zoom_factor = 1.0;
    QPointF m_image_center;
    QImage m_image;
    qreal m_device_pixel_ratio = 1.0;
    bool m_dragging = false;
    QPointF m_last_drag_position;
};
