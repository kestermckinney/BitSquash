#pragma once

#include "engine/ArchiveReader.h"

#include <optional>
#include <string>

namespace bs::preview {

// Builds the JSON listing of an archive for the preview helper and Quick Look extension.
std::optional<std::string> listingJson(ArchiveReader& archive, bool includeHidden, bool openPackages);

} // namespace bs::preview
