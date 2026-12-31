#pragma once

#include <cstdint>
#include <string>

namespace bs {

// One entry inside an archive. Paths are normalized UTF-8 with '/' separators,
// no leading slash and no trailing slash for directories.
struct ArchiveEntry {
    std::string path;
    std::uint64_t size = 0;           // uncompressed size in bytes
    std::uint64_t compressedSize = 0; // compressed size in bytes
    std::int64_t modified = 0;        // Unix epoch seconds (UTC)
    std::uint32_t crc = 0;
    std::uint32_t mode = 0;           // Unix permission bits, 0 when unknown
    bool isDirectory = false;
    bool isSymlink = false;
    bool isReparsePoint = false; // Stored on Windows. The contents tell a link from a normal file.
    bool isEncrypted = false;
    bool hasComment = false;
    std::uint64_t index = 0;          // Position in a ZIP directory. Names can repeat.
    std::string comment;
    std::string legacyNameBytes;

    std::string name() const;
    std::string parentPath() const;
    bool isHidden() const;
};

// True for folders that Finder shows as one item, such as apps.
bool isPackageName(const std::string& name);
// The outermost package that contains the entry or is the entry itself, or an empty string.
std::string enclosingPackage(const std::string& path);

} // namespace bs
