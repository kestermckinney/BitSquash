#include "ui/MainWindow.h"
#include "core/AppLink.h"
#include "platform/DesktopServices.h"

#include <QApplication>
#include <QFileOpenEvent>
#include <QFileInfo>
#ifdef Q_OS_WIN
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStringDecoder>
#endif
#include <QTimer>
#include <QIcon>
#include <utility>

namespace {

#ifdef Q_OS_WIN
std::optional<bs::AppLink> explorerLink(const QStringList& arguments) {
    const auto command = arguments.value(1);
    bs::AppLink link;
    if (command == "--explorer-request" && arguments.size() == 3) {
        const QFileInfo request(arguments.at(2));
        static const QRegularExpression requestName(QStringLiteral(
            R"(^BitSquash-Explorer-\{[0-9a-fA-F-]{36}\}\.request$)"));
        if (request.isSymLink() || !requestName.match(request.fileName()).hasMatch() ||
            request.dir().canonicalPath().compare(QDir(QDir::tempPath()).canonicalPath(), Qt::CaseInsensitive)) return {};
        QFile file(request.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) return {};
        const auto data = file.read(4 * 1024 * 1024 + 1);
        file.close();
        if (data.size() > 4 * 1024 * 1024 || data.size() % 2 != 0) return {};
        QStringDecoder decoder(QStringDecoder::Utf16LE);
        const QString contents = decoder.decode(data);
        if (decoder.hasError()) return {};
        auto fields = contents.split(QChar(u'\0'));
        if (fields.size() < 3) return {};
        link.action = fields.takeFirst();
        link.preset = fields.takeFirst();
        link.files = std::move(fields);
        file.remove();
    } else if (command == "--explorer" && arguments.size() > 3) {
        link.action = arguments.at(2);
        qsizetype start = 3;
        if (arguments.size() > 5 && arguments.at(start) == "--preset") {
            link.preset = arguments.at(start + 1);
            start += 2;
        }
        if (arguments.at(start) == "--") ++start;
        link.files = arguments.mid(start);
    } else {
        return {};
    }
    if (link.action == "extract-here" || link.action == "extract-desktop") {
        link.place = link.action == "extract-here" ? QStringLiteral("here") : QStringLiteral("desktop");
        link.action = QStringLiteral("extract");
    }
    if (link.files.isEmpty() ||
        (link.action != "open" && link.action != "compress" && link.action != "extract" &&
         link.action != "test" && link.action != "checksums")) return {};
    return link;
}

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
#ifdef Q_OS_WIN
    const QDir startFolder(QDir::currentPath()); // Relative arguments start here.
    leaveWindowsFolder();
#endif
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
#ifdef Q_OS_WIN
        const auto arguments = app.arguments();
        const auto command = arguments.at(1);
        if (command == "--explorer" || command == "--explorer-request") {
            if (const auto request = explorerLink(arguments)) window.openLink(*request);
            else QMessageBox::warning(&window, QObject::tr("BitSquash"), QObject::tr("Cannot open this File Explorer request."));
        } else {
            window.openArchive(startFolder.absoluteFilePath(command));
        }
#else
        window.openArchive(app.arguments().at(1));
#endif
    }
    return app.exec();
}
