#include "DesktopServices.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMimeData>
#include <QMessageBox>
#include <QUrl>
#ifdef Q_OS_WIN
#include <QDir>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace bs {

void revealInFileManager(const QString& path) {
    const QFileInfo item(path);
#ifdef Q_OS_WIN
    if (item.exists()) {
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        PIDLIST_ABSOLUTE selection = nullptr;
        const auto native = QDir::toNativeSeparators(item.absoluteFilePath()).toStdWString();
        auto result = SHParseDisplayName(native.c_str(), nullptr, &selection, 0, nullptr);
        if (SUCCEEDED(result)) result = SHOpenFolderAndSelectItems(selection, 0, nullptr, 0);
        CoTaskMemFree(selection);
        if (SUCCEEDED(initialized)) CoUninitialize();
        if (SUCCEEDED(result)) return;
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(item.absolutePath()));
}

void shareFile(QWidget*, const QString& path) {
    auto* contents = new QMimeData;
    contents->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(contents);
}

void manageArchiveTypes(QWidget* parent) {
#ifdef Q_OS_WIN
    if (QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps")))) return;
#endif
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
