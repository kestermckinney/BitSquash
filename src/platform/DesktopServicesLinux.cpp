#include "DesktopServices.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>

#include <QDBusConnection>
#include <QDBusMessage>

namespace bs {
namespace {

QString fileManagerBusName() {
    // A portal-aware file manager implements the standard interface.
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("NameHasOwner"));
    call << QStringLiteral("org.freedesktop.FileManager1");
    const auto reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 800);
    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty() &&
        reply.arguments().constFirst().toBool()) {
        return QStringLiteral("org.freedesktop.FileManager1");
    }
    return {};
}

} // namespace

void revealInFileManager(const QString& path) {
    const QFileInfo item(path);
    const auto uri = QUrl::fromLocalFile(item.absoluteFilePath()).toString(QUrl::FullyEncoded);
    const auto bus = fileManagerBusName();
    if (!bus.isEmpty()) {
        QDBusMessage call = QDBusMessage::createMethodCall(
            bus, QStringLiteral("/org/freedesktop/FileManager1"), bus,
            QStringLiteral("ShowItems"));
        call << QStringList{uri} << QStringLiteral("");
        const auto reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 1500);
        if (reply.type() != QDBusMessage::ErrorMessage) return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(item.absolutePath()));
}

void shareFile(QWidget*, const QString& path) {
    auto* contents = new QMimeData;
    contents->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(contents);
}

void manageArchiveTypes(QWidget* parent) {
    // GNOME does not expose a reliable cross-desktop API for per-type handlers, but
    // xdg-mime writes the same mimeapps.list that Files and GNOME Settings read.
    const auto desktop = QStringLiteral("org.bitsquash.BitSquash.desktop");
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Default Archive Types"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* description = new QLabel(QObject::tr("Choose which archive formats open in BitSquash by default."), &dialog);
    description->setWordWrap(true);
    layout->addWidget(description);
    const QList<QPair<QString, QStringList>> groups{
        {QObject::tr("ZIP archive"), {".zip", ".zipx"}},
        {QObject::tr("7-Zip archive"), {".7z"}},
        {QObject::tr("TAR archive"), {".tar"}},
        {QObject::tr("Gzip archive"), {".gz", ".tgz"}},
        {QObject::tr("Bzip2 archive"), {".bz2", ".tbz"}},
        {QObject::tr("XZ archive"), {".xz", ".txz"}},
        {QObject::tr("Zstandard archive"), {".zst", ".tzst"}},
        {QObject::tr("ISO image"), {".iso"}},
        {QObject::tr("DEB package"), {".deb"}},
        {QObject::tr("RPM package"), {".rpm"}},
    };
    QList<QCheckBox*> boxes;
    const auto xdgTool = [] {
        auto path = QStandardPaths::findExecutable(QStringLiteral("xdg-mime"));
        if (!path.isEmpty()) return path;
        return QStringLiteral("xdg-mime");
    };
    const auto currentMime = [&xdgTool](const QString& mime) {
        QProcess process;
        process.start(xdgTool(), {QStringLiteral("query"), QStringLiteral("default"), mime});
        process.waitForFinished(1500);
        return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    };
    const auto mimeFor = [](const QString& ext) {
        static const QHash<QString, QString> known{
            {".zip", "application/zip"}, {".zipx", "application/zip"},
            {".7z", "application/x-7z-compressed"},
            {".tar", "application/x-tar"},
            {".gz", "application/gzip"}, {".tgz", "application/gzip"},
            {".bz2", "application/x-bzip2"}, {".tbz", "application/x-bzip"},
            {".xz", "application/x-xz"}, {".txz", "application/x-xz"},
            {".zst", "application/zstd"}, {".tzst", "application/zstd"},
            {".iso", "application/x-cd-image"},
            {".deb", "application/vnd.debian.binary-package"},
            {".rpm", "application/x-rpm"},
        };
        return known.value(ext);
    };
    for (const auto& [name, extensions] : groups) {
        QStringList labels;
        bool selected = true;
        for (const auto& extension : extensions) {
            labels << extension;
            const auto mime = mimeFor(extension);
            const auto handler = currentMime(mime);
            if (!handler.isEmpty() && handler != desktop) selected = false;
        }
        auto* box = new QCheckBox(name + QStringLiteral("  (%1)").arg(labels.join(QStringLiteral(", "))), &dialog);
        box->setChecked(selected);
        box->setProperty("mime", mimeFor(extensions.constFirst()));
        boxes << box;
        layout->addWidget(box);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    QSettings settings;
    for (auto* box : boxes) {
        const auto mime = box->property("mime").toString();
        if (mime.isEmpty()) continue;
        const auto handler = currentMime(mime);
        const auto previousKey = QStringLiteral("previous-handler/") + mime;
        QProcess process;
        if (box->isChecked()) {
            if (!handler.isEmpty() && handler != desktop) settings.setValue(previousKey, handler);
            process.start(xdgTool(), {QStringLiteral("default"), desktop, mime});
        } else {
            if (handler != desktop) continue;
            const auto previous = settings.value(previousKey).toString();
            if (previous.isEmpty()) continue;
            process.start(xdgTool(), {QStringLiteral("default"), previous, mime});
        }
        process.waitForFinished(1500);
        if (process.exitCode() != 0 || process.exitStatus() != QProcess::NormalExit) {
            QMessageBox::warning(parent, QObject::tr("Archive Types"),
                QObject::tr("Could not change the default app for %1.").arg(mime));
            return;
        }
    }
}

void openExtensionSettings() {
    // GNOME Files extensions are files in the user data directory; show their folder.
    const auto folder = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath(QStringLiteral("nautilus-python/extensions"));
    if (!QDir().mkpath(folder)) return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void setDockIconVisible(bool) {}
void publishFinderProgress(const QString&, int) {}
void registerScripts() {}
void indexArchiveForSearch(const QString&, const QStringList&, const QString&) {}
void removeArchiveFromSearch(const QString&) {}

qint64 fileClipboardChangeCount() {
    // Wayland does not expose a clipboard sequence number to unprivileged apps.
    return -1;
}

QStringList readFilesFromClipboard() {
    QStringList paths;
    const auto* mime = QApplication::clipboard()->mimeData();
    if (!mime) return paths;
    for (const auto& url : mime->urls()) {
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    return paths;
}

} // namespace bs
