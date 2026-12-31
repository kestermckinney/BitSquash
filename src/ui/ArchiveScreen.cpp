#include "ArchiveScreen.h"
#include "HelpLine.h"
#include "LocalWebPage.h"
#include "core/Presets.h"
#include "core/KdeIntegration.h"
#include "PreferencesDialog.h"
#include "Preferences.h"
#include <QFile>
#include <QWebChannel>

#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTimer>
#include <QSettings>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>

namespace bs {
namespace {

const QUrl runtimePage(QStringLiteral("qrc:/bitsquash/src/ui/runtime.html"));

class RuntimePage final : public LocalWebPage {
public:
    using LocalWebPage::LocalWebPage;

    std::function<void(const QUrl&)> action;
    std::function<void(const QString&)> help; // Receives the key of the control under the pointer.

private:
    // Help uses the console because a navigation could replace a click that is still on its way.
    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString& message, int line,
                                  const QString& source) override {
        const auto prefix = QStringLiteral("bitsquash-help:");
        if (!message.startsWith(prefix)) QWebEnginePage::javaScriptConsoleMessage(level, message, line, source);
        else if (help) help(message.mid(prefix.size()));
    }

    bool acceptNavigationRequest(const QUrl& url, NavigationType, bool mainFrame) override {
        if (mainFrame && url.scheme() == "qrc" && url.path() == "/bitsquash/action" && action) {
            QTimer::singleShot(0, this, [this, url] { action(url); });
            return false;
        }
        return url.adjusted(QUrl::RemoveFragment) == runtimePage || (!mainFrame && url == QUrl("about:srcdoc"));
    }
};

} // namespace

ArchiveScreen::ArchiveScreen(QWidget* parent) : QWebEngineView(parent) {
    auto* localPage = new RuntimePage(this);
    setPage(localPage);
    QWebEngineScript mode;
    mode.setName(QStringLiteral("BitSquash Archive View"));
    mode.setInjectionPoint(QWebEngineScript::DocumentCreation);
    mode.setWorldId(QWebEngineScript::MainWorld);
#ifdef Q_OS_LINUX
    mode.setSourceCode(QStringLiteral("window.bitSquashArchiveView = true; window.bitSquashLinux = true;"));
#else
    mode.setSourceCode(QStringLiteral("window.bitSquashArchiveView = true;"));
#endif
    localPage->scripts().insert(mode);
    localPage->action = [this](const QUrl& url) {
        const QUrlQuery query(url);
        const auto action = query.queryItemValue("name");
        const auto path = query.queryItemValue("path", QUrl::FullyDecoded);
        emit archiveAction(action, path);
    };
    localPage->help = [this](const QString& key) { emit helpRequested(helpText(key)); };
    setAcceptDrops(false);
    connect(this, &QWebEngineView::loadFinished, this, [this](bool ok) {
        if (!ok) return;
        page()->runJavaScript(QStringLiteral("window.installBitSquashView()"));
        loaded_ = true;
        renderArchive();
    });
    load(runtimePage);
}

bool viewChoice(const QString& name) {
    return QSettings().value(name, name == "path-bar" || name == "inspector").toBool();
}

void ArchiveScreen::setArchive(const QJsonObject& archive) {
    archive_ = archive;
    archive_["viewPreferences"] = QJsonObject{
        {"hidden", viewChoice("hidden")},
        {"flatFolders", viewChoice("flat-folders")},
        {"pathBar", viewChoice("path-bar")},
        {"sidebar", viewChoice("sidebar")},
        {"inspector", viewChoice("inspector")},
        {"hiddenColumns", QSettings().value("hidden-columns", "3,4").toString()},
        {"packages", preference("prefs-files", "open-packages-like-folders", false).toBool()},
        {"binarySizes", preference("prefs-advanced", "show-sizes-in-kib-mib-and-gib", false).toBool()}
    };
    renderArchive();
}

void ArchiveScreen::viewCommand(const QString& command) {
    const auto json = QJsonDocument(QJsonArray{command}).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.bitSquashViewCommand?.(%1[0])").arg(QString::fromUtf8(json)));
}

void ArchiveScreen::setEntryPreview(const QJsonObject& preview) {
    const auto json = QJsonDocument(preview).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.bitSquashEntryPreview?.(%1)").arg(QString::fromUtf8(json)));
}

void ArchiveScreen::setThumbnails(const QJsonObject& thumbnails) {
    const auto json = QJsonDocument(thumbnails).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.bitSquashThumbnails?.(%1)").arg(QString::fromUtf8(json)));
}

void ArchiveScreen::setFavorites(const QJsonArray& favorites) {
    favorites_ = favorites;
    if (!loaded_) return;
    const auto json = QJsonDocument(favorites).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.bitSquashFavorites?.(%1)").arg(QString::fromUtf8(json)));
}

void ArchiveScreen::setRecent(const QJsonArray& paths) {
    archive_["recent"] = paths;
    const auto json = QJsonDocument(paths).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.bitSquashRecent?.(%1)").arg(QString::fromUtf8(json)));
}

void ArchiveScreen::renderArchive() {
    if (!loaded_) return;
    archive_["favorites"] = favorites_;
    const auto json = QJsonDocument(archive_).toJson(QJsonDocument::Compact);
    page()->runJavaScript(QStringLiteral("window.showBitSquashArchive(%1)").arg(QString::fromUtf8(json)));
}

void showPreferences(QWidget* parent, const QString& screen, std::function<void(const QString&)> action) {
    const auto dialogName = QStringLiteral("bitSquashPreferences");
    auto address = runtimePage;
    address.setFragment(screen);

    if (auto* existing = parent->findChild<QDialog*>(dialogName, Qt::FindDirectChildrenOnly)) {
        auto* view = existing->findChild<QWebEngineView*>();
        if (view && view->url() != address) view->setUrl(address);
        existing->showNormal();
        existing->raise();
        existing->activateWindow();
        return;
    }

    auto* dialog = new QDialog(parent);
    dialog->setObjectName(dialogName);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("BitSquash Settings"));
    dialog->resize(850, 650);
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* view = new QWebEngineView(dialog);
    auto* page = new RuntimePage(view);
    view->setPage(page);
    QWebEngineScript mode;
    mode.setName(QStringLiteral("BitSquash Preferences Dialog"));
    mode.setInjectionPoint(QWebEngineScript::DocumentCreation);
    mode.setWorldId(QWebEngineScript::MainWorld);
#ifdef Q_OS_WIN
    mode.setSourceCode(QStringLiteral("window.bitSquashPreferencesDialog = true; window.bitSquashWindows = true;"));
#elif defined(Q_OS_LINUX)
    mode.setSourceCode(QStringLiteral("window.bitSquashPreferencesDialog = true; window.bitSquashLinux = true;") +
                       (bs::runningOnKdeDesktop() ? QStringLiteral(" window.bitSquashKde = true;") : QString()));
#else
    mode.setSourceCode(QStringLiteral("window.bitSquashPreferencesDialog = true;"));
#endif
    page->scripts().insert(mode);
    auto* channel = new QWebChannel(page);
    auto* bridge = new PreferencesBridge(dialog);
    if (action) QObject::connect(bridge, &PreferencesBridge::requested, parent, action);
    channel->registerObject(QStringLiteral("preferences"), bridge);
    page->setWebChannel(channel);
    QObject::connect(bridge, &PreferencesBridge::changed, dialog, [parent, action](const QString& key, const QVariant& value) {
        if (key == "prefs-general/show-icon-in-the-menu-bar" && action) action("menu-bar-setting");
        if (key == "prefs-general/quit-when-the-last-window-closes") {
            QApplication::setQuitOnLastWindowClosed(value.toBool());
        }
        const auto apply = [&](const char* command) {
            if (auto* browser = parent->findChild<ArchiveScreen*>()) {
                browser->viewCommand(QLatin1String(command) + (value.toBool() ? "=true" : "=false"));
            }
        };
        if (key == "prefs-files/open-packages-like-folders") apply("packages");
        if (key.isEmpty() || key.contains("-presets") || key.contains("right-click-menu") ||
            key.contains("prefs-archive-types")) publishPresets();
        if (key == "prefs-advanced/show-sizes-in-kib-mib-and-gib") {
            if (auto* browser = parent->findChild<ArchiveScreen*>()) {
                browser->viewCommand(value.toBool() ? "binary-sizes=true" : "binary-sizes=false");
            }
        }
    });
    QObject::connect(view, &QWebEngineView::loadFinished, dialog, [page](bool ok) {
        if (!ok) return;
        QFile script(":/qtwebchannel/qwebchannel.js");
        if (!script.open(QIODevice::ReadOnly)) return;
        page->runJavaScript(QString::fromUtf8(script.readAll()) +
            QStringLiteral("\nwindow.installBitSquashPreferences()"));
    });
    layout->addWidget(view);
    page->help = [line = addHelpLabel(dialog)](const QString& key) { line->setText(helpText(key)); };
    view->load(address);
    dialog->show();
}

} // namespace bs
