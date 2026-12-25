#include "app/ApplicationController.h"

#ifdef IMAGECOMPARE_FLATPAK
#include <KUrlMimeData>
#endif
#include <QClipboard>
#ifdef IMAGECOMPARE_FLATPAK
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#endif
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QImageWriter>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTextDocument>
#include <QUrl>
#ifdef IMAGECOMPARE_FLATPAK
#include <QVariantMap>
#endif
#include <QWindow>
#include <algorithm>
#include <exception>
#include <utility>

#include "core/ImageSource.h"

#ifdef IMAGECOMPARE_FLATPAK
#include <sys/types.h>
#include <sys/xattr.h>
#endif

namespace {
    QString image_dialog_filter() {
        QStringList patterns;
        for (const QByteArray& format : QImageReader::supportedImageFormats()) {
            patterns.push_back(QStringLiteral("*.%1").arg(QString::fromLatin1(format).toLower()));
        }
        patterns.removeDuplicates();
        std::sort(patterns.begin(), patterns.end());
        // The loader detects the format from the content, so files with other extensions open too.
        return QStringLiteral("Images (%1);;All files (*)").arg(patterns.join(u' '));
    }

    QList<QUrl> dropped_urls(const QMimeData* mime_data) {
#ifdef IMAGECOMPARE_FLATPAK
        if (QList<QUrl> urls = KUrlMimeData::urlsFromMimeData(mime_data, KUrlMimeData::PreferLocalUrls); !urls.isEmpty()) {
            return urls;
        }
#endif
        return mime_data->urls();
    }

    QString write_png(const QImage& image, const QString& output_path) {
        const auto failure = [&output_path](const QString& detail) {
            return QStringLiteral("Failed to export heatmap to '%1': %2").arg(output_path, detail);
        };
        QSaveFile output(output_path);
        if (!output.open(QIODevice::WriteOnly)) {
            return failure(output.errorString());
        }

        {
            QImageWriter writer(&output, QByteArrayLiteral("png"));
            writer.setCompression(1);
            // The writer calls a full disk "Unknown error", so commit() reports file errors below.
            if (!writer.write(image) && output.error() == QFileDevice::NoError) {
                return failure(writer.errorString());
            }
        }
        if (!output.commit()) {
            return failure(output.errorString());
        }
        return {};
    }

#ifdef IMAGECOMPARE_FLATPAK
    QString document_portal_host_path(const QString& path) {
        if (path.isEmpty()) {
            return {};
        }

        const QByteArray native_path = QFile::encodeName(path);
        constexpr const char* k_host_path_attribute = "user.document-portal.host-path";
        const ssize_t size = getxattr(native_path.constData(), k_host_path_attribute, nullptr, 0);
        constexpr ssize_t k_max_attribute_size = 64 * 1024;
        if (size <= 0 || size > k_max_attribute_size) {
            return {};
        }

        QByteArray value(size, Qt::Uninitialized);
        const ssize_t read_size = getxattr(native_path.constData(), k_host_path_attribute, value.data(), value.size());
        if (read_size <= 0 || read_size > value.size()) {
            return {};
        }
        value.resize(read_size);
        return QFile::decodeName(value);
    }

    bool open_containing_folder_with_portal(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }

        QDBusInterface portal(QStringLiteral("org.freedesktop.portal.Desktop"), QStringLiteral("/org/freedesktop/portal/desktop"),
                              QStringLiteral("org.freedesktop.portal.OpenURI"), QDBusConnection::sessionBus());
        if (!portal.isValid()) {
            return false;
        }

        const QDBusMessage reply = portal.call(QStringLiteral("OpenDirectory"), QString(),
                                               QVariant::fromValue(QDBusUnixFileDescriptor(file.handle())), QVariantMap{});
        if (reply.type() == QDBusMessage::ErrorMessage) {
            qWarning().noquote() << "Failed to open containing folder through portal:" << reply.errorMessage();
            return false;
        }
        return true;
    }
#endif

    // File names may look like HTML. Escaped, because KDE's message box ignores QMessageBox::setTextFormat().
    QString message_box_text(const QString& text) { return Qt::convertFromPlainText(text, Qt::WhiteSpaceNormal); }

    // Flatpak opens images through /run/user/.../doc, so ask the portal where they really are.
    QString user_visible_path(const QString& path) {
#ifdef IMAGECOMPARE_FLATPAK
        if (const QString host_path = document_portal_host_path(path); !host_path.isEmpty()) {
            return host_path;
        }
#endif
        return path;
    }
}  // namespace

ApplicationController::ApplicationController(QObject* parent) : QObject(parent), m_workspace(this), m_image_comparison(this) {
    connect(&m_image_comparison, &ImageComparison::finished, this, &ApplicationController::on_comparison_finished);
}

void ApplicationController::import_image_paths(const QStringList& paths) {
    QSet<QString> existing_source_paths;
    int over_limit = 0;
    for (int index = 0; index < m_workspace.entry_count(); ++index) {
        const auto entry = m_workspace.entry_at(index);
        if (entry.is_source()) {
            existing_source_paths.insert(canonical_image_path(entry.source_path));
        }
    }

    for (const QString& raw_path : paths) {
        QString normalized_path = raw_path;
        if (normalized_path.isEmpty()) {
            continue;
        }

        const QUrl input_url(normalized_path);
        if (input_url.isValid() && input_url.isLocalFile()) {
            normalized_path = input_url.toLocalFile();
        }

        const QString canonical_path = canonical_image_path(normalized_path);
        if (existing_source_paths.contains(canonical_path)) {
            continue;
        }
        if (m_workspace.entry_count() >= WorkspaceModel::k_max_entries) {
            ++over_limit;
            continue;
        }

        // The cleaned path reads better, but for "link/../x.png" it can name another file.
        QString path = QFileInfo(normalized_path).absoluteFilePath();
        if (canonical_image_path(path) != canonical_path) {
            path = canonical_path;
        }
        try {
            m_workspace.add_source(path, user_visible_path(path), probe_image_size(canonical_path));
            existing_source_paths.insert(canonical_path);
            clear_existing_heatmap();
        } catch (const std::exception& ex) {
            report_error(QString::fromUtf8(ex.what()));
        }
    }
    if (over_limit > 0) {
        report_error(QStringLiteral("At most %1 images can be open. Not opened: %2").arg(WorkspaceModel::k_max_entries).arg(over_limit));
    }
}

// Without a transient parent, a click on the main window covers the dialog.
int ApplicationController::exec_dialog(QDialog& dialog) {
    dialog.winId();  // Creates windowHandle().
    dialog.windowHandle()->setTransientParent(m_window);
    return dialog.exec();
}

void ApplicationController::open_images_with_native_dialog() {
    QFileDialog dialog(nullptr, QStringLiteral("Open Images"), {}, image_dialog_filter());
    dialog.setFileMode(QFileDialog::ExistingFiles);
    dialog.setSupportedSchemes({QStringLiteral("file")});
    for (int index = m_workspace.entry_count() - 1; index >= 0; --index) {
        if (const auto entry = m_workspace.entry_at(index); entry.is_source()) {
            dialog.setDirectory(QFileInfo(entry.visible_path).path());
            break;
        }
    }
    if (exec_dialog(dialog) == QDialog::Accepted) {
        import_image_paths(dialog.selectedFiles());
    }
}

bool ApplicationController::remove_workspace_entry_by_id(const QString& entry_id) {
    if (!m_workspace.remove_entry(QUuid(entry_id))) {
        return false;
    }
    clear_existing_heatmap();
    return true;
}

bool ApplicationController::move_workspace_entry_by_id(const QString& entry_id, int direction) {
    return m_workspace.move_entry(QUuid(entry_id), direction);
}

void ApplicationController::copy_path_to_clipboard(const QString& path) const {
    if (path.isEmpty() || QGuiApplication::clipboard() == nullptr) {
        return;
    }
    QGuiApplication::clipboard()->setText(path);
}

void ApplicationController::open_containing_folder(const QString& path) const {
    const QFileInfo file_info(path);
    if (path.isEmpty() || file_info.absolutePath().isEmpty()) {
        return;
    }
#ifdef IMAGECOMPARE_FLATPAK
    if (file_info.exists() && open_containing_folder_with_portal(path)) {
        return;
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(file_info.absolutePath()));
}

void ApplicationController::export_heatmap_by_id(const QString& entry_id) {
    const QUuid parsed_entry_id(entry_id);
    QImage heatmap;
    for (int index = 0; index < m_workspace.entry_count(); ++index) {
        const auto entry = m_workspace.entry_at(index);
        if (entry.entry_id == parsed_entry_id && entry.is_heatmap()) {
            heatmap = entry.heatmap;
            break;
        }
    }
    if (heatmap.isNull()) {
        return;
    }

    QString default_directory = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (default_directory.isEmpty()) {
        default_directory = QDir::homePath();
    }
    const QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HHmmss"));
    const QString default_path = QDir(default_directory).filePath(QStringLiteral("imagecompare-heatmap-%1.png").arg(timestamp));
    QFileDialog dialog(nullptr, QStringLiteral("Export Heatmap"), default_path, QStringLiteral("PNG Image (*.png)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setSupportedSchemes({QStringLiteral("file")});
    QString output_path = exec_dialog(dialog) == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString();
    if (output_path.isEmpty()) {
        return;
    }
#ifndef IMAGECOMPARE_FLATPAK
    // Not in Flatpak: its portal only saves under the name chosen in the dialog.
    if (QFileInfo(output_path).suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive) != 0) {
        output_path += QStringLiteral(".png");
        // The dialog checked for an existing file without the extension, so check the final name here.
        if (QFileInfo::exists(output_path)) {
            const QString text = QStringLiteral("'%1' already exists. Replace it?").arg(QFileInfo(output_path).fileName());
            QMessageBox question(QMessageBox::Question, QStringLiteral("Export Heatmap"), message_box_text(text),
                                 QMessageBox::Yes | QMessageBox::No);
            if (exec_dialog(question) != QMessageBox::Yes) {
                return;
            }
        }
    }
#endif
    if (const QString error = write_png(heatmap, output_path); !error.isEmpty()) {
        report_error(error);
    }
}

void ApplicationController::report_error(const QString& message) {
    qWarning().noquote() << message;
    m_pending_errors.push_back(message);
    if (m_pending_errors.size() > 1) {
        return;
    }
    // Queued, so a drop or startup import finishes and the window is shown before the dialog opens.
    QMetaObject::invokeMethod(
        this,
        [this] {
            constexpr qsizetype k_max_listed_errors = 10;
            // Shown errors stay in the list until the box closes, so errors arriving meanwhile wait for the next box.
            while (!m_pending_errors.isEmpty()) {
                const qsizetype shown = m_pending_errors.size();
                QStringList errors = m_pending_errors.first(std::min(shown, k_max_listed_errors));
                if (shown > k_max_listed_errors) {
                    errors.push_back(QStringLiteral("…and %1 more.").arg(shown - k_max_listed_errors));
                }
                QMessageBox box(QMessageBox::Warning, QStringLiteral("Image Compare"), message_box_text(errors.join(u'\n')));
                exec_dialog(box);
                m_pending_errors.remove(0, shown);
            }
        },
        Qt::QueuedConnection);
}

void ApplicationController::toggle_color_mode() {
    clear_existing_heatmap();
    m_workspace.toggle_color_profile();
}

void ApplicationController::reload_images() {
    clear_existing_heatmap();
    m_workspace.reload_images();
}

void ApplicationController::clear_existing_heatmap() {
    m_workspace.remove_heatmap();
    cancel_comparison();
}

void ApplicationController::build_heatmap() {
    if (heatmap_in_progress() || !m_workspace.can_build_heatmap()) {
        return;
    }

    m_heatmap_in_progress = true;
    m_image_comparison.start(m_workspace.entry_at(0).source_image, m_workspace.entry_at(1).source_image);
    Q_EMIT heatmap_in_progress_changed();
}

void ApplicationController::set_window(QWindow* window) {
    m_window = window;
    window->installEventFilter(this);
}

WorkspaceModel* ApplicationController::workspace() noexcept { return &m_workspace; }

bool ApplicationController::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::Drop) {
        auto* drop_event = static_cast<QDropEvent*>(event);
        const QList<QUrl> urls = dropped_urls(drop_event->mimeData());
        if (!urls.isEmpty()) {
            if (event->type() == QEvent::Drop) {
                // Queued: the first pane adds an event filter to the window, and Qt then calls this filter again for the same drop.
                const auto import_later = [this, paths = QUrl::toStringList(urls)] { import_image_paths(paths); };
                QMetaObject::invokeMethod(this, import_later, Qt::QueuedConnection);
            }
            drop_event->acceptProposedAction();
        }
    }
    return QObject::eventFilter(watched, event);
}

void ApplicationController::on_comparison_finished(ComparisonResult result) {
    m_heatmap_in_progress = false;
    Q_EMIT heatmap_in_progress_changed();

    if (!result.error.isEmpty()) {
        report_error(QStringLiteral("Failed to build heatmap: %1").arg(result.error));
        return;
    }
    if (result.heatmap.isNull()) {
        return;
    }
    m_workspace.add_heatmap(result.heatmap, QStringLiteral("SSIM %1").arg(result.ssim, 0, 'f', 6));
}

void ApplicationController::cancel_comparison() {
    m_image_comparison.cancel();
    if (!m_heatmap_in_progress) {
        return;
    }
    m_heatmap_in_progress = false;
    Q_EMIT heatmap_in_progress_changed();
}
