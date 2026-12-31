#include "MainWindow.h"

#include "HelpLine.h"
#include "OperationsQueue.h"
#include "Preferences.h"
#include "platform/DesktopServices.h"

#include <QIcon>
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
    // GNOME's AppIndicator extension reads IconName, so use the installed theme
    // icon when available and fall back to the bundled image for local builds.
    const QIcon icon = QIcon::fromTheme(QStringLiteral("org.bitsquash.BitSquash"),
                                        QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")));
    tray_ = new QSystemTrayIcon(icon, this);
    tray_->setToolTip(tr("BitSquash"));
    auto* menu = new QMenu(this);
    const auto showMainWindow = [this] {
        showNormal();
        raise();
        activateWindow();
    };
    trayMainWindow_ = menu->addAction(tr("Show Main Window"));
    trayMainWindow_->setCheckable(true);
    trayMainWindow_->setStatusTip(helpText("show-window"));
    trayWorkQueue_ = menu->addAction(tr("Show Work Queue"));
    trayWorkQueue_->setCheckable(true);
    trayWorkQueue_->setStatusTip(helpText("queue"));
    helpLine_->watch(menu);
    connect(menu, &QMenu::aboutToShow, this, [this] { updateActions(); });
    connect(trayMainWindow_, &QAction::triggered, this, [this] { runMenuCommand("show-window"); });
    connect(trayWorkQueue_, &QAction::triggered, this, [this] { runMenuCommand("queue"); });
    const auto add = [this, menu, showMainWindow](const QString& title, const QString& command) {
        menu->addAction(title, this, [this, showMainWindow, command] {
            showMainWindow();
            runMenuCommand(command);
        })->setStatusTip(helpText(command));
    };
    add(tr("New Archive…"), "new");
    add(tr("Open Archive…"), "open");
    add(tr("Add from Clipboard"), "collect");
    menu->addSeparator();
    menu->addAction(tr("Quit BitSquash"), this, &MainWindow::quitApplication)->setStatusTip(helpText("quit"));
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::messageClicked, this, &MainWindow::showQueue);
    tray_->show();
}

} // namespace bs
