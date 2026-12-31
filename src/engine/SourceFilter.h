#pragma once

#include "NativeFile.h"
#include "ExtractionWriter.h"
#include "ZipArchive.h"

#include <chrono>
#include <filesystem>

namespace bs {

inline bool includeSource(const AddOptions& options, const std::filesystem::path& source, const std::string& name) {
    if (isZoneIdentifier(source)) return false;
    if (options.removeSystemClutter && isSystemMetadata(source)) return false;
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
            native::systemTime(modified).time_since_epoch()).count();
    }
    return options.includeEntry(info);
}

enum class SourceLink { None, Keep, Follow, Skip };

// Links inside the input stay links. Other links to files are stored as file contents,
// and other folder links are left out. A link chosen as an input is followed.
inline SourceLink sourceLink(const std::filesystem::path& source, const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    if (!fs::is_symlink(fs::symlink_status(source))) return SourceLink::None;
    if (source == root) return SourceLink::Follow;
    if (isContainedLink(source.lexically_relative(root), native::pathUtf8(fs::read_symlink(source)))) return SourceLink::Keep;
    std::error_code error;
    return fs::is_regular_file(source, error) ? SourceLink::Follow : SourceLink::Skip;
}

} // namespace bs
