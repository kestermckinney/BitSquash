#include "PresetRules.h"
#include "KdeIntegration.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <optional>

namespace bs {

using namespace filter_rules;

namespace filter_rules {

QVariantMap rule(Field field, Compare type, const QString& value) {
    return {{"field", field}, {"op", type}, {"value", value}};
}

QVariantMap group(Group type, QVariantList items) {
    return {{"group", type}, {"items", std::move(items)}};
}

} // namespace filter_rules

namespace {

QRegularExpression wildcardPattern(const QString& pattern, Qt::CaseSensitivity casing) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QRegularExpression::fromWildcard(pattern, casing, QRegularExpression::NonPathWildcardConversion);
#else
    return QRegularExpression::fromWildcard(pattern, casing);
#endif
}

std::optional<double> parseSize(const QString& value) {
    static const QRegularExpression size(
        QStringLiteral(R"(^\s*(\d+(?:\.\d+)?)\s*(B|bytes?|KiB|MiB|GiB|KB|MB|GB)?\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = size.match(value);
    if (!match.hasMatch()) {
        bool ok = false;
        const auto bytes = value.toDouble(&ok);
        return ok && std::isfinite(bytes) && bytes >= 0.0 ? std::optional(bytes) : std::nullopt;
    }
    const auto unit = match.captured(2).toLower();
    double multiplier = 1;
    if (unit == "kb") multiplier = 1000;
    else if (unit == "mb") multiplier = 1000000;
    else if (unit == "gb") multiplier = 1000000000;
    else if (unit == "kib") multiplier = 1024;
    else if (unit == "mib") multiplier = 1024 * 1024;
    else if (unit == "gib") multiplier = 1024 * 1024 * 1024;
    bool ok = false;
    const auto bytes = match.captured(1).toDouble(&ok) * multiplier;
    return ok && std::isfinite(bytes) ? std::optional(bytes) : std::nullopt;
}

QDateTime parseDate(const QString& value, int comparison, const QDateTime& now = QDateTime::currentDateTime()) {
    if (comparison != Within) {
        const auto exact = QDateTime::fromString(value.trimmed(), Qt::ISODate);
        return exact.isValid() ? exact : QDate::fromString(value.trimmed(), Qt::ISODate).startOfDay();
    }
    static const QRegularExpression duration(
        QStringLiteral(R"(^\s*(\d{1,5})\s*(days?|weeks?|months?|years?)\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = duration.match(value);
    if (!match.hasMatch()) return {};
    const auto count = match.captured(1).toInt();
    const auto unit = match.captured(2).front().toLower();
    if (unit == 'y') return now.addYears(-count);
    if (unit == 'm') return now.addMonths(-count);
    return now.addDays(unit == 'w' ? -7 * count : -count);
}

bool ruleMatches(const QVariantMap& expression, const ArchiveEntry& entry) {
    const int field = expression.value("field").toInt();
    const int compare = expression.value("op").toInt();
    const auto expected = expression.value("value").toString();
    if (expected.isEmpty()) return false;
    if (field == Size || field == Modified) {
        double limit;
        if (field == Size) {
            const auto bytes = parseSize(expected);
            if (!bytes || entry.isDirectory) return false;
            limit = *bytes;
        } else {
            const auto now = QDateTime::currentDateTime();
            const auto date = parseDate(expected, compare, now);
            if (!date.isValid() || !entry.modified) return false;
            limit = static_cast<double>(date.toSecsSinceEpoch());
            if (compare == Within) return entry.modified >= limit && entry.modified <= now.toSecsSinceEpoch();
        }
        const auto actual = field == Size ? static_cast<double>(entry.size) : static_cast<double>(entry.modified);
        if (compare == Less) return actual < limit;
        if (compare == More) return actual > limit;
        if (compare == AtMost) return actual <= limit;
        if (compare == AtLeast) return actual >= limit;
        if (compare == Differs) return actual != limit;
        return compare == Equal && actual == limit;
    }
    auto text = field == Name ? QString::fromStdString(entry.name()) : QString::fromStdString(entry.path);
    if (field == Kind) text = entry.isDirectory ? QStringLiteral("Folder") : QStringLiteral("File");
    constexpr auto casing = Qt::CaseInsensitive;
    switch (compare) {
    case Equal: return text.compare(expected, casing) == 0;
    case Differs: return text.compare(expected, casing) != 0;
    case Contains: return text.contains(expected, casing);
    case Starts: return text.startsWith(expected, casing);
    case Ends: return text.endsWith(expected, casing);
    case Wildcard: return wildcardPattern(expected, casing).match(text).hasMatch();
    case Regex: return QRegularExpression(expected, QRegularExpression::CaseInsensitiveOption).match(text).hasMatch();
    default: return false;
    }
}

} // namespace

bool filter_rules::validExpression(const QVariantMap& expression) {
    if (expression.contains("group")) {
        const auto rules = expression.value("items").toList();
        return !rules.isEmpty() && std::ranges::all_of(rules, [](const auto& item) {
            return filter_rules::validExpression(item.toMap());
        });
    }
    const auto value = expression.value("value").toString();
    if (value.trimmed().isEmpty()) return false;
    const auto field = expression.value("field").toInt();
    const auto comparison = expression.value("op").toInt();
    if (field == Modified || field == Size) {
        const bool relational = comparison == Equal || comparison == Differs || comparison == Less ||
                                comparison == More || comparison == AtMost || comparison == AtLeast;
        if (field == Modified) return (relational || comparison == Within) && parseDate(value, comparison).isValid();
        return relational && parseSize(value).has_value();
    }
    if (comparison == Regex) return QRegularExpression(value).isValid();
    return comparison >= Equal && comparison <= Wildcard;
}

QList<SavedFilter> archiveFilters() {
    const auto addDirectory = [](QVariantList& rules, const QString& name) {
        rules << rule(Name, Equal, name) << rule(Path, Wildcard, "*" + name + "/*");
    };
    QVariantList macRules{rule(Name, Equal, ".DS_Store"), rule(Name, Starts, "._"),
        rule(Name, Equal, ".LSOverride")};
    addDirectory(macRules, "__MACOSX");
    addDirectory(macRules, ".Spotlight-V100");
    addDirectory(macRules, ".fseventsd");
    addDirectory(macRules, ".Trashes");
    addDirectory(macRules, ".TemporaryItems");
    addDirectory(macRules, ".DocumentRevisions-V100");
    addDirectory(macRules, ".AppleDouble");
    addDirectory(macRules, ".AppleDB");
    QVariantList windowsRules{rule(Name, Equal, "Thumbs.db"), rule(Name, Equal, "ehthumbs.db"),
        rule(Name, Equal, "ehthumbs_vista.db"), rule(Name, Equal, "desktop.ini"),
        rule(Name, Equal, "pagefile.sys"), rule(Name, Equal, "hiberfil.sys"),
        rule(Name, Equal, "swapfile.sys"), rule(Name, Equal, "IconCache.db"),
        rule(Name, Equal, "WPSettings.dat"), rule(Name, Equal, "IndexerVolumeGuid"),
        rule(Name, Starts, "~$")};
    addDirectory(windowsRules, "$RECYCLE.BIN");
    addDirectory(windowsRules, "System Volume Information");
    QVariantList linuxRules{rule(Name, Equal, ".directory"), rule(Name, Equal, "aquota.user"),
        rule(Name, Equal, "aquota.group"), rule(Name, Wildcard, ".nfs*"),
        rule(Name, Wildcard, ".fuse_hidden*"), rule(Name, Wildcard, ".smbdelete*"),
        rule(Name, Wildcard, ".Trash-*"), rule(Path, Wildcard, "*.Trash-*/*"),
        rule(Name, Wildcard, ".~lock.*#")};
    addDirectory(linuxRules, "lost+found");
    addDirectory(linuxRules, ".thumbnails");
    addDirectory(linuxRules, ".Trash");
    QList<SavedFilter> result{
        {"builtin-mac", QObject::tr("Mac clutter"), group(Any, macRules)},
        {"builtin-windows", QObject::tr("Windows clutter"), group(Any, windowsRules)},
        {"builtin-linux", QObject::tr("Linux clutter"), group(Any, linuxRules)},
        {"builtin-vcs", QObject::tr("Version control"), group(Any, {rule(Name, Equal, ".git"), rule(Name, Equal, ".svn"),
            rule(Path, Wildcard, "*/.git/*"), rule(Path, Wildcard, ".git/*"),
            rule(Path, Wildcard, "*/.svn/*"), rule(Path, Wildcard, ".svn/*")})},
        {"builtin-build", QObject::tr("Build output"), group(Any, {rule(Name, Equal, "build"),
            rule(Path, Wildcard, "build/*"), rule(Path, Wildcard, "*/build/*"), rule(Name, Wildcard, "*.o")})},
        {"builtin-large", QObject::tr("Files over 1 GiB"), rule(Size, More, "1073741824")},
        {"builtin-pictures", QObject::tr("Only pictures"), group(Any, {rule(Name, Wildcard, "*.jpg"),
            rule(Name, Wildcard, "*.jpeg"), rule(Name, Wildcard, "*.png"), rule(Name, Wildcard, "*.heic"),
            rule(Name, Wildcard, "*.tif"), rule(Name, Wildcard, "*.tiff")}), true, true},
    };
    for (const auto& value : QSettings().value(settingsKey).toList()) {
        const auto item = value.toMap();
        const auto expression = item.value("expression").toMap();
        if (expression.isEmpty()) continue;
        result.append(SavedFilter{item.value("id").toString(), item.value("name").toString(),
                                  expression, item.value("removeEmpty").toBool(), item.value("keepOnly").toBool(),
                                  item.value("followIgnore").toBool()});
    }
    return result;
}

bool filterMatches(const QVariantMap& expression, const ArchiveEntry& item) {
    if (!expression.contains("group")) return ruleMatches(expression, item);
    const auto rules = expression.value("items").toList();
    if (rules.isEmpty()) return false;
    const auto matches = [&](const auto& ruleValue) { return filterMatches(ruleValue.toMap(), item); };
    switch (expression.value("group").toInt()) {
    case Any: return std::ranges::any_of(rules, matches);
    case None: return std::ranges::none_of(rules, matches);
    default: return std::ranges::all_of(rules, matches);
    }
}

bool filterMatchesPath(const QVariantMap& expression, const ArchiveEntry& item) {
    if (filterMatches(expression, item)) return true;
    for (auto directory = item.parentPath(); !directory.empty();) {
        ArchiveEntry parent;
        parent.path = directory;
        parent.isDirectory = true;
        if (filterMatches(expression, parent)) return true;
        directory = parent.parentPath();
    }
    return false;
}

int presetFilterIndex(const QString& kind, const Preset& preset) {
    const auto filters = archiveFilters();
    const auto id = presetPreference(kind, "filter-id", {}, preset.id);
    if (!id.toString().isEmpty()) {
        const auto found = std::ranges::find(filters, id.toString(), &SavedFilter::id);
        return found == filters.end() ? 0 : int(found - filters.begin()) + 1;
    }
    const QString key = kind == "save" ? "filter" : "leave-out";
    // Presets stored from a dialog record an empty filter-id when no filter was chosen.
    const auto fallback = id.isValid() ? QVariant(0) : presetDefault(kind, preset.templateIndex, key);
    return std::clamp(presetPreference(kind, key, fallback, preset.id).toInt(), 0, int(filters.size()));
}

void applySaveFilter(const SavedFilter& filter, AddOptions& options, ArchiveLayout& layout) {
    layout.pruneEmptyFolders = filter.removeEmpty;
    layout.respectGitIgnore |= filter.followIgnore;
    if (filter.keepOnly) {
        layout.keepEntry = [expression = filter.expression](const ArchiveEntry& item) {
            return filterMatchesPath(expression, item);
        };
    } else {
        options.includeEntry = [expression = filter.expression](const ArchiveEntry& item) {
            return !filterMatches(expression, item);
        };
    }
}

void applyExtractFilter(const SavedFilter& filter, const QString& wildcard, ExtractOptions& options) {
    if (wildcard.isEmpty() && filter.expression.isEmpty()) return;
    const auto pattern = wildcardPattern(wildcard, Qt::CaseInsensitive);
    options.skipEmptyDirectories |= filter.removeEmpty;
    options.includeEntry = [pattern, wildcard, filter](const ArchiveEntry& entry) {
        if (!filter.expression.isEmpty() && filterMatchesPath(filter.expression, entry) != filter.keepOnly) return false;
        if (wildcard.isEmpty()) return true;
        const auto path = QString::fromStdString(entry.path);
        return !pattern.match(path).hasMatch() && std::ranges::none_of(path.split('/'), [&](const auto& component) {
            return pattern.match(component).hasMatch();
        });
    };
}

QStringList extractionRoots(const std::vector<ArchiveEntry>& entries, const ExtractOptions& options, int limit) {
    QStringList roots;
    QSet<QString> seen;
    for (const auto& entry : entries) {
        if (limit > 0 && roots.size() >= limit) break;
        if (!options.onlyPaths.empty() && !std::ranges::any_of(options.onlyPaths, [&](const auto& path) {
            return entry.path == path || entry.path.starts_with(path + '/');
        })) continue;
        if (options.includeEntry && !options.includeEntry(entry)) continue;
        if (entry.isDirectory && !options.keepDirectoryStructure) continue;
        const auto path = QString::fromStdString(options.renameEntry ? options.renameEntry(entry.path) : entry.path);
        const auto root = options.keepDirectoryStructure ? path.section('/', 0, 0) : QFileInfo(path).fileName();
        if (seen.contains(root)) continue;
        seen.insert(root);
        roots << root;
    }
    return roots;
}

QString suggestedArchiveName(const QString& input) {
    const QFileInfo file(QDir::cleanPath(input)); // A slash at the end would hide the name of a folder
    // A folder has no extension, even when its name contains a dot.
    auto name = !file.isDir() && preference("prefs-advanced", "drop-the-extension", true).toBool()
        ? file.completeBaseName() : file.fileName();
    if (preference("prefs-advanced", "drop-numbers-at-the-end-of-names", false).toBool()) {
        static const QRegularExpression number(QStringLiteral(R"([\s_-]*(?:\(\d+\)|\d+)(?=(?:\.[^.\s]*)?$))"));
        const auto shorter = QString(name).remove(number);
        if (!shorter.isEmpty() && !shorter.startsWith('.')) name = shorter;
    }
    if (name.isEmpty()) name = file.fileName();
    return name.isEmpty() ? QStringLiteral("Archive") : name; // A whole disk has no name here
}

bool opensAsArchive(const QString& path) {
    static const QRegularExpression separators(QStringLiteral("[,;\\s]+"));
    auto excluded = preference("prefs-archive-types", "never-treat-these-as-archives",
                               "docx, xlsx, pptx, pages, numbers, key, pdf").toString().toLower().split(separators, Qt::SkipEmptyParts);
    for (auto& extension : excluded) if (extension.startsWith('.')) extension.remove(0, 1);
    return !excluded.contains(QFileInfo(path).suffix().toLower());
}

int zipTextEncoding(int chosen) {
    if (chosen > 0) return chosen;
    // The first choice is the ZIP standard, which is also what automatic detection falls back to.
    const auto fallback = preference("prefs-advanced", "old-zip-text", 0).toInt();
    return fallback == 1 || fallback == 2 ? fallback + 1 : 0;
}

QString extraFolderName(int mode, const QString& archivePath, const std::vector<ArchiveEntry>& entries,
                        const ExtractOptions& options) {
    if (mode <= 0) return {};
    if (mode == 1 && extractionRoots(entries, options, 2).size() <= 1) return {};
    const QFileInfo archive(archivePath);
    const auto base = archive.completeBaseName();
    return base.isEmpty() || base == "." || base == ".." ? archive.fileName() + ".contents" : base;
}

void convertMenuSettings() {
    QSettings settings;
    const auto oldClutterKey = QStringLiteral("preferences/prefs-general/mac-only-files-when-adding");
    const auto newClutterKey = QStringLiteral("preferences/prefs-general/system-clutter-files-when-adding");
    if (settings.contains(oldClutterKey)) {
        if (!settings.contains(newClutterKey)) settings.setValue(newClutterKey, settings.value(oldClutterKey));
        settings.remove(oldClutterKey);
    }
    for (const auto& key : settings.allKeys()) {
        static const QString oldSuffix = QStringLiteral("remove-mac-only-files");
        if (!key.startsWith("preferences/prefs-save-presets/") || !key.endsWith("/" + oldSuffix)) continue;
        const auto replacement = key.left(key.size() - oldSuffix.size()) + QStringLiteral("remove-system-clutter-files");
        if (!settings.contains(replacement)) settings.setValue(replacement, settings.value(key));
        settings.remove(key);
    }
    if (!settings.value("welcomeShown", false).toBool()) {
        // New installations start with the short menus.
        for (const auto* page : {"prefs-finder", "prefs-explorer"}) {
            const auto key = QStringLiteral("preferences/%1/right-click-menu").arg(page);
            if (!settings.contains(key)) settings.setValue(key, 1);
        }
    }
    settings.beginGroup("preferences");
    const auto on = [&](const char* key, bool fallback) { return settings.value(QLatin1String(key), fallback).toBool(); };
    const auto convert = [&](const QString& page, std::initializer_list<const char*> old, int level) {
        const auto key = page + QStringLiteral("/right-click-menu");
        const bool used = std::any_of(old.begin(), old.end(), [&](const char* name) {
            return settings.contains(page + '/' + QLatin1String(name));
        });
        if (used && !settings.contains(key)) settings.setValue(key, level);
        for (const auto* name : old) settings.remove(page + '/' + QLatin1String(name));
    };
    convert("prefs-finder", {"menu-when-i-right-click", "only-the-default-action", "extra-actions-open-test-collect-checksums",
                             "always-list-both-kinds-of-preset", "only-work-in-these-folders", "folders"},
            !on("prefs-finder/menu-when-i-right-click", true) ? 0 : on("prefs-finder/only-the-default-action", false) ? 1 : 2);
    convert("prefs-explorer", {"show-presets", "show-extra-actions"},
            on("prefs-explorer/show-presets", true) || on("prefs-explorer/show-extra-actions", true) ? 2 : 1);
}

void publishPresets() {
    QSettings settings;
    for (const auto* kind : {"save", "extract"}) {
        QStringList lines;
        for (const auto& preset : presets(kind)) lines << preset.id + '|' + preset.name;
        const auto key = QStringLiteral("extensions/%1-presets").arg(kind);
        if (settings.value(key).toStringList() != lines) settings.setValue(key, lines);
    }
#ifdef Q_OS_LINUX
    // Nautilus and future file-manager extensions read this small state file instead of
    // trying to parse QSettings' INI encoding. It sits next to BitSquash.conf
    // ($XDG_CONFIG_HOME/BitSquash/nautilus.json); tests redirect QSettings to a temp folder.
    const auto settingsFile = QFileInfo(settings.fileName());
    const auto folder = settingsFile.absolutePath();
    if (!QDir().mkpath(folder)) return;
    const auto presetArray = [](const QString& kind) {
        QJsonArray result;
        for (const auto& preset : presets(kind)) {
            result.append(QJsonObject{{"id", preset.id}, {"name", preset.name}});
        }
        return result;
    };
    const auto guiInBuild = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("bitsquash-gui"));
    const auto gui = QFileInfo(guiInBuild).isExecutable() ? guiInBuild : QStringLiteral("bitsquash-gui");
    const auto neverTreat = preference("prefs-archive-types", "never-treat-these-as-archives",
                                       QStringLiteral("docx, xlsx, pptx, pages, numbers, key, pdf"))
                                .toString()
                                .split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    QJsonArray neverTreatArray;
    for (const auto& item : neverTreat) neverTreatArray.append(item.trimmed().toLower());
    const QJsonObject state{
        {"version", 1},
        {"menuLevel", preference("prefs-finder", "right-click-menu", 1).toInt()},
        {"savePresets", presetArray("save")},
        {"extractPresets", presetArray("extract")},
        {"gui", gui},
        {"neverTreatAsArchives", neverTreatArray},
        {"archiveExtensions", QJsonArray{
            "zip", "zipx", "7z", "rar", "tar", "gz", "tgz", "bz2", "tbz", "tbz2", "xz", "txz",
            "zst", "tzst", "br", "tbr", "cpio", "cpgz", "xar", "iso", "cab", "lha", "lzh",
            "lzma", "deb", "rpm", "epub", "jar", "war", "ear", "cbz", "cbr", "001",
            "sit", "sitx", "arj", "chm", "pkg"}},
        {"archiveMimeTypes", QJsonArray{
            "application/zip", "application/x-zip-compressed", "application/x-7z-compressed",
            "application/x-rar", "application/vnd.rar", "application/x-rar-compressed",
            "application/x-tar", "application/x-gtar", "application/gzip", "application/x-gzip",
            "application/x-compressed-tar", "application/x-bzip", "application/x-bzip2",
            "application/x-xz", "application/x-lzma", "application/zstd", "application/x-zstd",
            "application/x-compress", "application/x-cpio", "application/x-xar",
            "application/x-iso9660-image", "application/x-cd-image", "application/vnd.ms-cab-compressed",
            "application/x-deb", "application/vnd.debian.binary-package", "application/x-rpm",
            "application/epub+zip", "application/java-archive", "application/x-java-archive",
            "application/vnd.comicbook+zip", "application/vnd.comicbook-rar",
            "application/x-cbz", "application/x-cbr"}}
    };
    QSaveFile file(QDir(folder).filePath(QStringLiteral("nautilus.json")));
    const auto content = QJsonDocument(state).toJson(QJsonDocument::Indented);
    if (file.open(QIODevice::WriteOnly) && file.write(content) == content.size()) file.commit();
    publishKdeServiceMenus(state);
#endif
}

} // namespace bs
