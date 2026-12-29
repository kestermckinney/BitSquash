#pragma once

#include "core/PresetRules.h"

#include <optional>
#include <vector>

class QWidget;

namespace bs {

void manageArchiveFilters(QWidget* parent);
std::optional<SavedFilter> chooseDeleteFilter(QWidget* parent, const std::vector<ArchiveEntry>& entries);

} // namespace bs
