#pragma once

#include <QString>
#include "engine/ArchiveEntry.h"
#include <functional>
#include <vector>

namespace bs {

enum class ArchiveRename { Keep, WindowsSafe, SpacesToUnderscores, UnderscoresToSpaces, UnderscoresAndDotsToSpaces };

std::function<std::string(const std::string&)> archivePathMapping(
    const std::vector<ArchiveEntry>& entries, int encoding, ArchiveRename mode);

QString renameArchivePath(const QString& path, ArchiveRename mode);

} // namespace bs
