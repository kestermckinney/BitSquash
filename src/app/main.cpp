#include "ui/MainWindow.h"
#include "core/AppLink.h"
#include "platform/DesktopServices.h"

#include <QApplication>
#include <QFileOpenEvent>
#include <QFileInfo>
#include <QTimer>
#include <QIcon>
#include <utility>

namespace {

class Application final : public QApplication {
public:
    using QApplication::QApplication;

    void showWindow(bs::MainWindow& window) {
        window_ = &window;
        // Without the window there must be another way to reach the app.
        const bool reachable = window_->hasMenuBarIcon() || bs::preference("prefs-general", "open-the-drop-bar", false).toBool();
        if (!reachable || bs::preference("prefs-general", "open-an-empty-archive-window", true).toBool()) window_->show();
        else if (window_->hasMenuBarIcon()) bs::setDockIconVisible(false);
        for (const auto& request : std::exchange(pending_, {})) {
            QTimer::singleShot(0, this, [this, request] { open(request); });
        }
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

    bs::MainWindow* window_ = nullptr;
    QList<bs::AppLink> pending_;

};

} // namespace

int main(int argc, char* argv[]) {
    Application app(argc, argv);
    app.setOrganizationName(QStringLiteral("BitSquash"));
    app.setApplicationName(QStringLiteral("BitSquash"));
    app.setApplicationVersion(QStringLiteral(BITSQUASH_VERSION));
    app.setQuitOnLastWindowClosed(bs::preference("prefs-general", "quit-when-the-last-window-closes", false).toBool());
    bs::registerScripts();
    bs::publishPresets();
    bs::appLinkKey();
#ifndef Q_OS_MACOS
    // macOS uses the bundle icon for native alerts and notification authorization.
    app.setWindowIcon(QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")));
#endif

    bs::MainWindow window;
    app.showWindow(window);
    if (app.arguments().size() > 1) {
        window.show();
        window.openArchive(app.arguments().at(1));
    }
    return app.exec();
}
