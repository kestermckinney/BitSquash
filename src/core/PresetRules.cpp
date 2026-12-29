#include "PresetRules.h"

#include <QDateTime>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>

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
    case Wildcard: return QRegularExpression::fromWildcard(expected, casing,
        QRegularExpression::NonPathWildcardConversion).match(text).hasMatch();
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
    QList<SavedFilter> result{
        {"builtin-mac", QObject::tr("Mac clutter"), group(Any, {rule(Name, Equal, ".DS_Store"),
            rule(Path, Wildcard, "*__MACOSX/*"), rule(Name, Equal, "__MACOSX"), rule(Name, Starts, "._")})},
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
    const auto pattern = QRegularExpression::fromWildcard(wildcard, Qt::CaseInsensitive,
                                                          QRegularExpression::NonPathWildcardConversion);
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

QString extraFolderName(int mode, const QString& archivePath, const std::vector<ArchiveEntry>& entries,
                        const ExtractOptions& options) {
    if (mode <= 0) return {};
    QSet<QString> roots;
    for (const auto& entry : entries) {
        if (mode == 2 || roots.size() > 1) break;
        if (!options.onlyPaths.empty() && !std::ranges::any_of(options.onlyPaths, [&](const auto& path) {
            return entry.path == path || entry.path.starts_with(path + '/');
        })) continue;
        if (options.includeEntry && !options.includeEntry(entry)) continue;
        if (entry.isDirectory && !options.keepDirectoryStructure) continue;
        const auto path = QString::fromStdString(options.renameEntry ? options.renameEntry(entry.path) : entry.path);
        roots.insert(options.keepDirectoryStructure ? path.section('/', 0, 0) : QFileInfo(path).fileName());
    }
    if (mode == 1 && roots.size() <= 1) return {};
    const QFileInfo archive(archivePath);
    const auto base = archive.completeBaseName();
    return base.isEmpty() || base == "." || base == ".." ? archive.fileName() + ".contents" : base;
}

} // namespace bs
