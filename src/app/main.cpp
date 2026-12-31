#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "core/AppLink.h"
#include "platform/DesktopServices.h"
#ifdef Q_OS_LINUX
#include "platform/LinuxIntegration.h"
#endif

#include <QApplication>
#include <QFileOpenEvent>
#include <QFileInfo>
#include <QSettings>
#ifdef Q_OS_WIN
#include <QDir>
#include <QMessageBox>
#endif
#include <QTimer>
#include <QIcon>
#include <utility>

namespace {

#ifdef Q_OS_WIN
// File Explorer starts "Open with" apps in System32, and Qt WebEngine crashes when it starts there.
void leaveWindowsFolder() {
    const auto windows = QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot", "C:\\Windows"));
    const auto current = QDir::currentPath();
    if (!current.compare(windows, Qt::CaseInsensitive) || current.startsWith(windows + '/', Qt::CaseInsensitive)) {
        QDir::setCurrent(QDir::homePath());
    }
}
#endif

class Application final : public QApplication {
public:
    using QApplication::QApplication;

    void showWindow(bs::MainWindow& window) {
        window_ = &window;
        // Without the window there must be another way to reach the app.
        if (!window_->hasMenuBarIcon() || bs::preference("prefs-general", "open-an-empty-archive-window", true).toBool()) window_->show();
        else bs::setDockIconVisible(false);
        if (pendingActivate_) {
            pendingActivate_ = false;
            activate();
        }
        for (const auto& request : std::exchange(pending_, {})) {
            QTimer::singleShot(0, this, [this, request] { open(request); });
        }
    }

    void activate() {
        if (!window_) {
            pendingActivate_ = true;
            return;
        }
        window_->showNormal();
        window_->raise();
        window_->activateWindow();
    }

    void open(const bs::AppLink& link) {
        if (!window_) {
            pending_.append(link);
            return;
        }
        window_->showNormal();
        window_->raise();
        window_->activateWindow();
        window_->openLink(link);
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() != QEvent::FileOpen) return QApplication::event(event);
        const auto* request = static_cast<QFileOpenEvent*>(event);
        const auto url = request->url();
        if (url.scheme() == "bitsquash") {
            open(bs::parseAppLink(url));
        } else {
            const auto file = url.isLocalFile() ? url.toLocalFile() : request->file();
            if (!file.isEmpty()) open({.action = "document", .files = {file}});
        }
        return true;
    }

private:
    bs::MainWindow* window_ = nullptr;
    QList<bs::AppLink> pending_;
    bool pendingActivate_ = false;
};

} // namespace

int main(int argc, char* argv[]) {
#ifdef Q_OS_WIN
    const QDir startFolder(QDir::currentPath()); // Relative arguments start here.
    leaveWindowsFolder();
#endif
    Application app(argc, argv);
    app.setOrganizationName(QStringLiteral("BitSquash"));
    app.setApplicationName(QStringLiteral("BitSquash"));
    app.setApplicationVersion(QStringLiteral(BITSQUASH_VERSION));
#ifdef Q_OS_LINUX
    const auto linuxRequest = bs::parseLinuxArguments(app.arguments());
    bs::LinuxIntegration integration;
    if (bs::LinuxIntegration::busAvailable() && bs::LinuxIntegration::serviceRunning()) {
        const bool sent = linuxRequest ? bs::LinuxIntegration::sendLink(*linuxRequest)
                                       : bs::LinuxIntegration::sendActivate();
        if (sent) return 0;
    }
    if (bs::LinuxIntegration::busAvailable() && !integration.registerService()) {
        if (linuxRequest) bs::LinuxIntegration::sendLink(*linuxRequest);
        else bs::LinuxIntegration::sendActivate();
        return 0;
    }
#endif
    bool quitWhenClosed = bs::preference("prefs-general", "quit-when-the-last-window-closes", false).toBool();
#ifdef Q_OS_LINUX
    if (!QSettings().contains("preferences/prefs-general/quit-when-the-last-window-closes")) {
        // GNOME has no standard notification-area icon, so leaving a hidden process would
        // make the application impossible to reach again.
        quitWhenClosed = true;
    }
#endif
    app.setQuitOnLastWindowClosed(quitWhenClosed);
    bs::registerScripts();
    bs::convertMenuSettings();
    bs::publishPresets();
    bs::appLinkKey();
#ifndef Q_OS_MACOS
    // macOS uses the bundle icon for native alerts and notification authorization.
    app.setWindowIcon(QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")));
#endif

    bs::followColorScheme(app);
    bs::MainWindow window;
#ifdef Q_OS_LINUX
    integration.setHandlers([&app](const bs::AppLink& link) { app.open(link); },
                            [&app] { app.activate(); });
    app.showWindow(window);
    if (linuxRequest) app.open(*linuxRequest);
#else
    app.showWindow(window);
    if (app.arguments().size() > 1) {
        window.show();
#ifdef Q_OS_WIN
        const auto arguments = app.arguments();
        const auto command = arguments.at(1);
        if (command == "--explorer" || command == "--explorer-request") {
            if (const auto request = bs::parseExplorerArguments(arguments)) window.openLink(*request);
            else QMessageBox::warning(&window, QObject::tr("BitSquash"), QObject::tr("Cannot open this File Explorer request."));
        } else {
            window.openArchive(startFolder.absoluteFilePath(command));
        }
#else
        window.openArchive(app.arguments().at(1));
#endif
    }
#endif
    return app.exec();
}
