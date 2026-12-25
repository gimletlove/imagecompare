#include "core/WorkspaceModel.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <algorithm>
#include <utility>

namespace {
    QString source_details(const QString& path, const QSize& pixel_size) {
        const QString file_size = QLocale().formattedDataSize(QFileInfo(path).size(), 2, QLocale::DataSizeTraditionalFormat);
        return QStringLiteral("%1x%2 • %3").arg(pixel_size.width()).arg(pixel_size.height()).arg(file_size);
    }
}  // namespace

WorkspaceModel::WorkspaceModel(QObject* parent) : QAbstractListModel(parent) {}

int WorkspaceModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : entry_count(); }

QVariant WorkspaceModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size()) {
        return {};
    }

    const auto& entry = m_entries[index.row()];
    switch (role) {
        case EntryIdRole:
            return entry.entry_id;
        case SourcePathRole:
            return entry.source_path;
        case VisiblePathRole:
            return QDir::toNativeSeparators(entry.visible_path);
        case PixelSizeRole:
            return entry.pixel_size;
        case HeatmapRole:
            return entry.heatmap;
        case TitleRole:
            return entry.title;
        case SubtitleRole:
            return entry.subtitle;
        case IsSourceRole:
            return entry.is_source();
        default:
            return {};
    }
}

QHash<int, QByteArray> WorkspaceModel::roleNames() const {
    return {
        {EntryIdRole, "entryId"},      {SourcePathRole, "sourcePath"}, {VisiblePathRole, "visiblePath"}, {PixelSizeRole, "pixelSize"},
        {HeatmapRole, "heatmapImage"}, {TitleRole, "title"},           {SubtitleRole, "subtitle"},       {IsSourceRole, "isSource"},
    };
}

void WorkspaceModel::add_source(const QString& path, const QString& visible_path, const QSize& pixel_size) {
    WorkspaceEntry entry;
    entry.source_path = path;
    entry.visible_path = visible_path;
    entry.pixel_size = pixel_size;
    entry.subtitle = source_details(path, pixel_size);
    append_entry(std::move(entry));
}

void WorkspaceModel::add_heatmap(const QImage& heatmap, const QString& subtitle) {
    WorkspaceEntry entry;
    entry.pixel_size = heatmap.size();
    entry.heatmap = heatmap;
    entry.title = QStringLiteral("Heatmap");
    entry.subtitle = subtitle;
    append_entry(std::move(entry));
}

void WorkspaceModel::append_entry(WorkspaceEntry entry) {
    entry.entry_id = QUuid::createUuid();
    const int row = entry_count();
    beginInsertRows(QModelIndex(), row, row);
    m_entries.push_back(std::move(entry));
    endInsertRows();
    update_titles();
    Q_EMIT images_changed();
}

// Images with the same file name also show as many folders as it takes to tell them apart.
void WorkspaceModel::update_titles() {
    for (int row = 0; row < entry_count(); ++row) {
        WorkspaceEntry& entry = m_entries[row];
        if (!entry.is_source()) {
            continue;
        }
        int parts = 1;
        QString title = entry.visible_path.section(u'/', -parts);
        // Two images can have the same visible path in Flatpak. No folder tells those apart.
        while (std::ranges::any_of(m_entries, [&](const WorkspaceEntry& other) {
            return other.visible_path != entry.visible_path && other.visible_path.section(u'/', -parts) == title;
        })) {
            ++parts;
            title = entry.visible_path.section(u'/', -parts);
        }
        if (title != entry.title) {
            entry.title = title;
            Q_EMIT dataChanged(index(row), index(row), {TitleRole});
        }
    }
}

WorkspaceEntry WorkspaceModel::entry_at(int index) const { return m_entries.at(index); }

bool WorkspaceModel::remove_entry(const QUuid& entry_id) {
    const auto entry = std::ranges::find(m_entries, entry_id, &WorkspaceEntry::entry_id);
    if (entry == m_entries.end()) {
        return false;
    }

    const int index = static_cast<int>(entry - m_entries.begin());
    beginRemoveRows(QModelIndex(), index, index);
    m_entries.erase(entry);
    endRemoveRows();
    update_titles();
    Q_EMIT images_changed();
    return true;
}

void WorkspaceModel::remove_heatmap() {
    const auto entry = std::ranges::find_if(m_entries, &WorkspaceEntry::is_heatmap);
    if (entry != m_entries.end()) {
        (void)remove_entry(entry->entry_id);
    }
}

bool WorkspaceModel::move_entry(const QUuid& entry_id, int direction) {
    const auto entry = std::ranges::find(m_entries, entry_id, &WorkspaceEntry::entry_id);
    if (entry == m_entries.end()) {
        return false;
    }
    const int from = static_cast<int>(entry - m_entries.begin());

    const int to = std::clamp(from + (direction < 0 ? -1 : 1), 0, entry_count() - 1);
    if (from == to) {
        return false;
    }

    beginMoveRows(QModelIndex(), from, from, QModelIndex(), to > from ? to + 1 : to);
    m_entries.move(from, to);
    endMoveRows();
    return true;
}

void WorkspaceModel::toggle_color_profile() {
    m_apply_color_profile = !m_apply_color_profile;
    Q_EMIT apply_color_profile_changed();
    reload_images();
}

void WorkspaceModel::reload_images() {
    // The old images stay on screen while the new ones decode, but a heatmap must not use them.
    for (WorkspaceEntry& entry : m_entries) {
        entry.source_image = {};
    }
    Q_EMIT images_changed();
    Q_EMIT reload_requested();
}

bool WorkspaceModel::decoding() const {
    return std::ranges::any_of(m_entries, [](const WorkspaceEntry& entry) { return entry.is_source() && entry.source_image.isNull(); });
}

bool WorkspaceModel::can_build_heatmap() const {
    return m_entries.size() == 2 && !decoding() && m_entries[0].source_image.size() == m_entries[1].source_image.size();
}

void WorkspaceModel::set_source_image(const QString& entry_id, const QImage& image) {
    const auto entry = std::ranges::find(m_entries, QUuid(entry_id), &WorkspaceEntry::entry_id);
    if (entry == m_entries.end()) {
        return;
    }
    entry->source_image = image;
    entry->subtitle = source_details(entry->source_path, image.size());  // The file may have changed on disk.
    const QModelIndex changed = index(static_cast<int>(entry - m_entries.begin()));
    Q_EMIT dataChanged(changed, changed, {SubtitleRole});
    Q_EMIT images_changed();
}
