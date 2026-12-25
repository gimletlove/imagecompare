#pragma once

#include <QImage>
#include <QSize>
#include <QString>

[[nodiscard]] QString canonical_image_path(const QString& path);
[[nodiscard]] QSize probe_image_size(const QString& path);
// Returns RGB32 or ARGB32_Premultiplied, the formats that drawing and heatmaps use without converting again.
[[nodiscard]] QImage decode_image(const QString& path, bool apply_color_profile);
