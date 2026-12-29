#include "MainWindow.h"

#include "ArchiveScreen.h"
#include "core/ArchiveAccess.h"

#include <QBuffer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QPdfDocument>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace bs {
namespace {

QJsonObject previewData(ArchiveAccess& archive, const ArchiveEntry& item, bool thumbnail = false) {
    constexpr std::uint64_t limit = 12 * 1024 * 1024;
    const auto path = QString::fromStdString(item.path);
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool image = QImageReader::supportedImageFormats().contains(suffix.toLatin1());
    const auto mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name();
    const bool pdf = mime == "application/pdf";
    const bool media = mime.startsWith("audio/") || mime.startsWith("video/");
    const bool text = mime.startsWith("text/") || mime == "application/json" || mime == "application/xml";
    if (item.size > limit || (thumbnail && !image) || (!image && !pdf && !media && !text)) return {};
    auto entry = archive.readEntry(item.path, limit);
    if (!entry) return {};
    const auto& bytes = entry.value();
    QByteArray data(reinterpret_cast<const char*>(bytes.data()), bytes.size());

    if (image || pdf) {
        QBuffer input(&data);
        input.open(QIODevice::ReadOnly);
        QImage picture;
        if (image) {
            QImageReader reader(&input);
            reader.setAutoTransform(true);
            auto dimensions = reader.size();
            if (!dimensions.isValid()) return {};
            dimensions.scale(thumbnail ? 112 : 600, thumbnail ? 112 : 680, Qt::KeepAspectRatio);
            reader.setScaledSize(dimensions);
            picture = reader.read();
        } else {
            QPdfDocument document;
            document.load(&input);
            if (document.pageCount() < 1) return {};
            auto dimensions = document.pagePointSize(0).toSize();
            dimensions.scale(thumbnail ? 112 : 600, thumbnail ? 112 : 680, Qt::KeepAspectRatio);
            if (!dimensions.isValid()) return {};
            picture = document.render(0, dimensions);
        }
        QByteArray png;
        QBuffer output(&png);
        output.open(QIODevice::WriteOnly);
        if (picture.isNull() || !picture.save(&output, "PNG")) return {};
        return {{"type", "image"}, {"data", QString::fromLatin1(png.toBase64())}};
    }
    if (media) {
        return {{"type", mime.startsWith("audio/") ? "audio" : "video"},
                {"mime", mime}, {"data", QString::fromLatin1(data.toBase64())}};
    }
    if (data.contains('\0')) return {};
    return {{"type", mime == "text/html" ? "html" : "text"}, {"data", QString::fromUtf8(data.left(96 * 1024))}};
}

} // namespace

void MainWindow::requestLivePreview(const QString& path) {
    previewSelection_ = path;
    ++previewRevision_;
    if (!previewRunning_) startLivePreview();
}

void MainWindow::startLivePreview() {
    if (previewSelection_.isEmpty()) return;
    const auto found = std::ranges::find(archiveEntries_, previewSelection_.toStdString(), &ArchiveEntry::path);
    if (found == archiveEntries_.end() || found->isDirectory || found->isEncrypted) return;
    const auto revision = previewRevision_;
    previewRunning_ = true;
    auto* watcher = new QFutureWatcher<QJsonObject>(this);
    connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, revision] {
        const auto data = watcher->result();
        watcher->deleteLater();
        previewRunning_ = false;
        if (revision == previewRevision_) {
            if (!data.isEmpty()) {
                auto content = data;
                content.insert("path", previewSelection_);
                screen_->setEntryPreview(content);
            }
        } else {
            startLivePreview();
        }
    });
    watcher->setFuture(QtConcurrent::run([source = dataPath(), item = *found, password = archivePassword_] {
        auto archive = ArchiveAccess::open(source.toStdString(), password);
        return archive ? previewData(archive.value(), item) : QJsonObject();
    }));
}

void MainWindow::requestThumbnails(const QString& paths) {
    if (archivePath_.isEmpty()) return;
    if (thumbnailsRunning_) {
        pendingThumbnails_ = paths;
        return;
    }
    const auto requests = QJsonDocument::fromJson(paths.toUtf8()).array();
    std::vector<ArchiveEntry> items;
    for (const auto& request : requests) {
        if (items.size() >= 24) break;
        const auto entry = request.toString().toStdString();
        const auto found = std::ranges::find(archiveEntries_, entry, &ArchiveEntry::path);
        if (found != archiveEntries_.end() && !found->isDirectory && !found->isEncrypted) items.push_back(*found);
    }
    if (items.empty()) return;
    thumbnailsRunning_ = true;
    const auto source = dataPath();
    const auto generation = documentGeneration_;
    auto* watcher = new QFutureWatcher<QJsonObject>(this);
    connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, source, generation] {
        const auto images = watcher->result();
        watcher->deleteLater();
        thumbnailsRunning_ = false;
        if (source == dataPath() && generation == documentGeneration_) screen_->setThumbnails(images);
        if (!pendingThumbnails_.isEmpty()) requestThumbnails(std::exchange(pendingThumbnails_, {}));
    });
    watcher->setFuture(QtConcurrent::run([source, items = std::move(items), password = archivePassword_] {
        QJsonObject images;
        auto archive = ArchiveAccess::open(source.toStdString(), password);
        if (!archive) return images;
        for (const auto& item : items) {
            const auto preview = previewData(archive.value(), item, true);
            if (!preview.isEmpty()) images.insert(QString::fromStdString(item.path), preview.value("data"));
        }
        return images;
    }));
}

} // namespace bs
