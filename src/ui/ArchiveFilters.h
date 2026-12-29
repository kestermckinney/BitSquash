#pragma once

#include "engine/ArchiveEntry.h"

#include <QList>
#include <QVariant>
#include <optional>
#include <vector>

class QWidget;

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
void manageArchiveFilters(QWidget* parent);
std::optional<SavedFilter> chooseDeleteFilter(QWidget* parent, const std::vector<ArchiveEntry>& entries);

} // namespace bs
