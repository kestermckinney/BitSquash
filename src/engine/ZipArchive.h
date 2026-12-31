#pragma once

#include "ArchiveEntry.h"
#include "NativeFile.h"
#include "Result.h"

#include <cstdint>
#include <functional>
#include <filesystem>
#include <memory>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace bs {

using ProgressCallback = std::function<void(std::uint64_t current, std::uint64_t total)>;

enum class FileConflictRule { Default, Replace, Skip, KeepNewer, KeepBoth };

struct ExtractOptions {
    // If non-empty, only these entry paths are extracted. Otherwise all entries.
    std::vector<std::string> onlyPaths;
    bool overwrite = true;
    bool keepDirectoryStructure = true;
    bool skipEmptyDirectories = false;
    std::string password;
    ProgressCallback progress;
    std::function<bool()> shouldCancel;
    std::function<bool(const ArchiveEntry&)> includeEntry;
    std::function<std::string(const std::string&)> renameEntry;
    FileConflictRule fileConflict = FileConflictRule::Default;
    std::map<std::string, FileConflictRule> fileConflictOverrides;
    std::vector<std::string> replaceFolders;
    std::string quarantine;     // macOS quarantine value for everything that is extracted
    bool quarantineApps = true; // False leaves .app bundles unmarked
    // Final entry names when renameEntry points into a staging folder.
    std::function<std::string(const std::string&)> publishedName;
};

struct AddOptions {
    int compressionLevel = -1; // -1 = library default, 0 = store, 1..9
    bool includeHidden = false;
    std::filesystem::path excludedOutput;
    std::filesystem::path linkRoot; // Folder that stored links may point into. Empty means each input.
    std::string password; // non-empty encrypts new files (AES-256)
    bool removeSystemClutter = false;
    bool requireNew = false;
    std::string archiveComment;
    std::string extraParameters;
    int threads = 0; // 0 lets the compression library decide
    std::uint64_t splitBytes = 0;
    std::function<bool(const ArchiveEntry&)> includeEntry;
    std::function<bool()> shouldCancel;
};

inline bool asciiEqualsIgnoreCase(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        auto a = left[i];
        auto b = right[i];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = char(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline bool isMacMetadataName(std::string_view name) {
    return name == "__MACOSX" || name == ".DS_Store" || name.starts_with("._") ||
        name == ".Spotlight-V100" || name == ".fseventsd" || name == ".Trashes" ||
        name == ".TemporaryItems" || name == ".DocumentRevisions-V100" ||
        name == ".AppleDouble" || name == ".AppleDB" || name == ".LSOverride";
}

inline bool isWindowsMetadataName(std::string_view name) {
    return asciiEqualsIgnoreCase(name, "Thumbs.db") ||
        asciiEqualsIgnoreCase(name, "ehthumbs.db") ||
        asciiEqualsIgnoreCase(name, "ehthumbs_vista.db") ||
        asciiEqualsIgnoreCase(name, "desktop.ini") ||
        asciiEqualsIgnoreCase(name, "$RECYCLE.BIN") ||
        asciiEqualsIgnoreCase(name, "System Volume Information") ||
        asciiEqualsIgnoreCase(name, "pagefile.sys") ||
        asciiEqualsIgnoreCase(name, "hiberfil.sys") ||
        asciiEqualsIgnoreCase(name, "swapfile.sys") ||
        asciiEqualsIgnoreCase(name, "IconCache.db") ||
        asciiEqualsIgnoreCase(name, "WPSettings.dat") ||
        asciiEqualsIgnoreCase(name, "IndexerVolumeGuid") ||
        name.starts_with("~$");
}

inline bool isLinuxMetadataName(std::string_view name) {
    return name == ".directory" || name == "lost+found" ||
        name == "aquota.user" || name == "aquota.group" || name == ".thumbnails" ||
        name == ".Trash" || name.starts_with(".Trash-") || name.starts_with(".nfs") ||
        name.starts_with(".fuse_hidden") || name.starts_with(".smbdelete") ||
        (name.starts_with(".~lock.") && name.ends_with("#"));
}

inline bool isSystemMetadataName(std::string_view name) {
    return isMacMetadataName(name) || isWindowsMetadataName(name) || isLinuxMetadataName(name);
}

inline bool isSystemMetadata(const std::filesystem::path& path) {
    return isSystemMetadataName(native::pathUtf8(path.filename()));
}

// Any path component, for cleaning an archive whose folder entries may be missing.
inline bool isSystemMetadataPath(std::string_view path) {
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find_first_of("/\\", start);
        if (end == std::string_view::npos) end = path.size();
        if (isSystemMetadataName(path.substr(start, end - start))) return true;
        if (end == path.size()) break;
        start = end + 1;
    }
    return false;
}

// Windows stores "downloaded from the internet" in a file alternate stream named
// Zone.Identifier. Some archivers show that stream as a separate entry with a colon.
inline bool isZoneIdentifierName(std::string_view name) {
    static constexpr std::string_view marker = ":zone.identifier";
    static constexpr std::string_view dataType = ":$data";
    if (name.size() < marker.size()) return false;
    for (std::size_t i = 0; i + marker.size() <= name.size(); ++i) {
        if (!asciiEqualsIgnoreCase(name.substr(i, marker.size()), marker)) continue;
        const auto rest = name.substr(i + marker.size());
        return rest.empty() || asciiEqualsIgnoreCase(rest, dataType);
    }
    return false;
}

inline bool isZoneIdentifier(const std::filesystem::path& path) {
    return isZoneIdentifierName(native::pathUtf8(path.filename()));
}

inline bool isZoneIdentifierPath(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return isZoneIdentifierName(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

struct ArchiveStats {
    std::uint64_t entryCount = 0;
    std::uint64_t fileCount = 0;
    std::uint64_t folderCount = 0;
    std::uint64_t totalSize = 0;
    std::uint64_t totalPacked = 0;
};

// Thin RAII wrapper around libzip. No Qt types are allowed in the engine so it
// can be reused by the CLI and, later, by platform extensions.
class ZipArchive {
public:
    ZipArchive();
    ~ZipArchive();
    ZipArchive(ZipArchive&& other) noexcept;
    ZipArchive& operator=(ZipArchive&& other) noexcept;
    ZipArchive(const ZipArchive&) = delete;
    ZipArchive& operator=(const ZipArchive&) = delete;

    static Result<ZipArchive> open(const std::string& path);
    static Result<ZipArchive> openWritable(const std::string& path);
    static Result<ZipArchive> create(const std::string& path);

    bool isOpen() const;
    bool isReadOnly() const;
    std::string path() const;

    // Commits pending changes to disk (zip_close). Required after create()/add*()/remove*().
    Status save(ProgressCallback progress = {}, std::function<bool()> shouldCancel = {});

    Result<std::vector<ArchiveEntry>> entries() const;
    Result<ArchiveStats> stats() const;

    // Reads a single entry fully into memory. Fails if the entry is a folder.
    Result<std::vector<std::uint8_t>> readEntry(const std::string& entryPath,
                                                const std::string& password = {}) const;

    // Extracts selected entries (or all when onlyPaths is empty) under destDir.
    // Protects against path traversal ("zip slip").
    Status extract(const std::string& destDir, const ExtractOptions& options = {}) const;

    // Extracts a single entry to an exact destination file path.
    Status extractEntryTo(const std::string& entryPath, const std::string& destFilePath,
                          const std::string& password = {}) const;

    // Reads an entry to a memory buffer with progress reporting.
    Result<std::vector<std::uint8_t>> readEntryWithProgress(const std::string& entryPath,
                                                           const std::string& password,
                                                           ProgressCallback progress) const;

    // Adds a file on disk at archivePath (creates parent directory entries).
    Status addFile(const std::string& archivePath, const std::string& sourcePath,
                   const AddOptions& options = {});

    // Adds a directory on disk recursively at archivePrefix.
    Status addPath(const std::string& sourcePath, const std::string& archivePrefix,
                   const AddOptions& options = {});

    // A new entry gets the given modification time, or the current time when it is 0.
    Status addDirectoryEntry(const std::string& archivePath, std::int64_t modified = 0);

    Status removeEntry(const std::string& entryPath);
    Status renameEntry(const std::string& fromPath, const std::string& toPath);

    Result<std::string> comment() const;
    Status setComment(const std::string& comment);
    Status changePassword(const std::string& previous, const std::string& replacement);

    // Runs a CRC check over all entries.
    Status test(const std::string& password = {}, ProgressCallback progress = {},
                std::function<bool()> shouldCancel = {}) const;

    // Verifies one entry's CRC and reports whether it is intact.
    Result<bool> testEntry(const std::string& entryPath, const std::string& password = {}) const;

    static std::string errorString(int zipErrorCode);

private:
    Result<bool> testIndex(std::uint64_t index, const std::string& name, const std::string& password) const;

    // Stores the symbolic link itself instead of the file it points to.
    Status addLink(const std::string& archivePath, const std::string& sourcePath, const AddOptions& options);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bs
