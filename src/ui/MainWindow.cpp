#include "engine/NativeFile.h"
#include "ArchiveScreen.h"
#include "Preferences.h"
#include "MainWindow.h"
#include "HelpLine.h"
#include "OperationsQueue.h"
#include "ExtractDialog.h"
#include "SaveDialog.h"
#include "platform/DesktopServices.h"

#include "core/ArchiveAccess.h"
#include "core/PresetRules.h"

#include <QAction>
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHash>
#include <QHideEvent>
#include <QInputDialog>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSettings>
#include <QSet>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStatusTipEvent>
#include <QTimer>
#include <QSystemTrayIcon>
#include <QTabBar>
#include <QVBoxLayout>
#include <QStandardPaths>
#include <QToolBar>
#include <QTreeWidget>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace bs {
namespace {

constexpr int pathRole = Qt::UserRole;
constexpr int encryptedRole = Qt::UserRole + 2;

QString sizeText(std::uint64_t size) {
    return QLocale().formattedDataSize(static_cast<qint64>(size));
}

Status fromError(const Error& error) {
    return Status::failure(error.code, error.message);
}

// Today and yesterday by name, or an empty string for older dates and when the setting is off.
QString relativeDate(const QDateTime& time, const QLocale& locale) {
    if (!preference("prefs-advanced", "say-today-and-yesterday", true).toBool()) return {};
    const auto days = time.date().daysTo(QDate::currentDate());
    if (days != 0 && days != 1) return {};
    return (days == 0 ? QObject::tr("Today, %1") : QObject::tr("Yesterday, %1")).arg(locale.toString(time.time(), QLocale::ShortFormat));
}

void openResults(const QString& folder, const QStringList& names) {
    constexpr qsizetype limit = 5;
    // Opening dozens of windows helps nobody, so show the folder instead.
    if (names.size() > limit) {
        revealInFileManager(folder);
        return;
    }
    for (const auto& name : names) {
        const auto path = QDir(folder).filePath(name);
        if (QFileInfo::exists(path)) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

void moveSavedInputs(QWidget* parent, const QStringList& inputs, const QString& output, const QString& destination, bool trash) {
    if (destination.isEmpty() && !trash) return;
    const auto resolvedOutput = QFileInfo(output).canonicalFilePath();
    if (resolvedOutput.isEmpty()) return;
    QStringList failed;
    for (const auto& input : inputs) {
        const QFileInfo source(input);
        const auto canonical = source.canonicalFilePath();
        const auto target = QDir(destination).filePath(source.fileName());
        if (trash) {
            // Never discard a folder that holds the new archive.
            QFile original(input);
            if (canonical == resolvedOutput || (source.isDir() && resolvedOutput.startsWith(canonical + '/')) ||
                !original.moveToTrash()) failed << source.fileName();
            continue;
        }
        if (canonical == resolvedOutput || (source.isDir() && resolvedOutput.startsWith(canonical + '/')) ||
            (QFileInfo::exists(target) || QFileInfo(target).isSymLink()) || !QDir().rename(input, target)) {
            failed << source.fileName();
        }
    }
    if (!failed.isEmpty()) {
        QMessageBox::warning(parent, QObject::tr("Move Originals"),
                             QObject::tr("Could not move %1.").arg(failed.join(", ")));
    }
}

QString temporaryTemplate(const QString& name) {
    const auto folder = preference("prefs-advanced", "temporary-folder").toString();
    return QDir(QFileInfo(folder).isDir() ? folder : QDir::tempPath()).filePath(name + "-XXXXXX");
}

} // namespace

MainWindow::MainWindow() : workDirectory_(temporaryTemplate("BitSquash-work")),
                           previews_(temporaryTemplate("BitSquash-preview")) {
    setWindowTitle(tr("BitSquash"));
    resize(1000, 620);
    setAcceptDrops(true);

    helpLine_ = new HelpLine(statusBar(), [this] { return busy_; }, this);
#ifdef Q_OS_MACOS
    menuBar()->setNativeMenuBar(true);
#endif
    recentPaths_ = QSettings().value("recentArchives").toStringList();
    buildMenus();
    for (auto* menu : menuBar()->findChildren<QMenu*>()) helpLine_->watch(menu);

    auto* workspace = new QWidget(this);
    auto* workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(0);
    tabBar_ = new QTabBar(workspace);
    tabBar_->setDocumentMode(true);
    tabBar_->setTabsClosable(true);
    tabBar_->setExpanding(false);
    tabBar_->setStatusTip(helpText("tabs"));
    tabBar_->hide();
    workspaceLayout->addWidget(tabBar_);
    connect(tabBar_, &QTabBar::currentChanged, this, &MainWindow::activateTab);
    connect(tabBar_, &QTabBar::tabCloseRequested, this, &MainWindow::closeTab);
    auto* pages = new QStackedWidget(workspace);
    workspaceLayout->addWidget(pages, 1);
    setCentralWidget(workspace);
    screen_ = new ArchiveScreen(pages);
    pages->addWidget(screen_);
    QJsonArray initialRecents;
    for (const auto& path : recentPaths_) initialRecents.append(path);
    screen_->setArchive({{"recent", initialRecents}});
    updateFavorites();
    connect(screen_, &ArchiveScreen::helpRequested, this, [this](const QString& text) { helpLine_->show(text); });
    connect(screen_, &ArchiveScreen::archiveAction, this,
            [this](const QString& action, const QString& path) {
        if (busy_ && action != "sidebar" && action != "inspector") return;
        if (action == "recent" && recentPaths_.contains(path)) openArchive(path);
        else if (action == "favorite" && favoriteFolders().contains(QFileInfo(path).absolutePath())) openArchive(path);
        else if (action == "select") {
            selectPath(path);
            requestLivePreview(path);
        } else if (action == "select-many") {
            QStringList paths;
            for (const auto& item : QJsonDocument::fromJson(path.toUtf8()).array()) paths << item.toString();
            selectPaths(paths);
            requestLivePreview(paths.size() == 1 ? paths.constFirst() : QString());
        } else if (action == "recent-remove") {
            auto remaining = recentPaths_;
            remaining.removeAll(path);
            setRecent(remaining);
        } else if (action == "columns") {
            QSettings().setValue("hidden-columns", path);
        } else if (action == "search-query") {
            filterEntries(path);
        } else if (action == "thumbnails") {
            requestThumbnails(path);
        } else if (action == "drag-entry") {
            dragEntry(path);
        } else if (action == "package") {
            statusBar()->showMessage(tr("Extract %1 to use it, or turn on “Open packages like folders” in Settings to look inside.")
                                         .arg(QFileInfo(path).fileName()), 6000);
        } else if (action == "activate-entry") {
            activateEntry(path);
        } else {
            if (!path.isEmpty()) selectPath(path);
            runMenuCommand(action);
        }
    });

    connect(screen_, &QWebEngineView::urlChanged, this, &MainWindow::updateActions);

    // Keep the native selection model for archive operations. WebEngine owns the visible view.
    tree_ = new QTreeWidget(workspace);
    tree_->setColumnCount(5);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setUniformRowHeights(true);
    tree_->hide();

    progress_ = new QProgressBar(this);
    progress_->setTextVisible(false);
    progress_->hide();
    statusBar()->addPermanentWidget(progress_);
    cancelJob_ = new QPushButton(tr("Cancel"), this);
    cancelJob_->setObjectName("cancelJob");
    cancelJob_->setStatusTip(helpText("cancel-job"));
    cancelJob_->hide();
    connect(cancelJob_, &QPushButton::clicked, this, &MainWindow::cancelJob);
    statusBar()->addPermanentWidget(cancelJob_);
    updateActions();
    connect(qApp, &QApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive && preference("prefs-passwords", "when-another-app-is-in-front", false).toBool()) {
            vault_.lock();
        }
    });
    updateMenuBarIcon();
    cleanTranscripts();
#ifndef Q_OS_LINUX
    const auto lastCheck = QSettings().value("updates/lastCheck").toDateTime();
    if (preference("prefs-general", "check-automatically", true).toBool() &&
        (!lastCheck.isValid() || lastCheck.secsTo(QDateTime::currentDateTimeUtc()) > 86400)) {
        QTimer::singleShot(1000, this, [this] { checkForUpdates(false); });
    }
#endif
    if (!QSettings().value("welcomeShown", false).toBool()) {
        QTimer::singleShot(0, this, &MainWindow::showWelcome);
    }
}

void MainWindow::addRecent(const QString& path) {
    auto paths = recentPaths_;
    paths.removeAll(path);
    paths.prepend(path);
    setRecent(paths.first(std::min<qsizetype>(paths.size(), 10)));
}

void MainWindow::setRecent(const QStringList& paths) {
    recentPaths_ = paths;
    QSettings().setValue("recentArchives", recentPaths_);
    screen_->setRecent(QJsonArray::fromStringList(recentPaths_));
    updateRecentMenu();
}

void MainWindow::updateRecentMenu() {
    recent_->clear();
    for (const auto& recentPath : std::as_const(recentPaths_)) {
        auto* item = recent_->addAction(QFileInfo(recentPath).fileName());
        item->setToolTip(recentPath);
        item->setStatusTip(helpText("recent:" + recentPath));
        connect(item, &QAction::triggered, this, [this, recentPath] {
            openArchive(recentPath);
        });
    }
    if (!recentPaths_.isEmpty()) {
        recent_->addSeparator();
        // The menu is rebuilt while its own item runs, so wait until it is done.
        auto* clear = recent_->addAction(tr("Clear Recent Archives"));
        connect(clear, &QAction::triggered, this, [this] { runMenuCommand("recent-clear"); }, Qt::QueuedConnection);
        clear->setStatusTip(helpText("recent-clear"));
    }
    recent_->setEnabled(!busy_ && !recentPaths_.isEmpty());
}

void MainWindow::openArchive(const QString& path, const std::string& password) {
    if (busy_) return;
    const auto absolute = QFileInfo(path).absoluteFilePath();
    for (int index = 0; index < tabs_.size(); ++index) {
        const auto& existing = index == activeTab_ ? archivePath_ : tabs_[index].path;
        if (existing == absolute) {
            activateTab(index);
            return;
        }
    }
    loadArchive(absolute, absolute, true, TabChange::Append, -1, password);
}

void MainWindow::stashCurrentTab() {
    if (activeTab_ < 0) return;
    auto& tab = tabs_[activeTab_];
    tab.path = archivePath_;
    tab.versions = std::move(versions_);
    tab.cutPaths = std::move(cutPaths_);
    tab.cutArchive = std::move(cutArchive_);
    tab.version = version_;
    tab.savedVersion = savedVersion_;
    tab.direct = direct_;
    tab.password = archivePassword_;
}

void MainWindow::setActiveTab(int index) {
    const QSignalBlocker blocker(tabBar_);
    activeTab_ = index;
    tabBar_->setCurrentIndex(index);
    tabBar_->setVisible(tabBar_->count() > 0);
}

void MainWindow::activateTab(int index) {
    if (index < 0 || index == activeTab_) return;
    setActiveTab(activeTab_);
    if (busy_ || index >= tabs_.size()) return;
    const auto& target = tabs_[index];
    loadArchive(target.path, target.dataPath(), true, TabChange::Activate, index, target.password);
}

void MainWindow::updateTabLabel() {
    if (activeTab_ < 0) return;
    tabs_[activeTab_].path = archivePath_;
    const auto title = QFileInfo(archivePath_).fileName();
    tabBar_->setTabText(activeTab_, version_ == savedVersion_ ? title : title + QStringLiteral(" •"));
    tabBar_->setTabToolTip(activeTab_, archivePath_);
}

void MainWindow::loadArchive(const QString& absolute, const QString& source, bool newDocument,
                             TabChange change, int tab, const std::string& secret, bool remember) {
    const auto password = !newDocument && secret.empty() ? archivePassword_ : secret;
    auto entries = std::make_shared<std::vector<ArchiveEntry>>();
    auto zip = std::make_shared<bool>();
    auto editable = std::make_shared<bool>();
    auto comment = std::make_shared<QString>();
    auto format = std::make_shared<QString>();
    auto editable7z = std::make_shared<bool>();
    startJob(tr("Opening archive"), [source, entries, zip, editable, comment, format, editable7z, password](ProgressCallback) {
        auto archive = ArchiveAccess::open(source.toStdString(), password);
        if (!archive) return fromError(archive.error());
        auto listing = archive.value().entries();
        if (!listing) return fromError(listing.error());
        *entries = std::move(listing.value());
        *zip = archive.value().hasPackedSizes();
        *editable = archive.value().isEditableZip();
        *editable7z = archive.value().isEditableSevenZip();
        *format = archive.value().formatName();
        const auto current = archive.value().comment();
        if (current) *comment = QString::fromStdString(current.value());
        return Status::ok();
    }, [this, absolute, entries, zip, editable, comment, format, editable7z, newDocument, change, tab, password, remember] {
        if (newDocument) {
            ++documentGeneration_;
            attemptSavedPassword_ = true;
            if (change != TabChange::Keep) stashCurrentTab();
            if (change == TabChange::Activate) {
                auto& prior = tabs_[tab];
                versions_ = std::move(prior.versions);
                cutPaths_ = std::move(prior.cutPaths);
                cutArchive_ = std::move(prior.cutArchive);
                version_ = prior.version;
                savedVersion_ = prior.savedVersion;
                direct_ = prior.direct && (*editable || *editable7z);
                setActiveTab(tab);
            } else {
                for (const auto& path : versions_) QFile::remove(path);
                versions_.clear();
                cutPaths_.clear();
                cutArchive_.clear();
                version_ = savedVersion_ = -1;
                direct_ = (*editable || *editable7z) && preference("prefs-general", "always-use-direct-mode", false).toBool();
                if (change == TabChange::Append || activeTab_ < 0) {
                    const QSignalBlocker blocker(tabBar_);
                    tabs_.append(ArchiveTab{});
                    const auto index = tabBar_->addTab(QFileInfo(absolute).fileName());
                    setActiveTab(index);
                }
            }
        }
        zip_ = *editable;
        editableSevenZip_ = *editable7z;
        archivePassword_ = password;
        if (remember && !password.empty()) QTimer::singleShot(0, this, [this, absolute, password] { rememberPassword(absolute, password); });
        const QSignalBlocker blocker(tree_);
        entryItems_.clear();
        entryItems_.reserve(static_cast<qsizetype>(entries->size()));
        tree_->clear();
        QHash<QString, QTreeWidgetItem*> folders;
        std::uint64_t size = 0;
        std::uint64_t packed = 0;
        qsizetype files = 0;
        encrypted_ = false;
        for (const auto& entry : *entries) {
            const QString fullPath = QString::fromStdString(entry.path);
            const auto parts = fullPath.split('/', Qt::SkipEmptyParts);
            if (parts.isEmpty()) continue;
            QTreeWidgetItem* parent = tree_->invisibleRootItem();
            QString prefix;
            for (qsizetype i = 0; i < parts.size(); ++i) {
                if (!prefix.isEmpty()) prefix += '/';
                prefix += parts.at(i);
                const bool folder = i + 1 < parts.size() || entry.isDirectory;
                if (folder && folders.contains(prefix)) {
                    parent = folders.value(prefix);
                    continue;
                }

                auto* item = new QTreeWidgetItem;
                parent->addChild(item);
                item->setText(0, parts.at(i));
                item->setData(0, pathRole, prefix);
                if (!entryItems_.contains(prefix)) entryItems_.insert(prefix, item);
                item->setText(4, folder ? tr("Folder") : entry.isEncrypted ? tr("Encrypted file") : tr("File"));
                if (folder) {
                    folders.insert(prefix, item);
                    parent = item;
                    continue;
                }

                item->setData(0, encryptedRole, entry.isEncrypted);
                if (entry.isEncrypted) {
                    for (auto* ancestor = item->parent(); ancestor; ancestor = ancestor->parent()) {
                        ancestor->setData(0, encryptedRole, true);
                    }
                }
                size += entry.size;
                packed += entry.compressedSize;
                ++files;
                encrypted_ |= entry.isEncrypted;
            }
        }
        archivePath_ = absolute;
        if (collectTimer_ && collectTimer_->isActive() && collectArchive_ != absolute) toggleCollectMode();
        requestLivePreview({});
        updateTabLabel();
        archiveSearch_.clear();
        setWindowTitle(tr("%1 — BitSquash").arg(QFileInfo(absolute).fileName()));
        // Edits and tab switches load again. They must not bring back an entry that the user removed.
        if (newDocument && change != TabChange::Activate) addRecent(absolute);
        QJsonArray rows;
        QHash<std::int64_t, QString> dates;
        const QLocale locale;
        for (const auto& entry : *entries) {
            QString time;
            if (entry.modified > 0) {
                const auto cached = dates.constFind(entry.modified);
                if (cached != dates.cend()) time = cached.value();
                else {
                    const auto modified = QDateTime::fromSecsSinceEpoch(entry.modified);
                    time = relativeDate(modified, locale);
                    if (time.isEmpty()) time = locale.toString(modified, QLocale::ShortFormat);
                    if (dates.size() < 4096) dates.insert(entry.modified, time);
                }
            }
            const double ratio = entry.size ? 100.0 * entry.compressedSize / entry.size : 0;
            rows.append(QJsonObject{{"p", QString::fromStdString(entry.path)}, {"m", time},
                {"mEpoch", static_cast<double>(entry.modified)}, {"comment", QString::fromStdString(entry.comment)},
                {"s", static_cast<double>(entry.size)},
                {"c", *zip ? QJsonValue(static_cast<double>(entry.compressedSize)) : QJsonValue()},
                {"r", *zip ? QJsonValue(qRound(ratio)) : QJsonValue()},
                {"k", entry.isDirectory ? QStringLiteral("Folder") :
                    entry.isEncrypted ? tr("Encrypted file") : tr("File")}});
        }
        QJsonArray recents;
        for (const auto& path : recentPaths_) recents.append(path);
        QJsonObject details{
            {"Where", QFileInfo(absolute).absolutePath()},
            {"Format", *format},
            {"Items", tr("%1 files, %2 folders").arg(files).arg(folders.size())},
            {"Size", sizeText(size)}, {"Packed", *zip ? sizeText(packed) : QStringLiteral("—")},
            {"Ratio", *zip && size ? QString::number(qRound(100.0 * packed / size)) + '%' : QStringLiteral("—")},
            {"Encrypted", encrypted_ ? tr("Yes") : tr("No")}, {"Created", QStringLiteral("—")},
            {"Comment", *comment}
        };
        if (newDocument && change != TabChange::Activate && password.empty() &&
            preference("prefs-advanced", "index-archives-in-spotlight", true).toBool()) {
            QStringList keywords;
            for (const auto& entry : *entries) {
                if (entry.isEncrypted) continue;
                keywords << QString::fromStdString(entry.path).left(400);
                if (keywords.size() >= 500) break;
            }
            indexArchiveForSearch(absolute, keywords, *comment);
        }
        archiveEntries_ = std::move(*entries);
        screen_->setArchive({{"title", QFileInfo(absolute).fileName()}, {"entries", rows},
                             {"details", details}, {"recent", recents}, {"editable", zip_ || editableSevenZip_}, {"direct", direct_}, {"modified", version_ != savedVersion_}});
        updateActions();
    }, {}, [this, absolute, source, newDocument, change, tab, password](const Error& error) {
        if (error.code != archivePasswordRequired) return false;
        if (!password.empty()) QMessageBox::warning(this, tr("Open Archive"), QString::fromStdString(error.message));
        if (password.empty() && vault_.unlocked() && preference("prefs-passwords", "use", 0).toInt() == 0) {
            const auto saved = vault_.password(absolute);
            if (!saved.isEmpty()) {
                loadArchive(absolute, source, newDocument, change, tab, saved.toStdString());
                return true;
            }
        }
        std::string entered;
        bool keep = false;
        if (askPassword(entered, &keep, false)) loadArchive(absolute, source, newDocument, change, tab, entered, keep);
        return true;
    });
}

void MainWindow::filterEntries(const QString& query) {
    archiveSearch_ = query;
    if (query.isEmpty()) return;
    const auto selected = tree_->selectedItems();
    if (selected.isEmpty()) return;
    const auto matches = [&](const QString& path) {
        return !query.contains('/') && path.contains(query, Qt::CaseInsensitive);
    };
    QSet<QString> matchingFolders;
    if (std::ranges::any_of(selected, [&](const auto* item) {
        return item->text(4) == tr("Folder") && !matches(item->data(0, pathRole).toString());
    })) {
        for (const auto& entry : archiveEntries_) {
            const auto path = QString::fromStdString(entry.path);
            if (!matches(path)) continue;
            auto slash = path.lastIndexOf('/');
            while (slash > 0) {
                const auto parent = path.left(slash);
                if (matchingFolders.contains(parent)) break;
                matchingFolders.insert(parent);
                slash = path.lastIndexOf('/', slash - 1);
            }
        }
    }
    for (auto* item : selected) {
        const auto path = item->data(0, pathRole).toString();
        if (!matches(path) && !matchingFolders.contains(path)) item->setSelected(false);
    }
}

void MainWindow::updateActions() {
    const bool ready = !busy_ && !archivePath_.isEmpty();
    recent_->setEnabled(!busy_ && !recentPaths_.isEmpty());
    tree_->setEnabled(!busy_);
    tabBar_->setEnabled(!busy_);
    static const QSet<QString> needsArchive{
        "save", "save-as", "share", "move-desktop", "move-folder", "trash", "rename-archive", "close-archive",
        "cut", "copy", "select-all", "rename-entry", "delete", "search", "add-folder", "new-folder",
        "extract", "extract-next", "extract-desktop", "extract-downloads", "extract-preset", "test",
        "preview-item", "open-item", "slideshow", "change-password", "archive-comment", "hashes", "entry-checksum",
        "delete-system-clutter", "delete-empty", "delete-filter", "direct"};
    const auto view = screen_->url().fragment();
    for (auto it = commands_.cbegin(); it != commands_.cend(); ++it) {
        const auto& command = it.key();
        auto* action = it.value();
        if (needsArchive.contains(command)) action->setEnabled(ready);
        else if (command == "new" || command == "open") action->setEnabled(!busy_);
        else if (command == "undo") action->setEnabled(ready && !direct_ && version_ > 0);
        else if (command == "redo") action->setEnabled(ready && !direct_ && version_ + 1 < versions_.size());
        if (!action->isCheckable()) continue;
        if (command == "direct") action->setChecked(direct_);
        else if (command == "collect-mode") action->setChecked(collectTimer_ && collectTimer_->isActive());
        else if (command == "queue") action->setChecked(queue_ && queue_->isVisible());
        else if (command == "show-window") action->setChecked(isVisible() && !isMinimized());
        else if (command.startsWith("show:")) action->setChecked(command.mid(5) == (view.isEmpty() ? QStringLiteral("main-window") : view));
        else action->setChecked(viewChoice(command));
    }
    const bool mainShown = isVisible() && !isMinimized();
    const bool queueShown = queue_ && queue_->isVisible();
    if (trayMainWindow_) trayMainWindow_->setChecked(mainShown);
    if (trayWorkQueue_) trayWorkQueue_->setChecked(queueShown);
}

std::function<bool()> MainWindow::cancellableJob() {
    nextCancel_ = std::make_shared<std::atomic_bool>(false);
    return [flag = nextCancel_] { return flag->load(); };
}

void MainWindow::cancelJob() {
    if (!activeCancel_) return;
    activeCancel_->store(true);
    cancelJob_->setEnabled(false);
    statusBar()->showMessage(tr("Cancelling…"));
}

void MainWindow::startJob(const QString& label, ArchiveOperation operation,
                          std::function<void()> onSuccess, const QString& extractionDestination,
                          std::function<bool(const Error&)> onFailure) {
    busy_ = true;
    activeCancel_ = std::exchange(nextCancel_, {});
    cancelJob_->setVisible(activeCancel_ != nullptr);
    cancelJob_->setEnabled(true);
    updateActions();
    const auto logDetail = preference("prefs-advanced", "log-detail", 0).toInt();
    if (logDetail == 0 || logDetail == 4) appendTranscript(label);
    statusBar()->showMessage(label);
    progress_->setRange(0, 0);
    progress_->show();

    auto* watcher = new QFutureWatcher<Status>(this);
    connect(watcher, &QFutureWatcher<Status>::progressValueChanged, this, [this, watcher](int value) {
        if (value <= 0) return;
        progress_->setRange(0, watcher->progressMaximum());
        progress_->setValue(value);
    });
    connect(watcher, &QFutureWatcher<Status>::finished, this,
            [this, watcher, label, logDetail, onSuccess = std::move(onSuccess), onFailure = std::move(onFailure)] {
        const auto result = watcher->result();
        watcher->deleteLater();
        busy_ = false;
        const bool cancelled = !result && activeCancel_ && activeCancel_->load();
        activeCancel_.reset();
        cancelJob_->hide();
        progress_->hide();
        statusBar()->clearMessage();
        updateActions();
        if (cancelled) {
            if (logDetail != 1) appendTranscript(tr("%1 — Cancelled").arg(label));
            statusBar()->showMessage(tr("%1 — Cancelled").arg(label), 5000);
            return;
        }
        if (logDetail != 1 && (!result || logDetail == 0 || logDetail == 4)) {
            appendTranscript(result ? tr("%1 — Completed").arg(label) :
                                      tr("%1 — %2").arg(label, QString::fromStdString(result.error.message)));
        }
        if (result) {
            onSuccess();
            if (!result.warning.empty()) {
                const auto warning = QString::fromStdString(result.warning);
                if (logDetail != 1) appendTranscript(warning);
                QMessageBox::warning(this, label, warning);
            }
        }
        else if (!onFailure || !onFailure(result.error)) {
            attemptSavedPassword_ = false;
            QMessageBox::warning(this, label, QString::fromStdString(result.error.message));
        }
    });
    const auto future = runArchiveJob(std::move(operation));
    watcher->setFuture(future);
    if (!extractionDestination.isEmpty()) {
        operationsQueue()->observeExtraction(archivePath_, extractionDestination, future, activeCancel_);
        if (preference("prefs-advanced", "open-the-queue-when-a-job-starts", false).toBool()) showQueue();
    }
}

void MainWindow::createArchive(QStringList inputs, bool zipPreset, bool encrypted, const QString& presetId) {
    const auto request = chooseSave(this, inputs.isEmpty() ? collectedPaths_ : inputs, zipPreset, encrypted, presetId);
    if (!request) return;
    inputs = request->inputs;
    const auto destination = request->path;
    std::vector<std::filesystem::path> sources;
    for (const auto& input : std::as_const(inputs)) sources.push_back(std::filesystem::u8path(QDir::cleanPath(input).toStdString()));
    if (request->onePerItem) {
        QStringList targets;
        QSet<QString> seen;
        for (const auto& source : sources) {
            const auto name = QString::fromStdString(native::pathUtf8(source.filename())) + '.' + request->suffix;
            const auto target = QDir(destination).filePath(name);
            if (seen.contains(target) || QFileInfo::exists(target) || QFileInfo::exists(target + ".001")) {
                QMessageBox::warning(this, tr("Create Archives"), tr("An output already exists at %1.").arg(target));
                return;
            }
            seen.insert(target);
            targets << target;
        }
        startJob(tr("Creating archives"), [sources, targets, request = *request, cancel = cancellableJob()](ProgressCallback progress) {
            auto settings = request.options;
            settings.shouldCancel = cancel;
            settings.requireNew = true;
            for (qsizetype index = 0; index < targets.size(); ++index) {
                const auto result = bs::createArchive(std::filesystem::u8path(targets[index].toStdString()), {sources[index]}, request.format,
                                                      settings, {}, request.layout);
                if (!result) return result;
                progress(index + 1, targets.size());
            }
            return Status::ok();
        }, [this, targets, inputs, request = *request] {
            for (const auto& input : inputs) collectedPaths_.removeAll(input);
            for (auto target : targets) {
                if (request.options.splitBytes) target += ".001";
                if (request.rememberPassword) rememberPassword(target, request.options.password);
            }
            const auto output = QFileInfo(targets.constFirst()).absolutePath();
            request.completion.run(this, output);
            moveSavedInputs(this, inputs, output, request.moveOriginalsTo, request.trashOriginals);
            revealInFileManager(request.options.splitBytes ? targets.constFirst() + ".001" : targets.constFirst());
            if (request.closeWhenDone) close();
        });
        return;
    }
    startJob(tr("Creating archive"), [sources, request = *request, cancel = cancellableJob()](ProgressCallback progress) mutable {
        request.options.shouldCancel = cancel;
        return bs::createArchive(std::filesystem::u8path(request.path.toStdString()), sources, request.format,
                                 request.options, std::move(progress), request.layout);
    }, [this, destination, saved = inputs, format = request->format, split = request->options.splitBytes > 0,
        completion = request->completion, moveTo = request->moveOriginalsTo, trash = request->trashOriginals, closeWhenDone = request->closeWhenDone,
        createdPassword = request->options.password, secret = request->rememberPassword ? request->options.password : std::string{}] {
        for (const auto& file : saved) collectedPaths_.removeAll(file);
        rememberPassword(split ? destination + ".001" : destination, secret);
        completion.run(this, split ? destination + ".001" : destination);
        moveSavedInputs(this, saved, split ? destination + ".001" : destination, moveTo, trash);
        if (closeWhenDone) {
            revealInFileManager(split ? destination + ".001" : destination);
            close();
        } else {
            const auto first = split ? destination + ".001" : destination;
            openArchive(first, format == ArchiveFormat::SevenZip ? createdPassword : std::string{});
        }
    });
}

void MainWindow::extractArchive(const QString& presetId) {
    QStringList selected;
    for (const auto* item : tree_->selectedItems()) selected << item->data(0, pathRole).toString();
    auto request = chooseExtraction(this, archivePath_, archiveEntries_, selected, presetId);
    bool remember = false;
    if (!request || (request->passwordRequired && !askPassword(request->options.password, &remember))) return;
    if (request->archiveDisposition && version_ != savedVersion_) {
        QMessageBox::information(this, tr("Extract Archive"), tr("Save the open archive before moving or trashing it."));
        return;
    }
    extractTo(request->destination, std::move(request->options), request->showFiles, remember, request->completion,
              request->archiveDisposition, request->archiveFolder, request->closeWhenDone, request->openFiles);
}

void MainWindow::extractTo(const QString& destination, ExtractOptions settings, bool showFiles, bool remember,
                           CompletionAction completion, int archiveDisposition, const QString& archiveFolder, bool closeWhenDone, bool openFiles) {
    const auto results = openFiles ? extractionRoots(archiveEntries_, settings, 6) : QStringList();
    auto incomplete = std::make_shared<bool>(false);
    settings.shouldCancel = cancellableJob();
    startJob(tr("Extracting archive"),
             [source = dataPath(), destination, settings, incomplete](ProgressCallback progress) mutable {
        auto archive = ArchiveAccess::open(source.toStdString(), settings.password);
        if (!archive) return fromError(archive.error());
        settings.progress = std::move(progress);
        const auto status = archive.value().extract(destination.toStdString(), settings);
        *incomplete = !status.warning.empty();
        return status;
    }, [this, destination, showFiles, results, completion, incomplete, disposition = archiveDisposition, archiveFolder, closeWhenDone, secret = remember ? settings.password : std::string{}] {
        rememberPassword(archivePath_, secret);
        if (showFiles && completion.type != CompletionAction::Reveal) revealInFileManager(destination);
        openResults(destination, results);
        completion.run(this, destination);
        statusBar()->showMessage(tr("Extracted to %1").arg(QDir::toNativeSeparators(destination)));
        // Keep the archive when some links were left out of the extracted copy.
        const int archiveDisposition = *incomplete ? 0 : disposition;
        if (archiveDisposition) {
            const auto original = archivePath_;
            QFile archive(original);
            if (archiveDisposition == 1) {
                if (archive.moveToTrash()) {
                    removeArchiveFromSearch(original);
                    closeArchive();
                } else QMessageBox::warning(this, tr("Move Archive to Trash"), archive.errorString());
            } else {
                const auto target = QDir(archiveFolder).filePath(QFileInfo(original).fileName());
                if (target == original) return;
                if (archive.rename(target)) {
                    removeArchiveFromSearch(original);
                    if (closeWhenDone) closeArchive();
                    else loadArchive(target, target, true);
                } else QMessageBox::warning(this, tr("Move Archive"), archive.errorString());
            }
        } else if (closeWhenDone) {
            closeArchive();
        }
    }, destination);
}

void MainWindow::testArchive() {
    std::string password;
    bool remember = false;
    if (encrypted_ && !askPassword(password, &remember)) return;
    startJob(tr("Testing archive"), [source = dataPath(), password, cancel = cancellableJob()](ProgressCallback progress) {
        auto archive = ArchiveAccess::open(source.toStdString(), password);
        if (!archive) return fromError(archive.error());
        return archive.value().test(password, std::move(progress), cancel);
    }, [this, secret = remember ? password : std::string{}] {
        rememberPassword(archivePath_, secret);
        QMessageBox::information(this, tr("Test Archive"), tr("The archive passed its integrity check."));
    });
}

bool MainWindow::event(QEvent* event) {
    if (event->type() == QEvent::StatusTip && helpLine_) {
        helpLine_->show(static_cast<QStatusTipEvent*>(event)->tip());
        return true;
    }
    return QMainWindow::event(event);
}

void MainWindow::showEvent(QShowEvent* event) {
    setDockIconVisible(true);
    QMainWindow::showEvent(event);
    updateActions();
}

void MainWindow::hideEvent(QHideEvent* event) {
    QMainWindow::hideEvent(event);
    updateActions();
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) updateActions();
}

void MainWindow::quitApplication() {
    if (!close()) return;
    if (tray_) tray_->hide();
    QApplication::quit();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (queue_ && queue_->hasWork()) {
        showQueue();
        statusBar()->showMessage(tr("Finish or cancel queued jobs before closing."), 5000);
        event->ignore();
        return;
    }
    if (busy_ || !confirmCloseArchive()) {
        event->ignore();
        return;
    }
    if (std::ranges::any_of(tabs_, [this](const ArchiveTab& tab) {
            return &tab != (activeTab_ >= 0 ? &tabs_.at(activeTab_) : nullptr) && tab.modified();
        }) && QMessageBox::question(this, tr("Unsaved Archive Tabs"),
             tr("Discard unsaved changes in the other archive tabs?")) != QMessageBox::Yes) event->ignore();
    else {
        QMainWindow::closeEvent(event);
        if (event->isAccepted()) {
            QTimer::singleShot(0, this, [this] {
                if (!isVisible() && tray_ && tray_->isVisible() && !QApplication::quitOnLastWindowClosed()) {
                    setDockIconVisible(false);
                }
            });
        }
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (busy_ || !event->mimeData()->hasUrls()) return;
    const auto urls = event->mimeData()->urls();
    if (std::all_of(urls.cbegin(), urls.cend(), [](const QUrl& url) { return url.isLocalFile(); })) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (busy_) return;
    QStringList inputs;
    for (const auto& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) return;
        inputs << url.toLocalFile();
    }
    if (inputs.isEmpty()) return;
    event->acceptProposedAction();
    const QFileInfo first(inputs.constFirst());
    const QStringList archiveSuffixes = {"zip", "7z", "tar", "gz", "tgz", "bz2", "tbz", "tbz2",
        "xz", "txz", "z", "tz", "zst", "tzst", "br", "tbr", "cpio", "cpgz", "xar", "iso", "dmg", "cab", "lha", "001",
        "lzh", "deb", "epub", "jar", "war", "ear", "cbz", "rar", "cbr"};
    if (inputs.size() == 1 && first.isFile() && archiveSuffixes.contains(first.suffix().toLower()) &&
        opensAsArchive(inputs.constFirst())) {
        openArchive(first.absoluteFilePath());
    } else if (!archivePath_.isEmpty() && (zip_ || editableSevenZip_)) {
        addFiles(inputs);
    } else {
        createArchive(inputs);
    }
}

} // namespace bs
