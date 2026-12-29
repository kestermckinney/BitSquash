#include "DesktopServices.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMimeData>
#include <QMessageBox>
#include <QUrl>

namespace bs {

void revealInFileManager(const QString& path) {
    const QFileInfo item(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(item.absolutePath()));
}

void shareFile(QWidget*, const QString& path) {
    auto* contents = new QMimeData;
    contents->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(contents);
}

void manageArchiveTypes(QWidget* parent) {
    QMessageBox::information(parent, QObject::tr("Archive Types"), QObject::tr("Manage file associations in your desktop settings."));
}

void openExtensionSettings() {}
void setDockIconVisible(bool) {}
void notifyFinderSettings() {}
void publishFinderProgress(const QString&, int) {}
void registerScripts() {}

void indexArchiveForSearch(const QString&, const QStringList&, const QString&) {}
void removeArchiveFromSearch(const QString&) {}

qint64 fileClipboardChangeCount() { return -1; }
QStringList readFilesFromClipboard() {
    QStringList paths;
    for (const auto& url : QApplication::clipboard()->mimeData()->urls()) {
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    return paths;
}

} // namespace bs
