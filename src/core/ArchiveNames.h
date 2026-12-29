#pragma once

#include <QString>

namespace bs {

enum class ArchiveRename { Keep, WindowsSafe, SpacesToUnderscores, UnderscoresToSpaces, UnderscoresAndDotsToSpaces };

QString renameArchivePath(const QString& path, ArchiveRename mode);

} // namespace bs
