#include "MainWindow.h"
#include "core/AppLink.h"
#include "core/EditableArchive.h"
#include "core/PresetRules.h"

#include "ArchiveScreen.h"
#include "ArchiveFilters.h"
#include "CompletionAction.h"
#include "HelpLine.h"
#include "HelpWindow.h"
#include "ChecksumsDialog.h"
#include "OperationsQueue.h"
#include "Slideshow.h"
#include "Preferences.h"
#include "core/ArchiveAccess.h"
#include "engine/SourceFilter.h"
#include "platform/DesktopServices.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QActionGroup>
#include <QImageReader>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QMimeData>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <algorithm>
#include <set>
#include <QDesktopServices>
#include <QDialog>
#include <QDrag>
#include <QGuiApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QTimer>
#include <QInputDialog>
#include <QJsonArray>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QSettings>
#include <QTabBar>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QTreeWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

namespace bs {
namespace {

constexpr int pathRole = Qt::UserRole;
constexpr int encryptedRole = Qt::UserRole + 2;

Status copyDocument(const QString& source, const QString& destination) {
    QFile input(source);
    QSaveFile output(destination);
    if (!input.open(QIODevice::ReadOnly)) return Status::failure(1, input.errorString().toStdString());
    if (!output.open(QIODevice::WriteOnly)) return Status::failure(1, output.errorString().toStdString());
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    for (;;) {
        const auto count = input.read(buffer.data(), buffer.size());
        if (count < 0) return Status::failure(1, input.errorString().toStdString());
        if (!count) break;
        if (output.write(buffer.constData(), count) != count)
            return Status::failure(1, output.errorString().toStdString());
    }
    if (!output.commit()) return Status::failure(1, output.errorString().toStdString());
    // Working copies and saved archives keep the mark of the archive they came from.
    return writeQuarantine(std::filesystem::u8path(destination.toStdString()),
                           readQuarantine(std::filesystem::u8path(source.toStdString())));
}

bool validName(const QString& name) {
    return !name.isEmpty() && name != "." && name != ".." &&
           !name.contains('/') && !name.contains('\\') && !name.contains(':');
}

QString parentPath(const QString& path) {
    const auto slash = path.lastIndexOf('/');
    return slash < 0 ? QString() : path.left(slash + 1);
}

bool inside(const std::string& path, const std::string& folder) {
    return path == folder || path.starts_with(folder + "/");
}

} // namespace

void MainWindow::buildMenus() {
    const auto add = [this](QMenu* menu, const QString& title, const QString& command, const QKeySequence& shortcut = {}) {
        auto* action = menu->addAction(title, this, [this, command] {
            runMenuCommand(command);
            updateActions();
        });
        action->setShortcut(shortcut);
        action->setStatusTip(helpText(command));
        commands_.insert(command, action);
        return action;
    };
    const auto addChoice = [add](QMenu* menu, const QString& title, const QString& command, const QKeySequence& shortcut = {}) {
        auto* action = add(menu, title, command, shortcut);
        action->setCheckable(true);
        return action;
    };
    const auto addMenu = [](QMenu* parent, const QString& title, const QString& key) {
        auto* menu = parent->addMenu(title);
        menu->menuAction()->setStatusTip(helpText(key));
        return menu;
    };

    auto* file = menuBar()->addMenu(tr("&File"));
    add(file, tr("&New Archive…"), "new", QKeySequence::New);
    add(file, tr("&Open Archive…"), "open", QKeySequence::Open);
    recent_ = addMenu(file, tr("Open Recent"), "open-recent");
    updateRecentMenu();
    auto* newPreset = addMenu(file, tr("New from Preset"), "save-with-preset");
    connect(newPreset, &QMenu::aboutToShow, this, [this, newPreset, add] {
        newPreset->clear();
        for (const auto& preset : presets("save")) {
            newPreset->addAction(preset.name, this, [this, id = preset.id] {
                if (!busy_) createArchive({}, true, false, id);
            })->setStatusTip(helpText("save-preset:" + preset.name));
        }
        newPreset->addSeparator();
        add(newPreset, tr("Edit Presets…"), "save-presets");
    });
    file->addSeparator();
    add(file, tr("&Save"), "save", QKeySequence::Save);
    add(file, tr("Save &As…"), "save-as", QKeySequence::SaveAs);
    file->addSeparator();
    add(file, tr("Share…"), "share");
    auto* move = addMenu(file, tr("Move Archive"), "move");
    add(move, tr("Desktop"), "move-desktop");
    add(move, tr("Choose Folder…"), "move-folder");
    auto* favoriteMove = addMenu(move, tr("Favorite Folders"), "move-favorites");
    auto* trash = add(move, tr("Trash…"), "trash");
    connect(move, &QMenu::aboutToShow, this, [this, favoriteMove, trash] {
        favoriteMove->clear();
        for (const auto& folder : favoriteFolders(Place::MoveMenu)) {
            if (!QFileInfo(folder).isDir()) continue;
            auto* item = favoriteMove->addAction(QFileInfo(folder).fileName(), this, [this, folder] {
                runMenuCommand("move-folder", folder);
            });
            item->setToolTip(folder);
            item->setStatusTip(helpText("move-to-folder:" + folder));
        }
        favoriteMove->setEnabled(!favoriteMove->isEmpty());
        trash->setVisible(preference("prefs-places", "offer-the-trash-in-the-move-menu", true).toBool());
    });
    add(file, tr("Rename Archive…"), "rename-archive");
    file->addSeparator();
    add(file, tr("Close Archive"), "close-archive", QKeySequence("Ctrl+Alt+W"));
    add(file, tr("Close Window"), "close-window", QKeySequence::Close);
    file->addSeparator();
#ifdef Q_OS_MACOS
    add(file, tr("Quit BitSquash"), "quit", QKeySequence::Quit)->setMenuRole(QAction::QuitRole);
#else
    add(file, tr("E&xit"), "quit", QKeySequence("Ctrl+Q"));
#endif

    auto* edit = menuBar()->addMenu(tr("&Edit"));
    add(edit, tr("&Undo"), "undo", QKeySequence::Undo);
#ifdef Q_OS_MACOS
    // Unlike the offscreen test theme, macOS uses Cmd+Shift+Z rather than Cmd+Y for Redo.
    add(edit, tr("&Redo"), "redo", QKeySequence("Ctrl+Shift+Z"));
#else
    add(edit, tr("&Redo"), "redo", QKeySequence::Redo);
#endif
    edit->addSeparator();
    add(edit, tr("Cu&t"), "cut", QKeySequence::Cut);
    add(edit, tr("&Copy Paths"), "copy", QKeySequence::Copy);
    add(edit, tr("&Paste"), "paste", QKeySequence::Paste);
    edit->addSeparator();
#ifdef Q_OS_MACOS
    add(edit, tr("Rename…"), "rename-entry");
#else
    add(edit, tr("Rena&me…"), "rename-entry", QKeySequence("F2"));
#endif
    add(edit, tr("&Delete…"), "delete", QKeySequence::Delete);
    edit->addSeparator();
    add(edit, tr("Select &All"), "select-all", QKeySequence::SelectAll);
    add(edit, tr("&Find…"), "search", QKeySequence::Find);
    edit->addSeparator();
    // macOS moves this item to the application menu.
    add(edit, tr("&Settings…"), "settings", QKeySequence("Ctrl+,"))->setMenuRole(QAction::PreferencesRole);

    auto* view = menuBar()->addMenu(tr("&View"));
    auto* listStyles = new QActionGroup(this);
    int viewShortcut = 1;
    for (const auto& [id, title, key] : {std::tuple{"flat-list", QT_TR_NOOP("Flat List"), "view:flat"},
                                         {"main-window", QT_TR_NOOP("Outline"), "view:outline"},
                                         {"column-view", QT_TR_NOOP("Columns"), "view:columns"},
                                         {"icon-view", QT_TR_NOOP("Icons"), "view:icons"}}) {
        auto* action = addChoice(view, tr(title), QStringLiteral("show:") + QLatin1String(id),
                                 QKeySequence(QStringLiteral("Ctrl+%1").arg(viewShortcut++)));
        action->setStatusTip(helpText(key));
        listStyles->addAction(action);
    }
    view->addSeparator();
    addChoice(view, tr("Sidebar"), "sidebar", QKeySequence("Ctrl+B"));
    addChoice(view, tr("Info and Preview"), "inspector", QKeySequence("Ctrl+Alt+P"));
    addChoice(view, tr("Path Bar"), "path-bar");
    addChoice(view, tr("Hidden Files"), "hidden", QKeySequence("Ctrl+Alt+H"));
    addChoice(view, tr("Folders in Flat List"), "flat-folders");
    view->addSeparator();
    add(view, tr("Zoom In"), "zoom-in", QKeySequence::ZoomIn);
    add(view, tr("Zoom Out"), "zoom-out", QKeySequence::ZoomOut);

    auto* archive = menuBar()->addMenu(tr("&Archive"));
    add(archive, tr("&Add Files…"), "add-files", QKeySequence("Ctrl+D"));
    add(archive, tr("Add Folder…"), "add-folder");
    add(archive, tr("Add from Clipboard"), "collect", QKeySequence("Ctrl+Alt+C"));
    addChoice(archive, tr("Add Files as I Copy Them"), "collect-mode");
    add(archive, tr("New Folder…"), "new-folder", QKeySequence("Ctrl+Shift+N"));
    archive->addSeparator();
    add(archive, tr("&Extract…"), "extract", QKeySequence("Ctrl+E"));
    auto* extract = addMenu(archive, tr("Extract To"), "extract-to");
    add(extract, tr("Next to Archive"), "extract-next");
    add(extract, tr("Desktop"), "extract-desktop");
    add(extract, tr("Downloads"), "extract-downloads");
    auto* favoriteExtract = addMenu(extract, tr("Favorite Folders"), "extract-favorites");
    auto* namedExtract = addMenu(archive, tr("Extract with Preset"), "named-extract-presets");
    connect(extract, &QMenu::aboutToShow, this, [this, favoriteExtract] {
        favoriteExtract->clear();
        for (const auto& folder : favoriteFolders(Place::ExtractMenu)) {
            favoriteExtract->addAction(QFileInfo(folder).fileName(), this, [this, folder] {
                if (!busy_ && !archivePath_.isEmpty()) extractPreset(folder);
            })->setStatusTip(helpText("extract-folder:" + folder));
        }
        favoriteExtract->setEnabled(!favoriteExtract->isEmpty());
    });
    connect(namedExtract, &QMenu::aboutToShow, this, [this, namedExtract, add] {
        namedExtract->clear();
        for (const auto& preset : presets("extract")) {
            auto* item = namedExtract->addAction(preset.name, this, [this, id = preset.id] {
                if (!busy_ && !archivePath_.isEmpty()) extractArchive(id);
            });
            item->setStatusTip(helpText("extract-preset:" + preset.name));
            item->setEnabled(!archivePath_.isEmpty());
        }
        namedExtract->addSeparator();
        add(namedExtract, tr("Edit Presets…"), "extract-presets");
    });
    add(archive, tr("&Test Archive…"), "test");
    archive->addSeparator();
#ifdef Q_OS_MACOS
    add(archive, tr("Preview Item"), "preview-item", QKeySequence("Ctrl+Y"));
#else
    add(archive, tr("Preview Item"), "preview-item", QKeySequence("Ctrl+Shift+P")); // Ctrl+Y is Redo
#endif
    add(archive, tr("Open Item in Default App"), "open-item", QKeySequence("Ctrl+Return"));
    add(archive, tr("Slideshow"), "slideshow", QKeySequence("Ctrl+Alt+F"));
    archive->addSeparator();
    add(archive, tr("Change Password…"), "change-password");
    add(archive, tr("Comment…"), "archive-comment");
    auto* checksums = addMenu(archive, tr("Checksums"), "checksum-menu");
    add(checksums, tr("Entire Archive…"), "hashes");
    add(checksums, tr("Selected File…"), "entry-checksum");
    auto* cleanUp = addMenu(archive, tr("Clean Up"), "clean-up");
    add(cleanUp, tr("Delete System Clutter Files…"), "delete-system-clutter");
    add(cleanUp, tr("Delete Empty Folders…"), "delete-empty");
    add(cleanUp, tr("Delete with Filter…"), "delete-filter");
    archive->addSeparator();
    addChoice(archive, tr("Save Changes Automatically"), "direct");

    auto* tools = menuBar()->addMenu(tr("&Tools"));
    addChoice(tools, tr("Show &Work Queue"), "queue", QKeySequence("Ctrl+U"));
    add(tools, tr("Batch Extract…"), "batch-extract", QKeySequence("Ctrl+Alt+O"));
    add(tools, tr("Batch Compress…"), "batch-compress", QKeySequence("Ctrl+Shift+O"));
    add(tools, tr("File Checksums…"), "checksums");
    tools->addSeparator();
    add(tools, tr("Password &Vault…"), "vault");
    add(tools, tr("Archive Filters…"), "filters");
    add(tools, tr("Favorite Folders…"), "favorites");
    tools->addSeparator();
    add(tools, tr("Transcript"), "transcript", QKeySequence("Ctrl+Alt+T"));

#ifdef Q_OS_MACOS
    auto* panes = menuBar()->addMenu(tr("&Window"));
    add(panes, tr("Minimize"), "minimize", QKeySequence("Ctrl+M"));
    panes->addSeparator();
#else
    auto* panes = view;
    panes->addSeparator();
#endif
    addChoice(panes, tr("Show Main Window"), "show-window");
    panes->addSeparator();
    add(panes, tr("Next Pane"), "next-pane", QKeySequence("Ctrl+Tab"));
    add(panes, tr("Previous Pane"), "previous-pane", QKeySequence("Ctrl+Shift+Tab"));

    auto* help = menuBar()->addMenu(tr("&Help"));
    add(help, tr("BitSquash &Help"), "help", QKeySequence::HelpContents);
    add(help, tr("Welcome…"), "welcome");
    help->addSeparator();
#ifndef Q_OS_LINUX
    add(help, tr("Check for &Updates…"), "check-updates");
#endif
    add(help, tr("&About BitSquash"), "about")->setMenuRole(QAction::AboutRole);
}

QString MainWindow::dataPath() const {
    return version_ >= 0 ? versions_.at(version_) : archivePath_;
}

void MainWindow::selectPath(const QString& path) {
    selectPaths({path});
}

void MainWindow::selectPaths(const QStringList& paths) {
    tree_->clearSelection();
    for (const auto& path : paths) {
        if (auto* item = entryItems_.value(path)) item->setSelected(true);
    }
}

void MainWindow::editArchive(const QString& label, std::function<Status(EditableArchive&)> edit, bool saveImmediately) {
    if ((!zip_ && !editableSevenZip_) || !workDirectory_.isValid()) {
        QMessageBox::information(this, label, tr("Open a writable ZIP or non-solid, unencrypted 7z archive."));
        return;
    }
    const auto suffix = editableSevenZip_ ? QStringLiteral(".7z") : QStringLiteral(".zip");
    if (!direct_ && versions_.isEmpty()) {
        const auto initial = workDirectory_.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + suffix);
        const auto copied = copyDocument(archivePath_, initial);
        if (!copied) {
            QMessageBox::warning(this, label, QString::fromStdString(copied.error.message));
            return;
        }
        versions_ << initial;
        version_ = savedVersion_ = 0;
    }
    const auto source = dataPath();
    const auto target = direct_ && !editableSevenZip_ ? archivePath_ :
        workDirectory_.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + suffix);
    startJob(label, [source, target, sevenZip = editableSevenZip_, direct = direct_, original = archivePath_, edit = std::move(edit)](ProgressCallback) {
        const QFileInfo originalBefore(original);
        const auto originalSize = originalBefore.size();
        const auto originalModified = originalBefore.lastModified();
        if (source != target) {
            const auto copied = copyDocument(source, target);
            if (!copied) return copied;
        }
        const auto status = [&] {
            auto result = EditableArchive::open(target, sevenZip);
            if (!result) return Status::failure(result.error().code, result.error().message);
            const auto changed = edit(result.value());
            return changed ? result.value().save() : changed;
        }();
        if (sevenZip && direct) {
            const QFileInfo current(original);
            const bool unchanged = current.exists() && current.size() == originalSize &&
                                   current.lastModified() == originalModified;
            const auto published = !status ? status : unchanged ? copyDocument(target, original)
                : Status::failure(1, "The archive changed on disk during the edit.");
            QFile::remove(target);
            return published;
        }
        if (!status && source != target) QFile::remove(target);
        return status;
    }, [this, target, label, saveImmediately] {
        if (label == tr("Moving archive entries")) cutPaths_.clear();
        if (!direct_) {
            if (savedVersion_ > version_) savedVersion_ = -2;
            while (versions_.size() > version_ + 1) QFile::remove(versions_.takeLast());
            versions_ << target;
            version_ = versions_.size() - 1;
            if (saveImmediately) {
                const auto saved = copyDocument(target, archivePath_);
                if (saved) savedVersion_ = version_;
                else QMessageBox::warning(this, tr("Save Archive"), QString::fromStdString(saved.error.message));
            }
        }
        loadArchive(archivePath_, editableSevenZip_ && direct_ ? archivePath_ : target, false);
    });
}

void MainWindow::saveArchive(bool saveAs) {
    if (archivePath_.isEmpty()) return;
    auto destination = archivePath_;
    if (saveAs) {
        destination = QFileDialog::getSaveFileName(this, tr("Save Archive As"), archivePath_);
        if (destination.isEmpty()) return;
        const auto suffix = QFileInfo(archivePath_).completeSuffix();
        if (!suffix.isEmpty() && !destination.endsWith('.' + suffix, Qt::CaseInsensitive)) {
            QMessageBox::warning(this, tr("Save Archive As"), tr("Use the .%1 suffix for this archive.").arg(suffix));
            return;
        }
    }
    if (dataPath() != destination && (saveAs || version_ != savedVersion_)) {
        const auto result = copyDocument(dataPath(), destination);
        if (!result) {
            QMessageBox::warning(this, tr("Save Archive"), QString::fromStdString(result.error.message));
            return;
        }
    }
    if (saveAs && destination != archivePath_) {
        loadArchive(destination, destination, true);
    } else {
        savedVersion_ = version_;
        screen_->viewCommand("saved");
        updateTabLabel();
        updateActions();
        statusBar()->showMessage(tr("Archive saved"), 3000);
    }
}

bool MainWindow::confirmCloseArchive() {
    if (version_ == savedVersion_) return true;
    const auto result = QMessageBox::question(this, tr("Unsaved Archive Changes"),
        tr("Save changes to %1?").arg(QFileInfo(archivePath_).fileName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (result == QMessageBox::Save) {
        saveArchive();
        return version_ == savedVersion_;
    }
    return result == QMessageBox::Discard;
}

void MainWindow::closeArchive() {
    closeTab(activeTab_);
}

void MainWindow::closeTab(int index) {
    if (busy_ || index < 0 || index >= tabs_.size()) return;
    const bool closingActive = index == activeTab_;
    if (closingActive && !confirmCloseArchive()) return;
    auto& closing = tabs_[index];
    if (!closingActive && closing.modified()) {
        const auto choice = QMessageBox::question(this, tr("Unsaved Archive Changes"),
            tr("Save changes to %1?").arg(QFileInfo(closing.path).fileName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (choice == QMessageBox::Cancel) return;
        if (choice == QMessageBox::Save) {
            const auto result = copyDocument(closing.dataPath(), closing.path);
            if (!result) {
                QMessageBox::warning(this, tr("Save Archive"), QString::fromStdString(result.error.message));
                return;
            }
        }
    }
    for (const auto& path : closing.versions) QFile::remove(path);
    tabs_.removeAt(index);
    {
        const QSignalBlocker blocker(tabBar_);
        tabBar_->removeTab(index);
        setActiveTab(closingActive ? -1 : activeTab_ - (index < activeTab_ ? 1 : 0));
    }
    if (!closingActive) return;
    ++documentGeneration_;
    if (collectTimer_ && collectTimer_->isActive()) toggleCollectMode();
    archivePath_.clear();
    archivePassword_.clear();
    archiveEntries_.clear();
    for (const auto& path : versions_) QFile::remove(path);
    versions_.clear();
    version_ = savedVersion_ = -1;
    zip_ = editableSevenZip_ = direct_ = encrypted_ = false;
    entryItems_.clear();
    archiveSearch_.clear();
    tree_->clear();
    QJsonArray recents;
    for (const auto& path : recentPaths_) recents.append(path);
    screen_->setArchive({{"recent", recents}});
    setWindowTitle(tr("BitSquash"));
    updateActions();
    if (!tabs_.isEmpty()) activateTab(std::min(index, static_cast<int>(tabs_.size()) - 1));
}

void MainWindow::addFiles(QStringList files, bool interactive) {
    if (archivePath_.isEmpty()) {
        createArchive(files);
        return;
    }
    if (!interactive && files.isEmpty()) return;
    QString base;
    const auto selected = tree_->selectedItems();
    if (selected.size() == 1) {
        const auto* item = selected.constFirst();
        const auto path = item->data(0, pathRole).toString();
        base = item->text(4) == tr("Folder") ? path + '/' : parentPath(path);
    }
    if (!zip_ && !editableSevenZip_) {
        QMessageBox::information(this, tr("Add Files"), tr("Open a writable ZIP or non-solid, unencrypted 7z archive."));
        return;
    }

    const QSettings generalSettings;
    const auto clutterKey = QStringLiteral("preferences/prefs-general/system-clutter-files-when-adding");
    const auto policy = (generalSettings.contains(clutterKey) ? generalSettings.value(clutterKey)
        : generalSettings.value(QStringLiteral("preferences/prefs-general/mac-only-files-when-adding"), 0)).toInt();
    AddOptions options;
    options.removeSystemClutter = policy == 2;
    if (interactive) {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Add to Archive"));
        auto* form = new QFormLayout(&dialog);
        form->addRow(new QLabel(tr("Add to %1").arg(base.isEmpty() ? tr("the top level") : base).toHtmlEscaped(), &dialog));
        dialog.resize(520, 380);
        auto* inputs = new QListWidget(&dialog);
        inputs->setAccessibleName(tr("Items to add"));
        inputs->setSelectionMode(QAbstractItemView::ExtendedSelection);
        files.removeDuplicates();
        inputs->addItems(files);
        form->addRow(inputs);
        auto* inputButtons = new QHBoxLayout;
        auto* chooseFiles = new QPushButton(tr("Add Files…"), &dialog);
        auto* chooseFolder = new QPushButton(tr("Add Folder…"), &dialog);
        auto* remove = new QPushButton(tr("Remove"), &dialog);
        inputButtons->addWidget(chooseFiles);
        inputButtons->addWidget(chooseFolder);
        inputButtons->addWidget(remove);
        inputButtons->addStretch();
        form->addRow(inputButtons);
        const auto append = [inputs](const QStringList& paths) {
            for (const auto& path : paths) {
                if (inputs->findItems(path, Qt::MatchExactly).isEmpty()) inputs->addItem(path);
            }
        };
        connect(chooseFiles, &QPushButton::clicked, &dialog, [&dialog, append] {
            append(QFileDialog::getOpenFileNames(&dialog, tr("Add Files")));
        });
        connect(chooseFolder, &QPushButton::clicked, &dialog, [&dialog, append] {
            const auto folder = QFileDialog::getExistingDirectory(&dialog, tr("Add Folder"));
            if (!folder.isEmpty()) append({folder});
        });
        remove->setEnabled(false);
        connect(inputs, &QListWidget::itemSelectionChanged, &dialog, [inputs, remove] {
            remove->setEnabled(!inputs->selectedItems().isEmpty());
        });
        connect(remove, &QPushButton::clicked, &dialog, [inputs] {
            for (const auto* item : inputs->selectedItems()) delete inputs->takeItem(inputs->row(item));
        });
        auto* clutterFiles = new QCheckBox(tr("Leave out system clutter files"), &dialog);
        clutterFiles->setChecked(options.removeSystemClutter);
        auto* remember = new QCheckBox(tr("Remember the choice for system clutter files"), &dialog);
        auto* showHidden = new QCheckBox(tr("Include hidden files"), &dialog);
        form->addRow(clutterFiles);
        form->addRow(remember);
        form->addRow(showHidden);
        auto* filter = new QComboBox(&dialog);
        filter->addItem(tr("No filter"));
        const auto filters = archiveFilters();
        for (const auto& item : filters) filter->addItem(item.name);
        form->addRow(tr("Leave out"), filter);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        addHelpButton(buttons, HelpTopic::ChangeArchive);
        auto* add = buttons->button(QDialogButtonBox::Ok);
        const auto updateAdd = [inputs, add] {
            add->setEnabled(inputs->count() > 0);
            add->setText(tr("Add %n item(s)", nullptr, inputs->count()));
        };
        connect(inputs->model(), &QAbstractItemModel::rowsInserted, &dialog, updateAdd);
        connect(inputs->model(), &QAbstractItemModel::rowsRemoved, &dialog, updateAdd);
        updateAdd();
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        form->addRow(buttons);
        if (dialog.exec() != QDialog::Accepted) return;
        files.clear();
        for (int row = 0; row < inputs->count(); ++row) files << inputs->item(row)->text();
        options.removeSystemClutter = clutterFiles->isChecked();
        options.includeHidden = showHidden->isChecked();
        if (remember->isChecked()) {
            QSettings settings;
            settings.setValue("preferences/prefs-general/system-clutter-files-when-adding", options.removeSystemClutter ? 2 : 1);
            settings.remove("preferences/prefs-general/mac-only-files-when-adding");
        }
        if (filter->currentIndex() > 0) {
            options.includeEntry = [expression = filters[filter->currentIndex() - 1].expression](const ArchiveEntry& entry) {
                return !filterMatches(expression, entry);
            };
        }
    }

    for (auto& file : files) {
        file = QDir::cleanPath(file); // Folders dropped from Finder end with a slash.
        const auto input = QFileInfo(file).canonicalFilePath();
        const auto active = QFileInfo(archivePath_).canonicalFilePath();
        if (!validName(QFileInfo(file).fileName()) || active == input ||
            (QFileInfo(file).isDir() && active.startsWith(input + '/'))) {
            QMessageBox::warning(this, tr("Add Files"), tr("Choose inputs outside the open archive."));
            return;
        }
    }

    struct Addition {
        QString file;
        std::string path;
        bool replace = false;
        bool merge = false;
    };
    std::vector<Addition> additions;
    std::set<std::string> reserved;
    const auto conflict = [&](const std::string& path) {
        return reserved.contains(path) || std::ranges::any_of(archiveEntries_, [&](const ArchiveEntry& item) {
            return inside(item.path, path);
        });
    };
    for (const auto& file : files) {
        const QFileInfo input(file);
        auto path = (base + input.fileName()).toStdString();
        bool replace = false;
        bool merge = false;
        if (conflict(path)) {
            if (!interactive) continue;
            const bool folder = input.isDir();
            const auto same = std::ranges::find(archiveEntries_, path, &ArchiveEntry::path);
            const bool folderInArchive = (same != archiveEntries_.end() && same->isDirectory) ||
                std::ranges::any_of(archiveEntries_, [&](const auto& item) { return item.path.starts_with(path + '/'); });
            auto message = tr("%1 already exists at this location.").arg(input.fileName());
            if (same != archiveEntries_.end() && same->modified > 0) {
                const QLocale locale;
                message += tr("\nIn the archive  %1\nOn disk  %2")
                    .arg(locale.toString(QDateTime::fromSecsSinceEpoch(same->modified), QLocale::ShortFormat),
                         locale.toString(input.lastModified(), QLocale::ShortFormat));
            }
            QMessageBox dialog(QMessageBox::Question, tr("File Conflict"), message, QMessageBox::NoButton, this);
            auto* skip = dialog.addButton(tr("Skip"), QMessageBox::RejectRole);
            auto* both = dialog.addButton(tr("Keep Both"), QMessageBox::ActionRole);
            auto* overwrite = reserved.contains(path) ? nullptr : dialog.addButton(tr("Replace"), QMessageBox::DestructiveRole);
            auto* combine = folder && folderInArchive && !reserved.contains(path)
                ? dialog.addButton(tr("Merge, Keeping Existing Files"), QMessageBox::ActionRole) : nullptr;
            dialog.setDefaultButton(skip);
            dialog.exec();
            if (!dialog.clickedButton() || dialog.clickedButton() == skip) continue;
            if (dialog.clickedButton() == both) {
                const auto suffix = folder || input.suffix().isEmpty() ? QString() : "." + input.suffix();
                const auto name = suffix.isEmpty() ? input.fileName() : input.completeBaseName();
                int sequence = 2;
                do {
                    path = (base + name + QStringLiteral(" (%1)").arg(sequence++) + suffix).toStdString();
                } while (conflict(path));
            } else {
                replace = dialog.clickedButton() == overwrite;
                merge = dialog.clickedButton() == combine;
            }
        }
        reserved.insert(path);
        additions.push_back({file, path, replace, merge});
    }
    if (additions.empty()) return;
    editArchive(tr("Adding files"), [additions, options](EditableArchive& zip) {
        auto entries = zip.entries();
        if (!entries) return Status::failure(entries.error().code, entries.error().message);
        for (const auto& addition : additions) {
            if (!includeSource(options, addition.file.toStdString(), addition.path)) continue;
            if (addition.replace) {
                for (const auto& entry : entries.value()) {
                    if (!inside(entry.path, addition.path)) continue;
                    const auto removed = zip.removeEntry(entry.path);
                    if (!removed) return removed;
                }
            }
            auto settings = options;
            if (addition.merge) {
                settings.includeEntry = [&](const ArchiveEntry& item) {
                    if (options.includeEntry && !options.includeEntry(item)) return false;
                    return !std::ranges::any_of(entries.value(), [&](const ArchiveEntry& existing) {
                        if (existing.path == item.path) return !item.isDirectory || !existing.isDirectory;
                        return inside(existing.path, item.path) && !item.isDirectory;
                    });
                };
            }
            const auto result = zip.addPath(addition.file.toStdString(), addition.path, settings);
            if (!result) return result;
        }
        return Status::ok();
    });
}

void MainWindow::removeEntries(const QString& scope) {
    QStringList selected;
    for (const auto* item : tree_->selectedItems()) selected << item->data(0, pathRole).toString();
    if (scope == "delete" && selected.isEmpty()) return;
    std::optional<SavedFilter> filter;
    if (scope == "delete-filter") {
        filter = chooseDeleteFilter(this, archiveEntries_);
        if (!filter) return;
    }
    if (QMessageBox::question(this, tr("Delete Archive Entries"),
                             tr("Remove the matching entries from this archive?")) != QMessageBox::Yes) return;
    editArchive(tr("Deleting archive entries"), [selected, scope, filter](EditableArchive& zip) {
        auto entries = zip.entries();
        if (!entries) return Status::failure(entries.error().code, entries.error().message);
        const auto& list = entries.value();
        std::vector<std::string> matchingFolders;
        if (filter) {
            for (const auto& entry : list) {
                if (entry.isDirectory && filterMatches(filter->expression, entry)) matchingFolders.push_back(entry.path);
            }
        }
        std::set<std::string> remove;
        for (const auto& entry : list) {
            const bool matches = scope == "delete" ?
                std::any_of(selected.begin(), selected.end(), [&](const QString& path) {
                    return inside(entry.path, path.toStdString());
                }) : filter ? filterMatches(filter->expression, entry) ||
                    std::ranges::any_of(matchingFolders, [&](const auto& path) { return inside(entry.path, path); }) :
                scope == "delete-system-clutter" ? isSystemMetadataPath(entry.path) :
                entry.isDirectory && std::none_of(list.begin(), list.end(), [&](const ArchiveEntry& other) {
                    return other.path != entry.path && inside(other.path, entry.path);
                });
            if (matches) remove.insert(entry.path);
        }
        if (filter && filter->removeEmpty) {
            for (const auto& entry : list) {
                if (!entry.isDirectory) continue;
                const auto prefix = entry.path + '/';
                const bool hadChildren = std::ranges::any_of(list, [&](const auto& other) {
                    return other.path.starts_with(prefix);
                });
                const bool keptFiles = std::ranges::any_of(list, [&](const auto& other) {
                    return !other.isDirectory && other.path.starts_with(prefix) && !remove.contains(other.path);
                });
                if (hadChildren && !keptFiles) remove.insert(entry.path);
            }
        }
        for (const auto& path : remove) {
            const auto result = zip.removeEntry(path);
            if (!result) return result;
        }
        return Status::ok();
    });
}

void MainWindow::renameEntries() {
    const auto selected = tree_->selectedItems();
    if (selected.size() != 1) return;
    const auto source = selected.constFirst()->data(0, pathRole).toString();
    const auto oldName = QFileInfo(source).fileName();
    bool accepted = false;
    const auto name = QInputDialog::getText(this, tr("Rename Archive Entry"), tr("Name"),
                                           QLineEdit::Normal, oldName, &accepted);
    if (!accepted || !validName(name) || name == oldName) return;
    editArchive(tr("Renaming entry"), [old = source.toStdString(),
                destination = (parentPath(source) + name).toStdString()](EditableArchive& zip) {
        auto entries = zip.entries();
        if (!entries) return Status::failure(entries.error().code, entries.error().message);
        for (const auto& entry : entries.value()) {
            if (inside(entry.path, destination)) return Status::failure(1, "The destination already exists");
        }
        for (const auto& entry : entries.value()) {
            if (inside(entry.path, old)) {
                const auto result = zip.renameEntry(entry.path, destination + entry.path.substr(old.size()));
                if (!result) return result;
            }
        }
        return Status::ok();
    });
}

void MainWindow::pasteEntries() {
    QString destinationFolder;
    const auto items = tree_->selectedItems();
    if (items.size() == 1) {
        const auto* item = items.constFirst();
        const auto path = item->data(0, pathRole).toString();
        destinationFolder = item->text(4) == tr("Folder") ? path + '/' : parentPath(path);
    }
    std::vector<std::pair<std::string, std::string>> moves;
    for (const auto& path : cutPaths_) {
        const auto nested = std::any_of(cutPaths_.begin(), cutPaths_.end(), [&](const QString& other) {
            return other != path && path.startsWith(other + '/');
        });
        if (nested) continue;
        const auto destination = destinationFolder + QFileInfo(path).fileName();
        if (destination.startsWith(path + '/')) {
            QMessageBox::warning(this, tr("Move Entries"), tr("A folder cannot be moved into itself."));
            return;
        }
        if (destination != path) moves.emplace_back(path.toStdString(), destination.toStdString());
    }
    if (moves.empty()) return;
    editArchive(tr("Moving archive entries"), [moves](EditableArchive& zip) {
        auto entries = zip.entries();
        if (!entries) return Status::failure(entries.error().code, entries.error().message);
        std::set<std::string> destinations;
        for (const auto& [from, to] : moves) {
            if (!destinations.insert(to).second || std::any_of(entries.value().begin(), entries.value().end(),
                [&](const ArchiveEntry& entry) { return inside(entry.path, to); })) {
                return Status::failure(1, "The destination already exists: " + to);
            }
        }
        for (const auto& entry : entries.value()) {
            for (const auto& [from, to] : moves) {
                if (!inside(entry.path, from)) continue;
                const auto status = zip.renameEntry(entry.path, to + entry.path.substr(from.size()));
                if (!status) return status;
                break;
            }
        }
        return Status::ok();
    });
}

void MainWindow::newFolder() {
    bool accepted = false;
    auto name = QInputDialog::getText(this, tr("New Archive Folder"), tr("Name"),
                                     QLineEdit::Normal, {}, &accepted);
    if (!accepted || !validName(name)) return;
    const auto selected = tree_->selectedItems();
    if (selected.size() == 1) {
        const auto* item = selected.constFirst();
        const auto path = item->data(0, pathRole).toString();
        name.prepend(item->text(4) == tr("Folder") ? path + '/' : parentPath(path));
    }
    editArchive(tr("Creating folder"), [name = name.toStdString()](EditableArchive& zip) {
        return zip.addDirectoryEntry(name);
    });
}

void MainWindow::dragEntry(const QString& path) {
    if (busy_ || path.isEmpty() || !previews_.isValid()) return;
    // Dragging one of several selected items takes all of them.
    QStringList dragged;
    for (const auto* item : tree_->selectedItems()) dragged << item->data(0, pathRole).toString();
    if (!dragged.contains(path)) dragged = {path};
    for (const auto& entry : archiveEntries_) {
        if (entry.isEncrypted && std::ranges::any_of(dragged, [&](const auto& item) {
            return inside(entry.path, item.toStdString());
        })) {
            statusBar()->showMessage(tr("Use Extract for password-protected files."), 4000);
            return;
        }
    }
    const auto directory = previews_.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    ExtractOptions options;
    for (const auto& item : dragged) options.onlyPaths.push_back(item.toStdString());
    options.overwrite = false;
    options.shouldCancel = cancellableJob();
    startJob(tr("Preparing dragged item"), [source = dataPath(), directory, options](ProgressCallback progress) mutable {
        auto archive = ArchiveAccess::open(source.toStdString(), options.password);
        if (!archive) return Status::failure(archive.error().code, archive.error().message);
        options.progress = std::move(progress);
        return archive.value().extract(directory.toStdString(), options);
    }, [this, directory, dragged] {
        QList<QUrl> urls;
        for (const auto& item : dragged) {
            const bool nested = std::ranges::any_of(dragged, [&](const auto& other) { return item.startsWith(other + '/'); });
            const auto output = QDir(directory).filePath(item);
            if (!nested && QFileInfo::exists(output)) urls << QUrl::fromLocalFile(output);
        }
        if (urls.isEmpty()) return;
        if (!QGuiApplication::mouseButtons().testFlag(Qt::LeftButton)) {
            statusBar()->showMessage(tr("Hold the mouse button until the item is ready to drag."), 4000);
            return;
        }
        auto* payload = new QMimeData;
        payload->setUrls(urls);
        auto* drag = new QDrag(screen_);
        drag->setMimeData(payload);
        drag->exec(Qt::CopyAction);
        drag->deleteLater();
    });
}

void MainWindow::previewEntry(bool external, bool checksum) {
    const auto selected = tree_->selectedItems();
    if (selected.size() != 1 || !previews_.isValid()) return;
    const auto* item = selected.constFirst();
    if (item->text(4) == tr("Folder")) return;
    const auto entry = item->data(0, pathRole).toString();
    const auto name = QFileInfo(entry).fileName();
    if (!validName(name)) return;
    const auto folder = previews_.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    ExtractOptions settings;
    settings.onlyPaths.push_back(entry.toStdString());
    settings.keepDirectoryStructure = false;
    settings.overwrite = false;
    const bool encrypted = item->data(0, encryptedRole).toBool();
    bool remember = false;
    if (encrypted && !askPassword(settings.password, &remember)) return;
    settings.shouldCancel = cancellableJob();
    startJob(tr("Preparing preview"), [source = dataPath(), folder, settings](ProgressCallback) {
        auto archive = ArchiveAccess::open(source.toStdString(), settings.password);
        if (!archive) return Status::failure(archive.error().code, archive.error().message);
        return archive.value().extract(folder.toStdString(), settings);
    }, [this, path = QDir(folder).filePath(name), external, checksum, entry, encrypted,
         secret = remember ? settings.password : std::string{}] {
        rememberPassword(archivePath_, secret);
        if (!QFileInfo::exists(path)) {
            statusBar()->showMessage(tr("This link has no contents to show. Open the item it points to."), 4000);
            return;
        }
        if (checksum) {
            showChecksums(this, {path});
            return;
        }
        if (external) {
            watchExternalEdit(path, entry, encrypted);
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            return;
        }
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(QFileInfo(path).fileName());
        dialog->resize(720, 540);
        auto* layout = new QVBoxLayout(dialog);
        QImageReader image(path);
        const auto dimensions = image.size();
        if (dimensions.isValid()) {
            image.setScaledSize(dimensions.scaled(680, 500, Qt::KeepAspectRatio));
            auto* label = new QLabel(dialog);
            label->setAlignment(Qt::AlignCenter);
            label->setPixmap(QPixmap::fromImage(image.read()));
            layout->addWidget(label);
        } else {
            auto* text = new QPlainTextEdit(dialog);
            text->setReadOnly(true);
            if (preference("prefs-files", "font", 0).toInt() == 0) text->setFont(QFont("Menlo", 12));
            else text->setFont(QFont(text->font().family(), 13));
            text->setLineWrapMode(preference("prefs-files", "wrap-long-lines", true).toBool()
                                      ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                const auto content = file.read(256 * 1024);
                text->setPlainText(content.contains('\0') ? tr("Open this file in its default app to view it.")
                                                          : QString::fromUtf8(content));
            }
            layout->addWidget(text);
        }
        auto* open = new QPushButton(tr("Open in Default App"), dialog);
        connect(open, &QPushButton::clicked, dialog, [this, path, entry, encrypted, generation = documentGeneration_] {
            if (generation == documentGeneration_) watchExternalEdit(path, entry, encrypted);
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        layout->addWidget(open);
        dialog->show();
    });
}

void MainWindow::archiveComment() {
    if (!zip_) {
        QMessageBox::information(this, tr("Archive Comment"), tr("Archive comments are available for ZIP archives."));
        return;
    }
    auto archive = ZipArchive::open(dataPath().toStdString());
    if (!archive) {
        QMessageBox::warning(this, tr("Archive Comment"), QString::fromStdString(archive.error().message));
        return;
    }
    const auto current = archive.value().comment();
    if (!current) {
        QMessageBox::warning(this, tr("Archive Comment"), QString::fromStdString(current.error().message));
        return;
    }
    bool accepted = false;
    const auto value = QInputDialog::getMultiLineText(this, tr("Archive Comment"), tr("Comment"),
                                                       QString::fromStdString(current.value()), &accepted);
    if (!accepted || value.toStdString() == current.value()) return;
    editArchive(tr("Updating archive comment"), [comment = value.toStdString()](EditableArchive& zip) {
        return zip.setComment(comment);
    });
}

void MainWindow::watchExternalEdit(const QString& path, const QString& entry, bool encrypted) {
    if (!zip_ || preference("prefs-general", "file-edited-in-another-app", 0).toInt() == 1) return;
    if (findChild<QFileSystemWatcher*>(path, Qt::FindDirectChildrenOnly)) return;
    const auto fingerprint = [path] {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray();
    };
    const auto original = fingerprint();
    if (original.isEmpty()) return;

    const auto directory = QFileInfo(path).absolutePath();
    auto* watcher = new QFileSystemWatcher({directory, path}, this);
    watcher->setObjectName(path);
    auto* delay = new QTimer(watcher);
    delay->setSingleShot(true);
    delay->setInterval(500);
    const auto schedule = [delay] { delay->start(); };
    connect(watcher, &QFileSystemWatcher::fileChanged, delay, schedule);
    connect(watcher, &QFileSystemWatcher::directoryChanged, delay, schedule);
    connect(delay, &QTimer::timeout, this,
        [this, watcher, delay, path, entry, encrypted, generation = documentGeneration_, fingerprint,
         previous = original]() mutable {
            if (documentGeneration_ != generation || !zip_) {
                watcher->deleteLater();
                return;
            }
            if (busy_) {
                delay->start();
                return;
            }
            if (!QFileInfo(path).isFile() || QFileInfo(path).isSymLink()) return;
            if (!watcher->files().contains(path)) watcher->addPath(path);
            const auto current = fingerprint();
            if (current.isEmpty() || current == previous) return;
            previous = current;

            const auto policy = preference("prefs-general", "file-edited-in-another-app", 0).toInt();
            if (policy == 1) return;
            if (policy == 0) {
                QMessageBox prompt(QMessageBox::Question, tr("File Changed"),
                    tr("Update %1 in the archive?").arg(QFileInfo(entry).fileName()), QMessageBox::NoButton, this);
                auto* update = prompt.addButton(tr("Update Archive"), QMessageBox::AcceptRole);
                prompt.addButton(tr("Skip Once"), QMessageBox::RejectRole);
                auto* stop = prompt.addButton(tr("Stop Asking for This File"), QMessageBox::DestructiveRole);
                prompt.exec();
                if (prompt.clickedButton() == stop) watcher->deleteLater();
                if (prompt.clickedButton() != update) return;
            }
            AddOptions options;
            if (encrypted && (!askPassword(options.password) || options.password.empty())) return;
            if (documentGeneration_ != generation || busy_) return;
            if (policy == 2 && direct_) {
                direct_ = false;
                statusBar()->showMessage(tr("Automatic saving is paused so that you can review this change first."), 5000);
            }
            editArchive(tr("Updating edited file"), [path, entry, options](EditableArchive& zip) {
                auto entries = zip.entries();
                if (!entries) return Status::failure(entries.error().code, entries.error().message);
                if (!std::ranges::any_of(entries.value(), [&](const ArchiveEntry& item) {
                    return item.path == entry.toStdString() && !item.isDirectory && item.isEncrypted == !options.password.empty();
                })) return Status::failure(1, "The original entry has changed or no longer exists");
                if (!options.password.empty()) {
                    const auto verified = zip.testEntry(entry.toStdString(), options.password);
                    if (!verified) return Status::failure(verified.error().code, verified.error().message);
                }
                return zip.addFile(entry.toStdString(), path.toStdString(), options);
            }, policy == 3);
        });
}

void MainWindow::showHash() {
    showChecksums(this, {dataPath()});
}

void MainWindow::slideshow() {
    if (!previews_.isValid()) return;
    QStringList images;
    ExtractOptions options;
    bool password = false;
    const auto formats = QImageReader::supportedImageFormats();
    for (const auto& entry : archiveEntries_) {
        if (entry.isDirectory) continue;
        const auto name = QString::fromStdString(entry.path);
        if (!archiveSearch_.isEmpty() && (archiveSearch_.contains('/') ||
            !name.contains(archiveSearch_, Qt::CaseInsensitive))) continue;
        if (!formats.contains(QFileInfo(name).suffix().toLower().toLatin1())) continue;
        images << name;
        options.onlyPaths.push_back(entry.path);
        password |= entry.isEncrypted;
    }
    images.sort(Qt::CaseInsensitive);
    if (images.isEmpty()) {
        statusBar()->showMessage(tr("This archive has no supported images"), 4000);
        return;
    }
    if (password && !askPassword(options.password)) return;
    const auto folder = previews_.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    options.overwrite = false;
    options.shouldCancel = cancellableJob();
    startJob(tr("Preparing slideshow"), [source = dataPath(), folder, options](ProgressCallback progress) mutable {
        auto archive = ArchiveAccess::open(source.toStdString(), options.password);
        if (!archive) return Status::failure(archive.error().code, archive.error().message);
        options.progress = std::move(progress);
        return archive.value().extract(folder.toStdString(), options);
    }, [this, folder, images] { showSlideshow(this, folder, images); });
}

void MainWindow::extractPreset(const QString& directory) {
    if (directory.isEmpty()) return;
    ExtractOptions settings;
    settings.overwrite = false;
    bool password = false;
    const auto selected = tree_->selectedItems();
    for (const auto* item : selected) {
        settings.onlyPaths.push_back(item->data(0, pathRole).toString().toStdString());
        password |= item->data(0, encryptedRole).toBool();
    }
    if ((selected.isEmpty() ? encrypted_ : password) && !askPassword(settings.password)) return;
    extractTo(directory, std::move(settings));
}

OperationsQueue* MainWindow::operationsQueue() {
    if (!queue_) {
        queue_ = new OperationsQueue(this, [this](const QString& message, const QString& archive) {
            appendTranscript(message, archive);
            statusBar()->showMessage(message, 6500);
            if (tray_ && tray_->isVisible() && preference("prefs-advanced", "show-notifications", true).toBool()) {
                tray_->showMessage(tr("BitSquash Work Queue"), message);
            }
        });
        queue_->setVisibilityChanged([this] { updateActions(); });
    }
    return queue_;
}

void MainWindow::showQueue() {
    auto* queue = operationsQueue();
    queue->show();
    queue->raise();
    queue->activateWindow();
}

void MainWindow::runBatch(bool extracting) {
    const auto inputs = QFileDialog::getOpenFileNames(this,
        extracting ? tr("Choose Archives to Extract") : tr("Choose Files to Compress"));
    if (inputs.isEmpty()) return;
    const auto destination = QFileDialog::getExistingDirectory(this, tr("Choose Output Folder"));
    if (destination.isEmpty()) return;
    operationsQueue()->add(extracting ? BatchOperation::Extract : BatchOperation::Compress, inputs, destination);
    showQueue();
}

void MainWindow::toggleCollectMode() {
    if (collectTimer_ && collectTimer_->isActive()) {
        collectTimer_->stop();
        collectArchive_.clear();
        screen_->viewCommand("collect=false");
        statusBar()->showMessage(tr("Copied files are no longer added"), 3500);
        return;
    }
    if (busy_ || (!archivePath_.isEmpty() && !zip_ && !editableSevenZip_)) {
        statusBar()->showMessage(tr("Open an archive that can be changed, or close the archive first"), 4500);
        return;
    }
    const auto result = QMessageBox::question(this, tr("Add Files as I Copy Them"),
        archivePath_.isEmpty()
            ? tr("Collect files you copy into the next new archive?")
            : tr("Add every file you copy to %1 until you turn this off?").arg(QFileInfo(archivePath_).fileName()));
    if (result != QMessageBox::Yes) return;
    if (!collectTimer_) {
        collectTimer_ = new QTimer(this);
        connect(collectTimer_, &QTimer::timeout, this, &MainWindow::collectClipboard);
    }
    collectArchive_ = archivePath_;
    clipboardRevision_ = fileClipboardChangeCount();
    collectTimer_->start(550);
    screen_->viewCommand("collect=true");
    statusBar()->showMessage(tr("Files you copy are added until you turn this off"));
}

void MainWindow::collectClipboard() {
    if (busy_ || archivePath_ != collectArchive_) return;
    const auto change = fileClipboardChangeCount();
    if (change == clipboardRevision_) return;
    clipboardRevision_ = change;
    const auto paths = readFilesFromClipboard();
    if (paths.isEmpty()) return;
    if (archivePath_.isEmpty()) {
        for (const auto& path : paths) {
            if (!collectedPaths_.contains(path)) collectedPaths_ << path;
        }
        statusBar()->showMessage(tr("%n file(s) collected for the next archive", nullptr, collectedPaths_.size()));
    } else {
        addFiles(paths, false);
    }
}

void MainWindow::openWithAction(const QString& action, const QStringList& paths) {
    if (paths.isEmpty()) return;
    if (action == "document") {
        // Holding Control and Command does the opposite of the setting for one archive.
        const bool opposite = QGuiApplication::queryKeyboardModifiers() == (Qt::ControlModifier | Qt::MetaModifier);
        const bool extracting = preference("prefs-general", "extract-at-once-when-opened-from-finder", false).toBool() != opposite;
        const auto available = presets("extract");
        const auto id = preference("preset-library", presetTab("extract") + "-default", "builtin-0").toString();
        const auto preset = std::ranges::find(available, id, &Preset::id);
        if (extracting && preset != available.end()) queueExtraction(*preset, paths, this);
        else openArchive(paths.constFirst());
    } else if (action == "open") {
        openArchive(paths.constFirst());
    } else if (action == "compress" || action == "add-to-new") {
        if (!busy_) createArchive(paths);
    } else if (action == "checksums") {
        showChecksums(this, paths);
    } else if (action == "extract") {
        const auto folder = QFileDialog::getExistingDirectory(this, tr("Choose Output Folder"));
        if (folder.isEmpty()) return;
        operationsQueue()->add(BatchOperation::Extract, paths, folder);
        showQueue();
    } else if (action == "test") {
        if (QMessageBox::question(this, tr("Test Archives"),
            tr("Queue %n archive(s) for testing?", nullptr, paths.size())) != QMessageBox::Yes) return;
        operationsQueue()->add(BatchOperation::Test, paths, {});
        showQueue();
    }
}

void MainWindow::openLink(const AppLink& link) {
    if (link.action == "collect") {
        startCollecting(link.files);
        return;
    }
    if (link.files.isEmpty()) {
        if (link.missing) QMessageBox::warning(this, tr("BitSquash Link"), tr("The file in the link does not exist."));
        return;
    }
    if (link.action == "compress" && !link.preset.isEmpty()) {
        const auto preset = findPreset("save", link.preset);
        if (!preset) QMessageBox::warning(this, tr("BitSquash Link"), tr("There is no save preset named “%1”.").arg(link.preset));
        else if (busy_) statusBar()->showMessage(tr("Wait for the current job, then try again."), 5000);
        else createArchive(link.files, true, false, preset->id);
        return;
    }
    if (link.action != "extract" || (link.preset.isEmpty() && link.place.isEmpty() && link.items.isEmpty())) {
        openWithAction(link.action, link.files);
        return;
    }
    const auto preset = findPreset("extract", link.preset);
    if (!preset && !link.preset.isEmpty()) {
        QMessageBox::warning(this, tr("BitSquash Link"), tr("There is no extract preset named “%1”.").arg(link.preset));
        return;
    }
    // Any web page can call a link, and a preset can open or move files.
    const auto allowed = QStringLiteral("links/allow");
    if (!link.trusted && !QSettings().value(allowed, false).toBool()) {
        QMessageBox question(QMessageBox::Question, tr("BitSquash Link"),
            preset ? tr("A link from another app or web page asks to extract with “%1”:").arg(preset->name)
                   : tr("A link from another app or web page asks to extract:"),
            QMessageBox::Cancel, this);
        question.setInformativeText(link.files.mid(0, 5).join('\n') +
            (link.files.size() > 5 ? tr("\nand %n more", nullptr, link.files.size() - 5) : QString()));
        auto* extract = question.addButton(tr("Extract"), QMessageBox::AcceptRole);
        auto* always = new QCheckBox(tr("Allow all links from now on"), &question);
        question.setCheckBox(always);
        question.setDefaultButton(QMessageBox::Cancel);
        // macOS clears the check box when the message box closes, so remember it when Extract is clicked.
        bool allowAll = false;
        connect(extract, &QAbstractButton::clicked, &question, [&allowAll, always] { allowAll = always->isChecked(); });
        question.exec();
        if (question.clickedButton() != extract) return;
        if (allowAll) QSettings().setValue(allowed, true);
    }
    if (preset) {
        queueExtraction(*preset, link.files, this, link.items);
        return;
    }
    ExtractOptions options;
    for (const auto& item : link.items) options.onlyPaths.push_back(item.toStdString());
    operationsQueue()->add(BatchOperation::Extract, link.files,
        link.place == "desktop" ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) : QString(), options);
    showQueue();
}

void MainWindow::queueExtraction(const Preset& preset, const QStringList& paths, QWidget* parent, const QStringList& items) {
    if (paths.isEmpty()) return;
    const auto value = [&](const QString& key, const QVariant& fallback = {}) {
        return presetValue(QStringLiteral("extract"), preset, key, fallback);
    };
    const auto location = value("extract-to").toInt();
    auto output = location == 1 ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
        : location == 2 ? QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation)
        : location == 4 ? value("chosen-folder").toString() : QString();
    if (output.isEmpty() && location != 0) {
        output = QFileDialog::getExistingDirectory(parent, tr("Choose Output Folder"));
        if (output.isEmpty()) return;
    }
    const auto disposition = value("move-archive-to").toInt();
    auto archiveFolder = value("move-archive-to-folder").toString();
    if (disposition == 2 && !QFileInfo(archiveFolder).isDir()) {
        archiveFolder = QFileDialog::getExistingDirectory(parent, tr("Move Archive To"));
        if (archiveFolder.isEmpty()) return;
    }
    ExtractOptions options;
    for (const auto& item : items) options.onlyPaths.push_back(item.toStdString());
    options.keepDirectoryStructure = !value("extract-flat").toBool();
    options.skipEmptyDirectories = value("skip-empty-folders", false).toBool();
    options.renameEntry = archivePathMapping({}, 0,
        static_cast<ArchiveRename>(std::clamp(value("rename-items", 0).toInt(), 0, 4)));
    const auto filter = presetFilterIndex(QStringLiteral("extract"), preset);
    applyExtractFilter(filter ? archiveFilters()[filter - 1] : SavedFilter{},
                       value("pattern").toString().trimmed(), options);
    std::function<QString(const QString&, const QString&)> whenComplete;
    // An archive stays when only some of its items were extracted.
    if ((disposition == 1 || disposition == 2) && items.isEmpty()) {
        whenComplete = [disposition, archiveFolder](const QString& input, const QString&) {
            const auto suffix = QFileInfo(input).suffix();
            if (suffix.size() == 3 && suffix.toInt() > 0) return tr("Split archives stay in place.");
            QFile file(input);
            if (disposition == 1) return file.moveToTrash() ? QString() : tr("The archive could not be moved to the Trash.");
            const auto target = QDir(archiveFolder).filePath(QFileInfo(input).fileName());
            return target == input || file.rename(target) ? QString() : tr("The archive could not be moved to %1.").arg(archiveFolder);
        };
    }
    const CompletionAction completion{static_cast<CompletionAction::Type>(std::clamp(value("completion-action", 0).toInt(), 0, 5)),
                                      value("completion-argument").toString()};
    if (completion.type != CompletionAction::None) {
        whenComplete = [this, completion, next = whenComplete](const QString& input, const QString& target) {
            completion.run(this, target);
            return next ? next(input, target) : QString();
        };
    }
    if (value("open-files").toBool()) whenComplete = [next = whenComplete](const QString& input, const QString& target) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(target));
        return next ? next(input, target) : QString();
    };
    operationsQueue()->add(BatchOperation::Extract, paths, output, options, whenComplete);
    showQueue();
}

void MainWindow::startCollecting(const QStringList& paths) {
    if (!collectTimer_ || !collectTimer_->isActive()) toggleCollectMode();
    if (paths.isEmpty() || !collectTimer_ || !collectTimer_->isActive()) return;
    if (!archivePath_.isEmpty()) {
        addFiles(paths, false);
        return;
    }
    for (const auto& path : paths) {
        if (!collectedPaths_.contains(path)) collectedPaths_ << path;
    }
    statusBar()->showMessage(tr("%n file(s) collected for the next archive", nullptr, collectedPaths_.size()));
}

void MainWindow::runMenuCommand(const QString& action, const QString& place) {
    if (action == "favorites") { manageFavorites(); return; }
    if (action == "places-reset") {
        QSettings settings;
        settings.remove("favoriteFolders");
        settings.remove("favoriteFolderVisibility");
        settings.remove("preferences/prefs-places");
        settings.sync();
        updateFavorites();
        return;
    }
    if (action == "file-rules") { manageFileRules(); return; }
    if (action == "menu-bar-setting") { updateMenuBarIcon(); return; }
    if (action == "lock-vault") { vault_.lock(); return; }
    if (action == "extensions") { openExtensionSettings(); return; }
    if (action == "help") { showHelp(this); return; }
    if (action == "filters") { manageArchiveFilters(this); return; }
    if (action == "vault") { showVault(); return; }
    if (action == "change-vault-password") { changeVaultPassword(); return; }
    if (action == "reset-vault") { resetVault(); return; }
    if (action == "collect-mode") { toggleCollectMode(); updateActions(); return; }
    if (action.startsWith("show:")) {
        auto url = screen_->url();
        url.setFragment(action.mid(5));
        screen_->setUrl(url);
        return;
    }
    if (action == "checksums") { showChecksums(this); return; }
    if (action == "queue") {
        if (queue_ && queue_->isVisible()) queue_->hide();
        else showQueue();
        updateActions();
        return;
    }
    if (action == "show-window") {
        if (isVisible() && !isMinimized()) hide();
        else {
            showNormal();
            raise();
            activateWindow();
        }
        updateActions();
        return;
    }
    if (action == "transcript") { showTranscript(); return; }
    if (action == "hidden" || action == "flat-folders" || action == "path-bar" ||
        action == "sidebar" || action == "inspector") {
        const bool shown = !viewChoice(action);
        QSettings().setValue(action, shown);
        screen_->viewCommand(action + (shown ? "=true" : "=false"));
        updateActions();
        return;
    }
    if (busy_) return;
    if (action == "recent-clear") { setRecent({}); return; }
    if (action == "open") {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open Archive"), {}, tr("All files (*)"));
        if (!path.isEmpty()) openArchive(path);
        return;
    }
    if (action == "new") { createArchive(); return; }
    if (action == "new-zip" || action == "new-encrypted-zip") {
        createArchive({}, true, action == "new-encrypted-zip");
        return;
    }
    if (action == "close-window") { close(); return; }
    if (action == "quit") { quitApplication(); return; }
    if (action == "close-archive") { closeArchive(); return; }
    if (action == "minimize") { showMinimized(); return; }
    if (action == "batch-extract" || action == "batch-compress") {
        runBatch(action == "batch-extract");
        return;
    }
    if (action == "about") { showAbout(); return; }
    if (action == "check-updates") {
#ifndef Q_OS_LINUX
        checkForUpdates(true);
#endif
        return;
    }
    if (action == "welcome") { showWelcome(); return; }
    if (action == "archive-types") { manageArchiveTypes(this); return; }
    if (action == "install-cli" || action == "remove-cli") { manageCli(action == "install-cli"); return; }
    if (action == "settings" || action == "save-presets" || action == "extract-presets") {
        showPreferences(this, action == "settings" ? QStringLiteral("prefs-general") : "prefs-" + action,
                        [this](const QString& command) { runMenuCommand(command); });
        return;
    }
    if (action == "settings-file") {
        const QFileInfo settings(QSettings().fileName());
        revealInFileManager(settings.exists() ? settings.absoluteFilePath() : settings.absolutePath());
        return;
    }
    if (action == "support-folder") {
        const auto path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (QDir().mkpath(path)) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        return;
    }
    if (action == "search" ||
        action == "next-pane" || action == "previous-pane") {
        screen_->viewCommand(action);
        return;
    }
    if (action == "zoom-in" || action == "zoom-out") {
        screen_->viewCommand(action);
        return;
    }
    if (action == "add-files") { addFiles(); return; }
    if (action == "add-folder") {
        const auto folder = QFileDialog::getExistingDirectory(this, tr("Add Folder"));
        if (!folder.isEmpty()) addFiles({folder});
        return;
    }
    if (action == "paste" && cutArchive_ == archivePath_ && !cutPaths_.isEmpty()) {
        pasteEntries();
        return;
    }
    if (action == "collect" || action == "paste") {
        QStringList paths;
        for (const auto& url : QApplication::clipboard()->mimeData()->urls()) {
            if (url.isLocalFile()) paths << url.toLocalFile();
        }
        if (!paths.isEmpty()) addFiles(paths);
        else statusBar()->showMessage(tr("Copy files to the clipboard first"), 4000);
        return;
    }
    if (archivePath_.isEmpty()) {
        statusBar()->showMessage(tr("Open an archive first"), 3000);
        return;
    }
    if (action == "change-password") changePassword();
    else if (action == "extract") extractArchive();
    else if (action == "test") testArchive();
    else if (action == "save" || action == "save-as") saveArchive(action == "save-as");
    else if (action == "extract-preset") {
        extractArchive(preference("preset-library", presetTab("extract") + "-default", "builtin-0").toString());
    }
    else if (action == "extract-next") extractPreset(QFileInfo(archivePath_).absolutePath());
    else if (action == "extract-desktop") extractPreset(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    else if (action == "extract-downloads") extractPreset(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    else if (action == "new-folder") newFolder();
    else if (action.startsWith("delete")) removeEntries(action);
    else if (action == "rename-entry") renameEntries();
    else if (action == "undo" || action == "redo") {
        const auto next = version_ + (action == "undo" ? -1 : 1);
        if (!direct_ && next >= 0 && next < versions_.size()) {
            version_ = next;
            loadArchive(archivePath_, dataPath(), false);
        }
    } else if (action == "direct") {
        if (!zip_ && !editableSevenZip_) {
            QMessageBox::information(this, tr("Save Changes Automatically"), tr("Open a writable ZIP or non-solid, unencrypted 7z archive."));
        } else if (direct_ || (confirmCloseArchive() && QMessageBox::question(this, tr("Save Changes Automatically"),
                   tr("Write every change to the archive at once? You cannot undo changes while this is on.")) ==
                   QMessageBox::Yes)) {
            direct_ = !direct_;
            for (const auto& path : versions_) QFile::remove(path);
            versions_.clear();
            version_ = savedVersion_ = -1;
            loadArchive(archivePath_, archivePath_, false);
        }
    } else if (action == "select-all") {
        for (QTreeWidgetItemIterator it(tree_); *it; ++it) (*it)->setSelected(true);
        screen_->viewCommand(action);
    } else if (action == "cut") {
        cutPaths_.clear();
        cutArchive_ = archivePath_;
        for (const auto* item : tree_->selectedItems()) cutPaths_ << item->data(0, pathRole).toString();
        if (!cutPaths_.isEmpty()) {
            statusBar()->showMessage(tr("Select a destination folder and choose Paste"), 4000);
        }
    } else if (action == "copy") {
        cutPaths_.clear();
        QStringList paths;
        for (const auto* item : tree_->selectedItems()) paths << item->data(0, pathRole).toString();
        if (!paths.isEmpty()) QApplication::clipboard()->setText(paths.join('\n'));
    } else if (action == "preview-item" || action == "open-item") {
        previewEntry(action == "open-item");
    } else if (action == "slideshow") {
        slideshow();
    } else if (action == "archive-comment") {
        archiveComment();
    } else if (action == "entry-checksum") {
        previewEntry(false, true);
    } else if (action == "hashes") {
        showHash();
    } else if (action == "share") {
        if (version_ != savedVersion_) {
            QMessageBox::information(this, tr("Share Archive"), tr("Save your changes before sharing."));
            return;
        }
        shareFile(this, archivePath_);
    } else if (action == "trash" || action == "move-desktop" ||
               action == "move-folder" || action == "rename-archive") {
        const QFileInfo archive(archivePath_);
        const auto suffix = archive.suffix();
        if (suffix.size() == 3 && suffix.toInt() > 0 &&
            archive.dir().exists(archive.completeBaseName() + (suffix == "001" ? ".002" : ".001"))) {
            QMessageBox::information(this, tr("Split Archive"), tr("Move or rename all archive parts together in Finder."));
            return;
        }
        if (!confirmCloseArchive()) return;
        const auto current = archivePath_;
        if (action == "trash") {
            if (QMessageBox::question(this, tr("Move Archive to Trash"),
                tr("Move %1 to the Trash?").arg(QFileInfo(current).fileName())) != QMessageBox::Yes) return;
            QFile file(current);
            if (!file.moveToTrash()) QMessageBox::warning(this, tr("Move to Trash"), file.errorString());
            else {
                removeArchiveFromSearch(current);
                savedVersion_ = version_;
                closeArchive();
            }
            return;
        }
        QString destination;
        if (action == "rename-archive") {
            bool accepted = false;
            const auto name = QInputDialog::getText(this, tr("Rename Archive"), tr("Name"),
                QLineEdit::Normal, QFileInfo(current).fileName(), &accepted);
            if (!accepted || !validName(name)) return;
            destination = QFileInfo(current).dir().filePath(name);
        } else {
            const auto directory = action == "move-desktop"
                ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)
                : place.isEmpty() ? QFileDialog::getExistingDirectory(this, tr("Move Archive To")) : place;
            if (directory.isEmpty()) return;
            destination = QDir(directory).filePath(QFileInfo(current).fileName());
        }
        if (current == destination) return;
        QFile file(current);
        if (!file.rename(destination)) {
            QMessageBox::warning(this, tr("Move Archive"), file.errorString());
            return;
        }
        recentPaths_.removeAll(current);
        removeArchiveFromSearch(current);
        loadArchive(destination, destination, true, TabChange::Keep, -1, archivePassword_);
    }
}

} // namespace bs
