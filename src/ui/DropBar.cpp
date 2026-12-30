#include "MainWindow.h"

#include "CompletionAction.h"
#include "HelpLine.h"
#include "OperationsQueue.h"
#include "Preferences.h"
#include "core/PresetRules.h"
#include "platform/DesktopServices.h"

#include <QColorDialog>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDropEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QVBoxLayout>

namespace bs {
namespace {

class DropButton final : public QPushButton {
public:
    DropButton(QString text, std::function<void(const QStringList&)> run, QWidget* parent)
        : QPushButton(std::move(text), parent), run_(std::move(run)) {
        setAcceptDrops(true);
        setMinimumHeight(42);
        connect(this, &QPushButton::clicked, this, [this] { run_({}); });
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override {
        QStringList paths;
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) paths << url.toLocalFile();
        }
        if (paths.isEmpty()) return;
        event->acceptProposedAction();
        run_(paths);
    }

private:
    std::function<void(const QStringList&)> run_;
};

} // namespace

bool MainWindow::hasMenuBarIcon() const { return tray_ && tray_->isVisible(); }

void MainWindow::updateMenuBarIcon() {
    const auto enabled = preference("prefs-general", "show-icon-in-the-menu-bar", true).toBool();
    if (tray_) {
        tray_->setVisible(enabled);
        if (!enabled) setDockIconVisible(true);
        return;
    }
    if (!enabled || !QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_ = new QSystemTrayIcon(QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")), this);
    tray_->setToolTip(tr("BitSquash"));
    auto* menu = new QMenu(this);
    const auto showMainWindow = [this] {
        showNormal();
        raise();
        activateWindow();
    };
    auto* mainWindow = menu->addAction(tr("Show Main Window"));
    mainWindow->setCheckable(true);
    mainWindow->setStatusTip(helpText("show-window"));
    helpLine_->watch(menu);
    const auto syncMainWindow = [this, mainWindow] {
        mainWindow->setChecked(isVisible() && !isMinimized());
    };
    connect(menu, &QMenu::aboutToShow, mainWindow, syncMainWindow);
    connect(mainWindow, &QAction::triggered, this, [this, showMainWindow, syncMainWindow] {
        if (isVisible() && !isMinimized()) hide();
        else showMainWindow();
        syncMainWindow();
    });
    const auto add = [this, menu, showMainWindow](const QString& title, const QString& command) {
        menu->addAction(title, this, [this, showMainWindow, command] {
            if (command != "queue") showMainWindow();
            runMenuCommand(command);
        })->setStatusTip(helpText(command));
    };
    auto* dropBar = menu->addAction(tr("Show Drop Bar"));
    dropBar->setCheckable(true);
    dropBar->setStatusTip(helpText("show-drop-bar"));
    const auto findDropBar = [this] { return findChild<QDialog*>("dropBar", Qt::FindDirectChildrenOnly); };
    connect(menu, &QMenu::aboutToShow, dropBar, [dropBar, findDropBar] {
        const auto* dialog = findDropBar();
        dropBar->setChecked(dialog && dialog->isVisible());
    });
    connect(dropBar, &QAction::triggered, this, [this, findDropBar, dropBar] {
        auto* dialog = findDropBar();
        if (dialog && dialog->isVisible()) dialog->hide();
        else showDropBar();
        dialog = findDropBar();
        dropBar->setChecked(dialog && dialog->isVisible());
    });
    add(tr("New Archive…"), "new");
    add(tr("Open Archive…"), "open");
    add(tr("Collect from Clipboard"), "collect");
    add(tr("Operations Queue"), "queue");
    menu->addSeparator();
    menu->addAction(tr("Quit BitSquash"), this, &MainWindow::quitApplication)->setStatusTip(helpText("quit"));
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::messageClicked, this, &MainWindow::showQueue);
    tray_->show();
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

void MainWindow::showDropBar() {
    if (auto* existing = findChild<QDialog*>("dropBar", Qt::FindDirectChildrenOnly)) {
        existing->showNormal();
        existing->raise();
        existing->activateWindow();
        return;
    }

    auto* dialog = new QDialog(this, Qt::Tool);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
#ifdef Q_OS_MACOS
    dialog->setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    dialog->setObjectName("dropBar");
    dialog->setWindowTitle(tr("Drop Bar"));
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(new DropButton(tr("New Archive"), [this](const QStringList& paths) {
        if (!busy_) createArchive(paths);
    }, dialog));
    layout->addWidget(new DropButton(tr("Test Archives"), [this, dialog](QStringList paths) {
        if (paths.isEmpty()) paths = QFileDialog::getOpenFileNames(dialog, tr("Choose Archives"));
        if (paths.isEmpty()) return;
        operationsQueue()->add(BatchOperation::Test, paths, {});
        showQueue();
    }, dialog));

    for (const QString& kind : {QStringLiteral("save"), QStringLiteral("extract")}) {
        for (const auto& preset : presets(kind)) {
            if (!preset.starred) continue;
            const auto prefix = QStringLiteral("drop-bar/%1/%2/").arg(kind, preset.id);
            const auto fallback = tr("%1 · %2").arg(kind == "save" ? tr("Save") : tr("Extract"), preset.name);
            auto* button = new DropButton(QSettings().value(prefix + "name", fallback).toString(),
                [this, dialog, kind, preset](QStringList paths) {
                    if (kind == "save") {
                        if (!busy_) createArchive(paths, true, false, preset.id);
                        return;
                    }
                    if (paths.isEmpty()) paths = QFileDialog::getOpenFileNames(dialog, tr("Choose Archives"));
                    queueExtraction(preset, paths, dialog);
                }, dialog);
            button->setStatusTip(kind == "save" ? tr("Click, or drop files here, to compress them with “%1”.").arg(preset.name)
                                                : tr("Click, or drop archives here, to extract them with “%1”.").arg(preset.name));
            const auto applyColor = [button](const QColor& color) {
                if (color.isValid()) button->setStyleSheet(QStringLiteral("border-left: 6px solid %1").arg(color.name()));
            };
            applyColor(QColor(QSettings().value(prefix + "color").toString()));
            button->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(button, &QWidget::customContextMenuRequested, button,
                [this, button, applyColor, prefix](const QPoint& point) {
                    QMenu menu(button);
                    helpLine_->watch(&menu, button->window());
                    auto* rename = menu.addAction(tr("Rename…"));
                    auto* recolor = menu.addAction(tr("Choose Color…"));
                    rename->setStatusTip(tr("Change the text on this drop area. The preset keeps its name."));
                    recolor->setStatusTip(tr("Choose the color of the stripe on this drop area."));
                    const auto* chosen = menu.exec(button->mapToGlobal(point));
                    if (chosen == rename) {
                        bool accepted = false;
                        const auto name = QInputDialog::getText(button, tr("Name Drop Area"), tr("Name"),
                                                               QLineEdit::Normal, button->text(), &accepted).trimmed();
                        if (!accepted || name.isEmpty()) return;
                        button->setText(name);
                        QSettings().setValue(prefix + "name", name);
                    } else if (chosen == recolor) {
                        const auto color = QColorDialog::getColor(QColor(QSettings().value(prefix + "color").toString()), button);
                        if (!color.isValid()) return;
                        applyColor(color);
                        QSettings().setValue(prefix + "color", color.name());
                    }
                });
            layout->addWidget(button);
        }
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

} // namespace bs
