#include "MainWindow.h"

#include "HelpLine.h"
#include "OperationsQueue.h"
#include "Preferences.h"
#include "platform/DesktopServices.h"

#include <QMenu>
#include <QSystemTrayIcon>

namespace bs {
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
    add(tr("New Archive…"), "new");
    add(tr("Open Archive…"), "open");
    add(tr("Add from Clipboard"), "collect");
    add(tr("Operations Queue"), "queue");
    menu->addSeparator();
    menu->addAction(tr("Quit BitSquash"), this, &MainWindow::quitApplication)->setStatusTip(helpText("quit"));
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::messageClicked, this, &MainWindow::showQueue);
    tray_->show();
}

} // namespace bs
