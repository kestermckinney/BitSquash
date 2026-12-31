#include "KdeIntegration.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QtGlobal>

namespace bs {
namespace {

QString desktopText(const QString& value) {
    auto text = value;
    text.replace('\\', "\\\\");
    text.replace('\n', ' ');
    text.replace('\r', ' ');
    text.replace('\t', ' ');
    return text;
}

QString desktopExecArgument(const QString& value) {
    auto escaped = value;
    escaped.replace('\\', "\\\\");
    escaped.replace('"', "\\\"");
    escaped.replace('`', "\\`");
    escaped.replace('$', "\\$");
    escaped.replace('%', "%%");
    return QStringLiteral("\"%1\"").arg(escaped);
}

struct MenuAction {
    QString id;
    QString name;
    QStringList arguments;
};

QString actionExec(const QString& gui, const MenuAction& action) {
    QStringList parts;
    parts << desktopExecArgument(gui) << QStringLiteral("--bitsquash-action") << action.arguments.constFirst();
    for (qsizetype index = 1; index < action.arguments.size(); index += 2) {
        if (index + 1 >= action.arguments.size()) break;
        parts << action.arguments.at(index) << desktopExecArgument(action.arguments.at(index + 1));
    }
    parts << QStringLiteral("--") << QStringLiteral("%F");
    return parts.join(' ');
}

QString menuFile(const QString& mimeTypes, const QStringList& actions, const QString& gui,
                 const QList<MenuAction>& specs) {
    QStringList lines;
    lines << QStringLiteral("[Desktop Entry]")
          << QStringLiteral("Type=Service")
          << QStringLiteral("Name=BitSquash")
          << QStringLiteral("ServiceTypes=KonqPopupMenu/Plugin")
          << QStringLiteral("X-KDE-ServiceTypes=KonqPopupMenu/Plugin")
          << QStringLiteral("MimeType=") + mimeTypes
          << QStringLiteral("Actions=") + actions.join(';') + ';'
          << QStringLiteral("X-KDE-Priority=TopLevel")
          << QStringLiteral("X-KDE-Submenu=BitSquash");
    for (const auto& action : specs) {
        lines << QString()
              << QStringLiteral("[Desktop Action ") + action.id + ']'
              << QStringLiteral("Name=") + desktopText(action.name)
              << QStringLiteral("Icon=org.bitsquash.BitSquash")
              << QStringLiteral("Exec=") + actionExec(gui, action);
    }
    return lines.join('\n') + '\n';
}

QString archiveMimeTypes(const QJsonObject& state) {
    QStringList mimeTypes;
    for (const auto& value : state.value(QStringLiteral("archiveMimeTypes")).toArray()) {
        const auto mime = value.toString().trimmed();
        if (!mime.isEmpty() && !mimeTypes.contains(mime)) mimeTypes << mime;
    }
    if (mimeTypes.isEmpty()) mimeTypes << QStringLiteral("application/zip");
    return mimeTypes.join(';') + ';';
}

QList<MenuAction> archiveActions(const QJsonObject& state, int level) {
    QList<MenuAction> actions{
        {QStringLiteral("open"), QCoreApplication::translate("KdeIntegration", "Open in BitSquash"),
         {QStringLiteral("open")}},
        {QStringLiteral("extract"), QCoreApplication::translate("KdeIntegration", "Extract with BitSquash…"),
         {QStringLiteral("extract")}},
        {QStringLiteral("extractHere"), QCoreApplication::translate("KdeIntegration", "Extract Here"),
         {QStringLiteral("extract-here")}},
    };
    if (level < 2) return actions;
    actions.append({QStringLiteral("extractDesktop"), QCoreApplication::translate("KdeIntegration", "Extract to Desktop"),
                    {QStringLiteral("extract-desktop")}});
    qsizetype index = 0;
    for (const auto& value : state.value(QStringLiteral("extractPresets")).toArray()) {
        const auto fields = value.toObject();
        const auto id = fields.value(QStringLiteral("id")).toString();
        const auto name = fields.value(QStringLiteral("name")).toString();
        if (id.isEmpty() || name.isEmpty()) continue;
        actions.append(MenuAction{
            QStringLiteral("extractPreset%1").arg(index++),
            QCoreApplication::translate("KdeIntegration", "Extract with “%1”").arg(name),
            {QStringLiteral("extract"), QStringLiteral("--preset"), id},
        });
    }
    actions.append({QStringLiteral("test"), QCoreApplication::translate("KdeIntegration", "Test Archive"),
                    {QStringLiteral("test")}});
    return actions;
}

QList<MenuAction> compressActions(const QJsonObject& state, int level) {
    QList<MenuAction> actions{
        {QStringLiteral("compress"), QCoreApplication::translate("KdeIntegration", "Compress with BitSquash…"),
         {QStringLiteral("compress")}},
    };
    if (level < 2) return actions;
    qsizetype index = 0;
    for (const auto& value : state.value(QStringLiteral("savePresets")).toArray()) {
        const auto fields = value.toObject();
        const auto id = fields.value(QStringLiteral("id")).toString();
        const auto name = fields.value(QStringLiteral("name")).toString();
        if (id.isEmpty() || name.isEmpty()) continue;
        actions.append(MenuAction{
            QStringLiteral("compressPreset%1").arg(index++),
            QCoreApplication::translate("KdeIntegration", "Compress with “%1”").arg(name),
            {QStringLiteral("compress"), QStringLiteral("--preset"), id},
        });
    }
    actions.append({QStringLiteral("checksums"), QCoreApplication::translate("KdeIntegration", "Collect Checksums"),
                    {QStringLiteral("checksums")}});
    return actions;
}

bool writeIfChanged(const QString& path, const QByteArray& content) {
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly) && existing.readAll() == content) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) return false;
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup |
                                    QFileDevice::ReadOther);
    return true;
}

bool removeIfExists(const QString& path) {
    if (!QFileInfo::exists(path)) return false;
    return QFile::remove(path);
}

} // namespace

bool runningOnKdeDesktop() {
    auto desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP") + ' ' + qEnvironmentVariable("XDG_SESSION_DESKTOP") +
                   ' ' + qEnvironmentVariable("DESKTOP_SESSION");
    desktop = desktop.toLower();
    return desktop.contains(QStringLiteral("kde")) || desktop.contains(QStringLiteral("plasma")) ||
           qEnvironmentVariable("KDE_FULL_SESSION") == QLatin1String("true");
}

QString kdeServiceMenuDirectory(const QString& dataHome, int plasmaVersion) {
    return plasmaVersion == 5
        ? QDir(dataHome).filePath(QStringLiteral("kservices5/ServiceMenus"))
        : QDir(dataHome).filePath(QStringLiteral("kio/servicemenus"));
}

QList<KdeMenuTarget> kdeServiceMenuTargets() {
    if (const auto override = qEnvironmentVariable("BITSQUASH_KDE_SERVICE_MENU_DIR"); !override.isEmpty()) {
        return {KdeMenuTarget{override, 6}};
    }
    if (QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("bitsquash/kde-integration"))
            .isEmpty()) {
        return {};
    }
    int plasmaVersion = 6;
    const auto session = qEnvironmentVariable("KDE_SESSION_VERSION");
    if (session == QLatin1String("5")) {
        plasmaVersion = 5;
    } else if (session != QLatin1String("6")) {
        if (!QStandardPaths::findExecutable(QStringLiteral("kbuildsycoca5")).isEmpty() ||
            QFileInfo::exists(QStringLiteral("/usr/share/kservices5/ServiceMenus"))) {
            plasmaVersion = 5;
        } else if (!QStandardPaths::findExecutable(QStringLiteral("kbuildsycoca6")).isEmpty() ||
                   QFileInfo::exists(QStringLiteral("/usr/share/kio/servicemenus"))) {
            plasmaVersion = 6;
        }
    }
    auto dataHome = qEnvironmentVariable("XDG_DATA_HOME");
    if (dataHome.isEmpty()) dataHome = QDir(QDir::homePath()).filePath(QStringLiteral(".local/share"));
    return {KdeMenuTarget{kdeServiceMenuDirectory(dataHome, plasmaVersion), plasmaVersion}};
}

void publishKdeServiceMenus(const QJsonObject& state) {
    const auto targets = kdeServiceMenuTargets();
    if (targets.isEmpty()) return;
    const int level = state.value(QStringLiteral("menuLevel")).toInt();
    auto gui = state.value(QStringLiteral("gui")).toString();
    if (gui.isEmpty()) gui = QStringLiteral("bitsquash-gui");

    QString archiveContent;
    QString compressContent;
    if (level > 0) {
        const auto archive = archiveActions(state, level);
        const auto compress = compressActions(state, level);
        QStringList archiveIds;
        for (const auto& action : archive) archiveIds << action.id;
        QStringList compressIds;
        for (const auto& action : compress) compressIds << action.id;
        archiveContent = menuFile(archiveMimeTypes(state), archiveIds, gui, archive);
        compressContent = menuFile(QStringLiteral("all/allfiles;inode/directory;"), compressIds, gui, compress);
    }

    const auto archivePathName = QStringLiteral("bitsquash-archive.desktop");
    const auto compressPathName = QStringLiteral("bitsquash-compress.desktop");
    for (const auto& target : targets) {
        bool changed = false;
        const QDir directory(target.directory);
        if (level <= 0) {
            changed |= removeIfExists(directory.filePath(archivePathName));
            changed |= removeIfExists(directory.filePath(compressPathName));
        } else {
            if (!QDir().mkpath(target.directory)) continue;
            changed |= writeIfChanged(directory.filePath(archivePathName), archiveContent.toUtf8());
            changed |= writeIfChanged(directory.filePath(compressPathName), compressContent.toUtf8());
        }
        if (!changed) continue;
        if (!qEnvironmentVariableIsEmpty("BITSQUASH_KDE_SERVICE_MENU_DIR")) continue;
        const auto tool = target.plasmaVersion == 5 ? QStringLiteral("kbuildsycoca5") : QStringLiteral("kbuildsycoca6");
        auto path = QStandardPaths::findExecutable(tool);
        if (path.isEmpty()) {
            for (const auto& candidate : {
                     QStringLiteral("/usr/libexec/kf5/") + tool,
                     QStringLiteral("/usr/libexec/kf6/") + tool,
                     QStringLiteral("/usr/lib64/libexec/kf5/") + tool,
                     QStringLiteral("/usr/lib64/libexec/kf6/") + tool,
                     QStringLiteral("/usr/lib/x86_64-linux-gnu/libexec/kf5/") + tool,
                     QStringLiteral("/usr/lib/x86_64-linux-gnu/libexec/kf6/") + tool,
                 }) {
                if (QFileInfo(candidate).isExecutable()) {
                    path = candidate;
                    break;
                }
            }
        }
        if (!path.isEmpty()) QProcess::startDetached(path, {QStringLiteral("--noincremental")});
    }
}

} // namespace bs
