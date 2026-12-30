#include "MainWindow.h"

#include "ArchiveScreen.h"
#include "Preferences.h"
#include "platform/DesktopServices.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QDragEnterEvent>
#include <QHeaderView>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bs {

namespace {

constexpr auto pathsKey = "favoriteFolders";
constexpr auto visibilityKey = "favoriteFolderVisibility";
constexpr auto trashKey = "offer-the-trash-in-the-move-menu";
constexpr int allSurfaces = 0b111;

QStringList defaultFolders() {
    return {QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)};
}

class PlacesTable final : public QTreeWidget {
public:
    explicit PlacesTable(QWidget* parent) : QTreeWidget(parent) {
        setHeaderLabels({tr("Folder"), tr("Sidebar"), tr("Move Menu"), tr("Extract Menu")});
        header()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < columnCount(); ++column) {
            header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
        }
        setRootIsDecorated(false);
        setDragDropMode(QAbstractItemView::DragDrop);
        setDefaultDropAction(Qt::MoveAction);
    }

    void addFolder(const QString& path, int visibility = allSurfaces, bool allowUnavailable = false) {
        const QFileInfo folder(path);
        if (path.isEmpty() || (!allowUnavailable && !folder.isDir())) return;
        const auto absolute = folder.absoluteFilePath();
        if (!findItems(absolute, Qt::MatchExactly, 0).isEmpty()) return;
        auto* item = new QTreeWidgetItem(this, QStringList{absolute});
        item->setFlags((item->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsDropEnabled);
        for (int column = 1; column < columnCount(); ++column) {
            item->setCheckState(column, visibility & (1 << (column - 1)) ? Qt::Checked : Qt::Unchecked);
        }
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
        else QTreeWidget::dragEnterEvent(event);
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
        else QTreeWidget::dragMoveEvent(event);
    }

    void dropEvent(QDropEvent* event) override {
        if (!event->mimeData()->hasUrls()) {
            QTreeWidget::dropEvent(event);
            return;
        }
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) addFolder(url.toLocalFile());
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
};

} // namespace

QStringList MainWindow::favoriteFolders(Place surface) const {
    QSettings settings;
    if (!settings.value("welcomeShown", false).toBool()) return {};
    auto paths = settings.value(pathsKey, defaultFolders()).toStringList();
    const auto visibility = settings.value(visibilityKey).toMap();
    const auto mask = 1 << static_cast<int>(surface);
    paths.removeIf([&](const QString& path) {
        return !(visibility.value(path, allSurfaces).toInt() & mask);
    });
    return paths;
}

void MainWindow::updateFavorites() {
    if (!screen_) return;
    QJsonArray folders;
    const QStringList patterns{"*.zip", "*.7z", "*.rar", "*.tar", "*.gz", "*.tgz", "*.bz2", "*.tbz",
                               "*.xz", "*.txz", "*.zst", "*.br", "*.xar", "*.iso", "*.dmg",
                               "*.cbz", "*.cbr", "*.001"};
    for (const auto& path : favoriteFolders()) {
        const QFileInfo folder(path);
        if (!folder.isDir()) continue;
        const auto names = QDir(path).entryList(patterns, QDir::Files, QDir::Name | QDir::IgnoreCase);
        QJsonArray files;
        for (const auto& name : names) {
            if (files.size() >= 60) break;
            files.append(QDir(path).filePath(name));
        }
        folders.append(QJsonObject{{"name", folder.fileName()}, {"path", path}, {"count", names.size()}, {"files", files}});
    }
    screen_->setFavorites(folders);
}

void MainWindow::manageFavorites() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Favorite Folders"));
    dialog.resize(640, 340);
    auto* layout = new QVBoxLayout(&dialog);
    auto* folders = new PlacesTable(&dialog);
    QSettings settings;
    const auto visibility = settings.value(visibilityKey).toMap();
    for (const auto& path : settings.value(pathsKey, defaultFolders()).toStringList()) {
        folders->addFolder(path, visibility.value(path, allSurfaces).toInt(), true);
    }
    layout->addWidget(folders);
    auto* trash = new QCheckBox(tr("Offer the Trash in the Move menu"), &dialog);
    trash->setChecked(preference("prefs-places", trashKey, true).toBool());
    layout->addWidget(trash);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* add = buttons->addButton(tr("Add Folder…"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Remove"), QDialogButtonBox::ActionRole);
    auto* reset = buttons->addButton(tr("Restore Defaults"), QDialogButtonBox::ResetRole);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        const auto folder = QFileDialog::getExistingDirectory(&dialog, tr("Add Favorite Folder"));
        if (!folder.isEmpty()) folders->addFolder(folder);
    });
    connect(remove, &QPushButton::clicked, &dialog, [folders] {
        delete folders->currentItem();
    });
    connect(reset, &QPushButton::clicked, &dialog, [folders, trash] {
        folders->clear();
        for (const auto& path : defaultFolders()) folders->addFolder(path);
        trash->setChecked(true);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    QStringList paths;
    QVariantMap destinations;
    for (int row = 0; row < folders->topLevelItemCount(); ++row) {
        const auto* item = folders->topLevelItem(row);
        const auto path = item->text(0);
        int flags = 0;
        for (int column = 1; column < folders->columnCount(); ++column) {
            if (item->checkState(column) == Qt::Checked) flags |= 1 << (column - 1);
        }
        paths << path;
        destinations.insert(path, flags);
    }
    settings.setValue(pathsKey, paths);
    settings.setValue(visibilityKey, destinations);
    settings.sync();
    settings.setValue(QStringLiteral("preferences/prefs-places/") + trashKey, trash->isChecked());
    updateFavorites();
    notifyFinderSettings();
}

} // namespace bs
