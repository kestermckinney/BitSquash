#include "AppLink.h"

#include <QDir>
#include <QFileInfo>
#include <QUrlQuery>

namespace bs {

QString appLinkKey() {
    const auto name = QStringLiteral("links/key");
    QSettings settings;
    auto key = settings.value(name).toString();
    if (key.isEmpty()) {
        key = QUuid::createUuid().toString(QUuid::WithoutBraces);
        settings.setValue(name, key);
    }
    return key;
}

AppLink parseAppLink(const QUrl& url) {
    AppLink link;
    link.action = url.host();
    // Documents from Finder can extract at once, so links must not pass as one.
    if (link.action == "document") link.action = "open";
    const auto addFile = [&link](QString path) {
#ifdef Q_OS_WIN
        // Links write C:/folder as /C:/folder. Network paths are refused, because only looking
        // at one can send the user's sign-in to the server that a web page chose.
        if (path.startsWith('/')) path.remove(0, 1);
        const bool absolute = path.size() > 2 && path[0].isLetter() && path[1] == ':' && path[2] == '/';
#else
        const bool absolute = path.startsWith('/');
#endif
        // Finder ends the address of a folder with a slash, which would leave its name empty.
        if (absolute && QFileInfo::exists(path)) link.files << QDir::cleanPath(path);
        else link.missing = true;
    };
    const auto path = url.path(QUrl::FullyDecoded);
    const auto query = url.query(QUrl::FullyDecoded);
    if (query.startsWith('/')) {
        // The short form has one plain path after the question mark.
        addFile(query);
    } else {
        const QUrlQuery values(url);
        for (const auto& value : values.allQueryItemValues("file", QUrl::FullyDecoded)) {
            const QUrl file(value);
            addFile(file.isLocalFile() ? file.toLocalFile() : value);
        }
        link.items = values.allQueryItemValues("item", QUrl::FullyDecoded);
        for (auto& item : link.items) while (item.endsWith('/')) item.chop(1);
        link.items.removeAll(QString());
        link.preset = values.queryItemValue("preset", QUrl::FullyDecoded);
        link.place = values.queryItemValue("to", QUrl::FullyDecoded);
        const auto key = values.queryItemValue("key", QUrl::FullyDecoded);
        link.trusted = !key.isEmpty() && key == appLinkKey();
    }
    if (link.action == "extract" || link.action == "compress") {
        if (link.preset.isEmpty()) link.preset = path.mid(1);
    } else if (link.files.isEmpty() && !link.missing && path.size() > 1) {
        addFile(path);
    }
    // Entry names only make sense for one archive.
    if (link.files.size() != 1) link.items.clear();
    return link;
}

std::optional<Preset> findPreset(const QString& kind, const QString& name) {
    const auto available = presets(kind);
    for (const auto& preset : available) if (preset.id == name) return preset;
    for (const auto& preset : available) if (preset.name.compare(name, Qt::CaseInsensitive) == 0) return preset;
    return std::nullopt;
}

} // namespace bs
