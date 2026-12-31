#pragma once

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <fcntl.h>

#ifdef _WIN32
#include <algorithm>
#include <climits>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#endif

#include <filesystem>
#include <string>

namespace bs::native {

inline auto systemTime(std::filesystem::file_time_type time) {
#ifdef _WIN32
    return std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    return std::filesystem::file_time_type::clock::to_sys(time);
#endif
}

inline auto fileTime(std::chrono::sys_seconds time) {
#ifdef _WIN32
    return std::chrono::clock_cast<std::chrono::file_clock>(time);
#else
    return std::filesystem::file_time_type::clock::from_sys(time);
#endif
}

inline std::string pathUtf8(const std::filesystem::path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

// Windows has separate links for files and folders, and only follows targets with backslashes.
inline void createLink(std::filesystem::path target, const std::filesystem::path& link, std::error_code& error) {
#ifdef _WIN32
    target.make_preferred();
    std::error_code ignored;
    if (std::filesystem::is_directory(link.parent_path() / target, ignored)) {
        std::filesystem::create_directory_symlink(target, link, error);
        return;
    }
#endif
    std::filesystem::create_symlink(target, link, error);
}

// Copies a link that 7-Zip will store. On Windows it keeps no target for a folder link,
// so every link becomes a file link. Extraction picks the right kind again.
inline void copyLinkForSevenZip(const std::filesystem::path& source, const std::filesystem::path& link) {
#ifdef _WIN32
    std::filesystem::create_symlink(std::filesystem::read_symlink(source), link);
#else
    std::filesystem::copy_symlink(source, link);
#endif
}

#ifdef _WIN32
inline int processId() { return _getpid(); }
inline int closeFile(int descriptor) { return _close(descriptor); }
inline int exclusiveFile(const std::filesystem::path& path, unsigned) {
    return _wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                  _S_IREAD | _S_IWRITE);
}
inline int writeFile(int descriptor, const void* bytes, std::size_t size) {
    return _write(descriptor, bytes, static_cast<unsigned>(std::min<std::size_t>(size, INT_MAX)));
}
inline int resizeFile(int descriptor, std::uint64_t size) {
    const int result = _chsize_s(descriptor, size);
    if (result) errno = result;
    return result;
}
#else
inline int processId() { return getpid(); }
inline int closeFile(int descriptor) { return close(descriptor); }
inline int exclusiveFile(const std::filesystem::path& path, unsigned mode) {
    return open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
}
inline auto writeFile(int descriptor, const void* bytes, std::size_t size) {
    return write(descriptor, bytes, size);
}
inline int resizeFile(int descriptor, std::uint64_t size) {
    return ftruncate(descriptor, static_cast<off_t>(size));
}
#endif

} // namespace bs::native
