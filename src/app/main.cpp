#include "ui/MainWindow.h"
#include "core/Presets.h"
#include "platform/DesktopServices.h"

#include <QApplication>
#include <QFileOpenEvent>
#include <QFileInfo>
#include <QTimer>
#include <QIcon>
#include <QUrlQuery>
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
            QTimer::singleShot(0, this, [this, request] { open(request.first, request.second); });
        }
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() != QEvent::FileOpen) return QApplication::event(event);
        const auto* request = static_cast<QFileOpenEvent*>(event);
        const auto url = request->url();
        if (url.scheme() == "bitsquash") {
            const auto values = QUrlQuery(url).allQueryItemValues("file", QUrl::FullyDecoded);
            QStringList files;
            for (const auto& value : values) {
                const QUrl file(value);
                if (file.isLocalFile() && QFileInfo::exists(file.toLocalFile())) files << file.toLocalFile();
                if (files.size() >= 100) break;
            }
            if (files.isEmpty() && url.host() == "open") {
                const auto path = url.path(QUrl::FullyDecoded);
                if (path.startsWith('/') && QFileInfo::exists(path)) files << path;
            }
            open(url.host(), files);
        } else {
            open("document", {url.isLocalFile() ? url.toLocalFile() : request->file()});
        }
        return true;
    }

private:
    void open(const QString& action, const QStringList& paths) {
        if (paths.isEmpty() || paths.first().isEmpty()) return;
        if (!window_) {
            pending_.append({action, paths});
            return;
        }
        window_->showNormal();
        window_->raise();
        window_->activateWindow();
        window_->openWithAction(action, paths);
    }

    bs::MainWindow* window_ = nullptr;
    QList<QPair<QString, QStringList>> pending_;

};

} // namespace

int main(int argc, char* argv[]) {
    Application app(argc, argv);
    app.setOrganizationName(QStringLiteral("BitSquash"));
    app.setApplicationName(QStringLiteral("BitSquash"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));
    app.setQuitOnLastWindowClosed(bs::preference("prefs-general", "quit-when-the-last-window-closes", false).toBool());
    bs::registerScripts();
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
