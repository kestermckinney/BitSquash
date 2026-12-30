#pragma once

#include <QStringList>

class QString;
class QWidget;

namespace bs {

void revealInFileManager(const QString& path);
void shareFile(QWidget* parent, const QString& path);
void manageArchiveTypes(QWidget* parent);
void openExtensionSettings();
void setDockIconVisible(bool visible);
void notifyFinderSettings(); // Makes the Finder extension read its folders again.
void publishFinderProgress(const QString& path, int progress);
void registerScripts();
void indexArchiveForSearch(const QString& path, const QStringList& entries, const QString& comment);
void removeArchiveFromSearch(const QString& path);
qint64 fileClipboardChangeCount();
QStringList readFilesFromClipboard();

} // namespace bs
