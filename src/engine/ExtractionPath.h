#pragma once

#include "ZipArchive.h"

#include <chrono>
#include <filesystem>
#include <optional>

namespace bs {

inline Result<std::optional<std::filesystem::path>> extractionPath(
    const std::filesystem::path& root, const std::filesystem::path& relative,
    const ArchiveEntry& entry, const ExtractOptions& options) {
    namespace fs = std::filesystem;
    std::error_code error;
    auto target = root;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        target /= *part;
        const auto type = fs::symlink_status(target, error).type();
        if (error == std::errc::no_such_file_or_directory) error.clear();
        if (error) return Error{1, "Cannot check destination: " + target.string()};
        const bool replacesLink = entry.isSymlink && std::next(part) == relative.end();
        if (type == fs::file_type::symlink && !replacesLink) return Error{1, "Destination contains a symbolic link: " + target.string()};
    }

    if (entry.isDirectory) return std::optional{target};
    const auto type = fs::symlink_status(target, error).type();
    if (type == fs::file_type::not_found) return std::optional{target};
    if (error) return Error{1, "Cannot check destination: " + target.string()};
    if (type != fs::file_type::regular && type != fs::file_type::symlink) return Error{1, "Destination is not a regular file: " + target.string()};
    const auto found = options.fileConflictOverrides.find(entry.path);
    const auto rule = found != options.fileConflictOverrides.end() ? found->second : options.fileConflict;
    if (rule == FileConflictRule::Replace || (rule == FileConflictRule::Default && options.overwrite)) {
        return std::optional{target};
    }
    if (rule == FileConflictRule::KeepNewer && entry.modified > 0 && type == fs::file_type::regular) {
        const auto existing = fs::last_write_time(target, error);
        if (error) return Error{1, "Cannot read modification time: " + target.string()};
        const auto entryDate = std::chrono::sys_seconds(std::chrono::seconds(entry.modified));
        if (entryDate > fs::file_time_type::clock::to_sys(existing)) return std::optional{target};
    }
    if (rule != FileConflictRule::KeepBoth) return std::optional<fs::path>();

    for (unsigned index = 2; index < 100000; ++index) {
        const auto name = target.stem().string() + " (" + std::to_string(index) + ")" + target.extension().string();
        const auto candidate = target.parent_path() / name;
        if (fs::symlink_status(candidate, error).type() == fs::file_type::not_found) return std::optional{candidate};
        if (error) return Error{1, "Cannot check destination: " + candidate.string()};
    }
    return Error{1, "Cannot find an unused name for: " + target.string()};
}

} // namespace bs
