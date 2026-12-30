#pragma once

#include "NativeFile.h"
#include "ZipArchive.h"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <filesystem>
#include <optional>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwctype>
#endif

namespace bs {

inline Result<std::optional<std::filesystem::path>> extractionPath(
    const std::filesystem::path& root, const std::filesystem::path& relative,
    const ArchiveEntry& entry, const ExtractOptions& options) {
    namespace fs = std::filesystem;
#ifdef _WIN32
    if (relative.has_root_path()) return Error{1, "Archive destination must be relative"};
    for (const auto& component : relative) {
        const auto& name = component.native();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
            name.find_first_of(L"<>:\"|?*") != std::wstring::npos ||
            std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; })) {
            return Error{1, "Invalid Windows archive destination"};
        }
        auto device = name.substr(0, name.find(L'.'));
        while (!device.empty() && device.back() == L' ') device.pop_back();
        for (auto& character : device) character = static_cast<wchar_t>(std::towupper(character));
        if (device == L"CON" || device == L"PRN" || device == L"AUX" || device == L"NUL" ||
            device == L"CONIN$" || device == L"CONOUT$" ||
            (device.size() == 4 && (device.starts_with(L"COM") || device.starts_with(L"LPT")) &&
             std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(device.back()) != std::wstring_view::npos)) {
            return Error{1, "Reserved Windows archive destination"};
        }
    }
#endif
    std::error_code error;
    auto target = root;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        target /= *part;
        const auto type = fs::symlink_status(target, error).type();
        if (error == std::errc::no_such_file_or_directory) error.clear();
        if (error) return Error{1, "Cannot check destination: " + native::pathUtf8(target)};
        const bool replacesLink = entry.isSymlink && std::next(part) == relative.end();
#ifdef _WIN32
        WIN32_FIND_DATAW information{};
        const HANDLE found = FindFirstFileW(target.c_str(), &information);
        if (found != INVALID_HANDLE_VALUE) FindClose(found);
        const bool reparse = found != INVALID_HANDLE_VALUE &&
                             (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        const bool replaceable = replacesLink && information.dwReserved0 == IO_REPARSE_TAG_SYMLINK;
        if (reparse && !replaceable) {
            return Error{1, "Destination contains a reparse point: " + native::pathUtf8(target)};
        }
#endif
        if (type == fs::file_type::symlink && !replacesLink) return Error{1, "Destination contains a symbolic link: " + native::pathUtf8(target)};
    }

    if (entry.isDirectory) return std::optional{target};
    const auto type = fs::symlink_status(target, error).type();
    if (type == fs::file_type::not_found) return std::optional{target};
    if (error) return Error{1, "Cannot check destination: " + native::pathUtf8(target)};
    if (type != fs::file_type::regular && type != fs::file_type::symlink) return Error{1, "Destination is not a regular file: " + native::pathUtf8(target)};
    const auto found = options.fileConflictOverrides.find(entry.path);
    const auto rule = found != options.fileConflictOverrides.end() ? found->second : options.fileConflict;
    if (rule == FileConflictRule::Replace || (rule == FileConflictRule::Default && options.overwrite)) {
        return std::optional{target};
    }
    if (rule == FileConflictRule::KeepNewer && entry.modified > 0 && type == fs::file_type::regular) {
        const auto existing = fs::last_write_time(target, error);
        if (error) return Error{1, "Cannot read modification time: " + native::pathUtf8(target)};
        const auto entryDate = std::chrono::sys_seconds(std::chrono::seconds(entry.modified));
        if (entryDate > native::systemTime(existing)) return std::optional{target};
    }
    if (rule != FileConflictRule::KeepBoth) return std::optional<fs::path>();

    for (unsigned index = 2; index < 100000; ++index) {
        const auto name = native::pathUtf8(target.stem()) + " (" + std::to_string(index) + ")" + native::pathUtf8(target.extension());
        const auto candidate = target.parent_path() / fs::u8path(name);
        if (fs::symlink_status(candidate, error).type() == fs::file_type::not_found) return std::optional{candidate};
        if (error) return Error{1, "Cannot check destination: " + native::pathUtf8(candidate)};
    }
    return Error{1, "Cannot find an unused name for: " + native::pathUtf8(target)};
}

} // namespace bs
