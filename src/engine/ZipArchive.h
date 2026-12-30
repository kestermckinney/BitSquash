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
    bool removeMacFiles = false;
    bool requireNew = false;
    std::string archiveComment;
    std::string extraParameters;
    int threads = 0; // 0 lets the compression library decide
    std::uint64_t splitBytes = 0;
    std::function<bool(const ArchiveEntry&)> includeEntry;
    std::function<bool()> shouldCancel;
};

inline bool isMacMetadata(const std::filesystem::path& path) {
    const auto name = native::pathUtf8(path.filename());
    return name == "__MACOSX" || name == ".DS_Store" || name.starts_with("._");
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
