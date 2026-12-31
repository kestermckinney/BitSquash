#include "MainWindow.h"

#include "Preferences.h"
#include "platform/DesktopServices.h"

#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>

namespace bs {
namespace {

QString logFolder() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("Transcripts");
}

int retentionDays() {
    constexpr int days[]{0, 1, 7, 30, 180, 365};
    const auto selection = preference("prefs-advanced", "delete-old-logs", 3).toInt();
    return days[std::clamp(selection, 0, 5)];
}

void appendFile(const QString& path, const QByteArray& text) {
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) file.write(text);
}

} // namespace

void MainWindow::appendTranscript(const QString& message, const QString& path) {
    const auto stamp = QDateTime::currentDateTime();
    const auto line = QStringLiteral("%1  %2").arg(stamp.time().toString(Qt::ISODate), message);
    transcript_ << line;
    constexpr qsizetype savedEntries = 2000;
    if (transcript_.size() > savedEntries) transcript_.remove(0, transcript_.size() - savedEntries);
    if (preference("prefs-advanced", "log-detail", 0).toInt() == 1) return;
    const auto folder = logFolder();
    if (!QDir().mkpath(folder)) return;
    const QDir root(folder);
    const auto bytes = line.toUtf8() + '\n';
    appendFile(root.filePath(stamp.date().toString(Qt::ISODate) + ".log"), bytes);
    const auto archive = path.isEmpty() ? archivePath_ : path;
    if (!archive.isEmpty()) {
        const auto id = QCryptographicHash::hash(archive.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
        const auto title = QFileInfo(archive).fileName().left(90);
        appendFile(root.filePath(title + '-' + QString::fromLatin1(id) + ".log"), bytes);
    }
}

void MainWindow::cleanTranscripts() {
    const int days = retentionDays();
    if (days == 0) return;
    const auto boundary = QDateTime::currentDateTime().addDays(-days);
    for (const auto& log : QDir(logFolder()).entryInfoList({"*.log"}, QDir::Files | QDir::NoSymLinks)) {
        if (log.lastModified() < boundary) QFile::remove(log.absoluteFilePath());
    }
}

void MainWindow::showTranscript() {
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Transcript"));
    dialog->resize(815, 420);
    auto* layout = new QVBoxLayout(dialog);
    auto* toolbar = new QHBoxLayout;
    layout->addLayout(toolbar);
    auto* sort = new QComboBox(dialog);
    sort->addItems({tr("Sort by Date"), tr("Sort by Name")});
    toolbar->addWidget(sort);
#ifdef Q_OS_LINUX
    auto* reveal = new QPushButton(tr("Show in Files"), dialog);
#else
    auto* reveal = new QPushButton(tr("Show in Finder"), dialog);
#endif
    toolbar->addWidget(reveal);
    auto* remove = new QPushButton(tr("Move Log to Trash"), dialog);
    toolbar->addWidget(remove);
    auto* cleanup = new QPushButton(tr("Clear Old Logs…"), dialog);
    toolbar->addWidget(cleanup);
    toolbar->addStretch();
    auto* split = new QSplitter(dialog);
    auto* files = new QListWidget(split);
    auto* document = new QPlainTextEdit(split);
    document->setReadOnly(true);
    split->addWidget(files);
    split->addWidget(document);
    split->setStretchFactor(1, 1);
    layout->addWidget(split);
    auto refresh = [files, sort] {
        const auto previous = files->currentItem() ? files->currentItem()->data(Qt::UserRole).toString() : QString();
        files->clear();
        auto* current = new QListWidgetItem(tr("This Session"), files);
        const auto logs = QDir(logFolder()).entryInfoList({"*.log"}, QDir::Files | QDir::NoSymLinks,
                                                         sort->currentIndex() == 0 ? QDir::Time : QDir::Name);
        for (const auto& file : logs) {
            auto* item = new QListWidgetItem(file.completeBaseName(), files);
            item->setData(Qt::UserRole, file.absoluteFilePath());
            item->setToolTip(file.absoluteFilePath());
            if (previous == file.absoluteFilePath()) current = item;
        }
        files->setCurrentItem(current);
    };
    connect(files, &QListWidget::currentItemChanged, dialog, [this, document, reveal, remove](const QListWidgetItem* item) {
        const auto path = item ? item->data(Qt::UserRole).toString() : QString();
        reveal->setEnabled(!path.isEmpty());
        remove->setEnabled(!path.isEmpty());
        if (path.isEmpty()) {
            document->setPlainText(transcript_.join('\n'));
        } else {
            QFile file(path);
            constexpr qint64 displayLimit = 2 * 1024 * 1024;
            if (!file.open(QIODevice::ReadOnly)) {
                document->setPlainText(file.errorString());
                return;
            }
            if (file.size() > displayLimit) file.seek(file.size() - displayLimit);
            document->setPlainText(QString::fromUtf8(file.read(displayLimit)));
        }
    });
    connect(sort, &QComboBox::currentIndexChanged, dialog, refresh);
    connect(reveal, &QPushButton::clicked, dialog, [files] {
        if (files->currentItem()) revealInFileManager(files->currentItem()->data(Qt::UserRole).toString());
    });
    connect(remove, &QPushButton::clicked, dialog, [dialog, files, refresh] {
        if (!files->currentItem()) return;
        const auto path = files->currentItem()->data(Qt::UserRole).toString();
        if (path.isEmpty() || QMessageBox::question(dialog, tr("Move Log to Trash"),
            tr("Move the selected log to the Trash?")) != QMessageBox::Yes) return;
        QFile file(path);
        if (!file.moveToTrash()) QMessageBox::warning(dialog, tr("Move Log to Trash"), file.errorString());
        refresh();
    });
    connect(cleanup, &QPushButton::clicked, dialog, [dialog, refresh] {
        const int days = retentionDays();
        if (days == 0) {
            QMessageBox::information(dialog, tr("Clear Old Logs"), tr("Log retention is set to Never in Settings."));
            return;
        }
        if (QMessageBox::question(dialog, tr("Clear Old Logs"),
            tr("Move logs older than %n day(s) to the Trash?", nullptr, days)) != QMessageBox::Yes) return;
        const auto boundary = QDateTime::currentDateTime().addDays(-days);
        const auto logs = QDir(logFolder()).entryInfoList({"*.log"}, QDir::Files | QDir::NoSymLinks);
        int failures = 0;
        for (const auto& log : logs) {
            if (log.lastModified() >= boundary) continue;
            QFile file(log.absoluteFilePath());
            if (!file.moveToTrash()) ++failures;
        }
        if (failures) QMessageBox::warning(dialog, tr("Clear Old Logs"), tr("%n log(s) could not be moved.", nullptr, failures));
        refresh();
    });
    refresh();
    dialog->show();
}

} // namespace bs
