#include "ui/ImageItem.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTextureMaterial>
#include <QThread>
#include <QThreadPool>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <exception>

#include "core/ImageSource.h"

namespace {
    constexpr double k_min_zoom_factor = 0.01;
    constexpr double k_max_zoom_factor = 50.0;

    struct ImageTextureNode final : public QSGSimpleTextureNode {
        qint64 image_cache_key = 0;
        QSGSimpleTextureNode* image = this;  // A child drawn over the checkerboard if the image has transparency.
    };

    constexpr int k_checkerboard_square = 8;

    QImage checkerboard_tile() {
        QImage tile(2 * k_checkerboard_square, 2 * k_checkerboard_square, QImage::Format_RGB32);
        for (int y = 0; y < tile.height(); ++y) {
            for (int x = 0; x < tile.width(); ++x) {
                const bool light = (x < k_checkerboard_square) == (y < k_checkerboard_square);
                tile.setPixel(x, y, light ? 0xff999999 : 0xff666666);
            }
        }
        return tile;
    }

    struct DecodeThreadPool : QThreadPool {
        DecodeThreadPool() {
            setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 8));
            // Decoding uses Qt's own thread pool and fonts, so it can crash or hang once the application object is gone.
            connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
                clear();
                waitForDone();
            });
        }
    };

    QThreadPool& decode_thread_pool() {
        static DecodeThreadPool pool;
        return pool;
    }
}  // namespace

ImageItem::ImageItem(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setAcceptedMouseButtons(Qt::LeftButton);
}

void ImageItem::reload() {
    if (m_input_image.isNull()) {
        request_decode();
    }
}

void ImageItem::componentComplete() {
    QQuickItem::componentComplete();
    // Pixel snapping depends on the position in the window, and images move without resizing when reordered.
    if (QQuickItem* pane = parentItem()) {
        connect(pane, &QQuickItem::xChanged, this, &QQuickItem::update);
        connect(pane, &QQuickItem::yChanged, this, &QQuickItem::update);
    }
    center_on(image_middle());
    if (m_input_image.isNull()) {
        request_decode();
    } else {
        m_image = m_input_image;
    }
}

void ImageItem::geometryChange(const QRectF& new_geometry, const QRectF& old_geometry) {
    QQuickItem::geometryChange(new_geometry, old_geometry);
    if (new_geometry.size() != old_geometry.size()) {
        update_viewport_size();
    }
}

void ImageItem::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged) {
        m_device_pixel_ratio = std::max<qreal>(1.0, value.realValue);
        update_viewport_size();
    } else if (change == ItemSceneChange && value.window != nullptr) {
        m_device_pixel_ratio = std::max<qreal>(1.0, value.window->effectiveDevicePixelRatio());
        update_viewport_size();
    }
}

void ImageItem::update_viewport_size() {
    center_on(m_image_center);
    update();
    Q_EMIT viewport_changed();
}

QPointF ImageItem::image_middle() const { return QPointF(m_pixel_size.width(), m_pixel_size.height()) / 2.0; }

QPointF ImageItem::viewport_center() const { return QPointF(width(), height()) * m_device_pixel_ratio / 2.0; }

QPointF ImageItem::viewport_to_image_point(const QPointF& viewport_point) const {
    return m_image_center + (viewport_point - viewport_center()) / m_zoom_factor;
}

bool ImageItem::set_view(double zoom, QPointF center) {
    const double previous_zoom = m_zoom_factor;
    const QPointF previous_center = m_image_center;
    // Relative sync computes 1 / fit * fit, which can end just below 1 and would turn on smoothing at 100%.
    m_zoom_factor = qFuzzyCompare(zoom, 1.0) ? 1.0 : std::clamp(zoom, k_min_zoom_factor, k_max_zoom_factor);
    center_on(center);
    const bool zoom_changed = !qFuzzyCompare(previous_zoom, m_zoom_factor);
    if (!zoom_changed && m_image_center == previous_center) {
        return false;
    }
    update();
    if (zoom_changed) {
        Q_EMIT zoom_factor_changed();
    }
    return true;
}

// Keeps the image inside the viewport where it is larger, and centered where it is smaller.
void ImageItem::center_on(QPointF image_point) {
    m_image_center = image_point;
    if (m_pixel_size.isEmpty()) {
        return;
    }
    const QPointF half_visible = viewport_center() / m_zoom_factor;
    const double min_x = std::min(half_visible.x(), m_pixel_size.width() / 2.0);
    const double min_y = std::min(half_visible.y(), m_pixel_size.height() / 2.0);
    m_image_center.setX(std::clamp(image_point.x(), min_x, std::max(min_x, m_pixel_size.width() - half_visible.x())));
    m_image_center.setY(std::clamp(image_point.y(), min_y, std::max(min_y, m_pixel_size.height() - half_visible.y())));
}

void ImageItem::set_zoom_factor(double value) { set_view(value, m_image_center); }

void ImageItem::set_image_center(const QPointF& center_point) { set_view(m_zoom_factor, center_point); }

void ImageItem::set_best_fit() { set_view(best_fit_zoom(), image_middle()); }

double ImageItem::best_fit_zoom(const QSizeF& image_size) const noexcept {
    const QPointF viewport = viewport_center() * 2.0;
    if (viewport.x() <= 0.0 || viewport.y() <= 0.0 || image_size.isEmpty()) {
        return 1.0;
    }
    return std::clamp(std::min(viewport.x() / image_size.width(), viewport.y() / image_size.height()), k_min_zoom_factor,
                      k_max_zoom_factor);
}

QSGNode* ImageItem::updatePaintNode(QSGNode* old_node, UpdatePaintNodeData*) {
    auto* node = static_cast<ImageTextureNode*>(old_node);
    if (window() == nullptr || m_image.isNull()) {
        delete node;
        return nullptr;
    }

    const qint64 image_cache_key = m_image.cacheKey();
    if (node == nullptr || node->image_cache_key != image_cache_key) {
        delete node;
        node = new ImageTextureNode();

        QQuickWindow::CreateTextureOptions texture_flags;
        if (!m_image.hasAlphaChannel()) {
            texture_flags |= QQuickWindow::TextureIsOpaque;
        }
        QSGTexture* texture = window()->createTextureFromImage(m_image, texture_flags);
        if (texture == nullptr) {
            delete node;
            return nullptr;
        }

        if (m_image.hasAlphaChannel()) {
            node->image = new QSGSimpleTextureNode();
            node->appendChildNode(node->image);
            node->setOwnsTexture(true);
            node->setTexture(window()->createTextureFromImage(checkerboard_tile()));
            node->setFiltering(QSGTexture::Nearest);
            // The materials overwrite the wrap mode of the texture itself.
            for (QSGMaterial* material : {node->material(), node->opaqueMaterial()}) {
                auto* texture_material = static_cast<QSGOpaqueTextureMaterial*>(material);
                texture_material->setHorizontalWrapMode(QSGTexture::Repeat);
                texture_material->setVerticalWrapMode(QSGTexture::Repeat);
            }
        }
        node->image->setOwnsTexture(true);
        node->image->setTexture(texture);
        node->image_cache_key = image_cache_key;
    }

    // Snap the edges to whole device pixels of the window, so 100% stays 1:1 on scaled displays. Items can sit at fractional
    // device pixel positions there, so rounding in item coordinates is not enough.
    const double zoom = m_zoom_factor;
    const double dpr = m_device_pixel_ratio;
    const QPointF origin = mapToScene({}) * dpr;
    const QPointF image_top_left = -viewport_to_image_point({}) * zoom;
    node->image->setFiltering(zoom >= 1.0 ? QSGTexture::Nearest : QSGTexture::Linear);
    // At least one pixel, so tiny and thin images don't vanish when zoomed out.
    node->image->setRect((std::round(origin.x() + image_top_left.x()) - origin.x()) / dpr,
                         (std::round(origin.y() + image_top_left.y()) - origin.y()) / dpr,
                         std::max(1.0, std::round(m_image.width() * zoom)) / dpr, std::max(1.0, std::round(m_image.height() * zoom)) / dpr);
    if (node->image != node) {
        node->setRect(node->image->rect());
        // The software renderer can't repeat textures, so stretch one pixel to a plain gray there.
        const bool software = window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
        node->setSourceRect({{}, software ? QSizeF(1, 1) : node->rect().size()});
    }
    return node;
}

void ImageItem::wheelEvent(QWheelEvent* event) {
    Q_EMIT activated();
    event->accept();
    // Sideways scrolling has no vertical delta. Touchpads send many small deltas, so zoom 1.2x per 120 units (one wheel notch).
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        return;
    }
    const double zoom = std::clamp(m_zoom_factor * std::pow(1.2, delta / 120.0), k_min_zoom_factor, k_max_zoom_factor);
    const QPointF cursor = event->position() * m_device_pixel_ratio;
    // Keeps the image point under the cursor in place.
    if (set_view(zoom, viewport_to_image_point(cursor) - (cursor - viewport_center()) / zoom)) {
        Q_EMIT user_view_changed();
    }
}

void ImageItem::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QQuickItem::mousePressEvent(event);
        return;
    }
    Q_EMIT activated();
    m_dragging = true;
    m_last_drag_position = event->position();
    event->accept();
}

void ImageItem::mouseMoveEvent(QMouseEvent* event) {
    if (!m_dragging) {
        QQuickItem::mouseMoveEvent(event);
        return;
    }

    const QPointF delta = event->position() - m_last_drag_position;
    m_last_drag_position = event->position();
    event->accept();
    if (set_view(m_zoom_factor, m_image_center - delta * m_device_pixel_ratio / m_zoom_factor)) {
        Q_EMIT user_view_changed();
    }
}

void ImageItem::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
        event->accept();
        return;
    }
    QQuickItem::mouseReleaseEvent(event);
}

void ImageItem::request_decode() {
    decode_thread_pool().start([item = QPointer(this), path = m_source_path, apply_color_profile = m_apply_color_profile] {
        if (item == nullptr) {
            return;
        }

        QImage image;
        QString error;
        try {
            image = decode_image(path, apply_color_profile);
        } catch (const std::exception& ex) {
            error = QString::fromUtf8(ex.what());
        }
        const auto finish = [item, image, error] {
            if (item != nullptr) {
                item->finish_decode(image, error);
            }
        };
        QMetaObject::invokeMethod(qApp, finish, Qt::QueuedConnection);
    });
}

void ImageItem::finish_decode(const QImage& image, const QString& error) {
    if (image.isNull()) {
        Q_EMIT load_failed(error);
        return;
    }
    m_image = image;
    if (image.size() != m_pixel_size) {  // The file changed on disk since it was opened.
        m_pixel_size = image.size();
        Q_EMIT image_pixel_size_changed();
        update_viewport_size();
    }
    update();
    Q_EMIT snapshot_changed();
}
