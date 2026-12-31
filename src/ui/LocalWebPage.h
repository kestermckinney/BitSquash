#pragma once

#include <QGuiApplication>
#include <QStyleHints>
#include <QtGlobal>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInterceptor>

namespace bs {

// A page from the app's own resources. It never reaches the network or other files.
class LocalWebPage : public QWebEnginePage {
public:
    explicit LocalWebPage(QObject* parent) : QWebEnginePage(parent) {
        settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
        settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
        settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
        setUrlRequestInterceptor(new LocalResources(this));
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        // An open page only reads the color scheme again when one of its settings is applied.
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
            settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
        });
#endif
    }

private:
    class LocalResources final : public QWebEngineUrlRequestInterceptor {
    public:
        using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;

        void interceptRequest(QWebEngineUrlRequestInfo& request) override {
            const auto scheme = request.requestUrl().scheme();
            if (scheme != "qrc" && scheme != "data" && scheme != "about" && scheme != "blob") request.block(true);
        }
    };
};

} // namespace bs
