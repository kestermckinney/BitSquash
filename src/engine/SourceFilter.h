#pragma once

#include "ZipArchive.h"

#include <chrono>
#include <filesystem>

namespace bs {

inline bool includeSource(const AddOptions& options, const std::filesystem::path& source, const std::string& name) {
    if (options.removeMacFiles && isMacMetadata(source)) return false;
    if (!options.includeEntry) return true;
    namespace fs = std::filesystem;
    ArchiveEntry info;
    info.path = name;
    std::error_code error;
    info.isDirectory = fs::is_directory(source, error);
    if (!info.isDirectory) {
        const auto size = fs::file_size(source, error);
        if (!error) info.size = size;
    }
    const auto modified = fs::last_write_time(source, error);
    if (!error) {
        info.modified = std::chrono::duration_cast<std::chrono::seconds>(
            fs::file_time_type::clock::to_sys(modified).time_since_epoch()).count();
    }
    return options.includeEntry(info);
}

} // namespace bs
