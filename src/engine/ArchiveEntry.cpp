#include "ArchiveEntry.h"

#include <algorithm>

namespace bs {

std::string ArchiveEntry::name() const {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string ArchiveEntry::parentPath() const {
    if (isDirectory) return path;
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

bool ArchiveEntry::isHidden() const {
    const auto n = name();
    return !n.empty() && n[0] == '.';
}

} // namespace bs
