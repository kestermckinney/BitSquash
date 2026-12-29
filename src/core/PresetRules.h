#pragma once

#include "ArchiveLayout.h"
#include "Presets.h"

#include <QList>
#include <QVariant>

#include <vector>

namespace bs {

struct SavedFilter {
    QString id;
    QString name;
    QVariantMap expression;
    bool removeEmpty = false;
    bool keepOnly = false;
    bool followIgnore = false;
};

QList<SavedFilter> archiveFilters();
bool filterMatches(const QVariantMap& expression, const ArchiveEntry& item);
bool filterMatchesPath(const QVariantMap& expression, const ArchiveEntry& item);
namespace filter_rules {

enum Field { Name, Path, Kind, Size, Modified };
enum Compare { Equal, Differs, Contains, Starts, Ends, Wildcard, Regex, Less, More, AtMost, AtLeast, Within };
enum Group { All, Any, None };

QVariantMap rule(Field field, Compare type, const QString& value);
QVariantMap group(Group type, QVariantList items);
bool validExpression(const QVariantMap& expression);
inline const auto settingsKey = QStringLiteral("archiveFilters");

} // namespace filter_rules

// The filter a preset uses, as a position in archiveFilters() plus one. Zero means no filter.
int presetFilterIndex(const QString& kind, const Preset& preset);

void applySaveFilter(const SavedFilter& filter, AddOptions& options, ArchiveLayout& layout);
void applyExtractFilter(const SavedFilter& filter, const QString& wildcard, ExtractOptions& options);

// Names of the top-level items that an extraction creates. A limit above zero stops early.
QStringList extractionRoots(const std::vector<ArchiveEntry>& entries, const ExtractOptions& options, int limit = 0);

// Archive name suggested for one input, following the naming settings.
QString suggestedArchiveName(const QString& input);
// False for types that the settings say are never archives, such as docx.
bool opensAsArchive(const QString& path);
// Encoding for old ZIP names when the user did not choose one.
int zipTextEncoding(int chosen);

// Name of the additional folder for an extraction, or an empty string when none is needed.
// mode: 0 never, 1 when there is more than one top-level item, 2 always.
QString extraFolderName(int mode, const QString& archivePath, const std::vector<ArchiveEntry>& entries,
                        const ExtractOptions& options);

} // namespace bs
