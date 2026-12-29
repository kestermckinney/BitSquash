#include "ArchiveEntry.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>

namespace bs {

std::string ArchiveEntry::name() const {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string ArchiveEntry::parentPath() const {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

bool ArchiveEntry::isHidden() const {
    const auto n = name();
    return !n.empty() && n[0] == '.';
}

bool isPackageName(const std::string& name) {
    static constexpr std::array<std::string_view, 13> extensions{"app", "bundle", "framework", "plugin", "kext", "appex",
        "xpc", "rtfd", "pages", "numbers", "key", "xcodeproj", "photoslibrary"};
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return false;
    auto extension = name.substr(dot + 1);
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
    return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
}

std::string enclosingPackage(const std::string& path) {
    for (std::size_t start = 0; start < path.size();) {
        const auto end = std::min(path.find('/', start), path.size());
        if (isPackageName(path.substr(start, end - start))) return path.substr(0, end);
        start = end + 1;
    }
    return {};
}

} // namespace bs
