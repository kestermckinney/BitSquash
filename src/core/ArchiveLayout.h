#pragma once

#include "ArchiveNames.h"
#include "engine/ArchiveVolumes.h"
#include "engine/ZipArchive.h"

#include <optional>

namespace bs {

struct ArchiveLayout {
    ArchiveRename rename = ArchiveRename::Keep;
    bool omitRoot = false;
    bool respectGitIgnore = false;
    bool pruneEmptyFolders = false;
    bool dateFromNewestFile = false;
    std::function<bool(const ArchiveEntry&)> keepEntry;

    bool needsPreparation() const {
        return rename != ArchiveRename::Keep || omitRoot || respectGitIgnore ||
               pruneEmptyFolders || dateFromNewestFile || keepEntry;
    }
};

struct PreparedArchiveSources {
    std::shared_ptr<TemporaryFolder> temporary;
    std::filesystem::path root;
    std::vector<std::filesystem::path> inputs;
    std::optional<std::filesystem::file_time_type> newestFile;
};

Result<PreparedArchiveSources> prepareArchiveSources(
    const std::filesystem::path& output, const std::vector<std::filesystem::path>& inputs,
    const AddOptions& options, const ArchiveLayout& layout);

} // namespace bs
