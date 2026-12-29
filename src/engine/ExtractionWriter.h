#pragma once

#include "ZipArchive.h"

#include <filesystem>
#include <string>
#include <vector>

namespace bs {

// Writes a file next to its destination and swaps it in on commit(). An existing
// destination stays untouched when the archive is damaged or the job is cancelled.
class StagedFile {
public:
    // mode holds Unix permission bits. The process umask still applies.
    static Result<StagedFile> create(const std::filesystem::path& target, unsigned mode = 0,
                                     const std::string& quarantine = {});
    StagedFile(StagedFile&& other) noexcept;
    StagedFile& operator=(StagedFile&&) = delete;
    ~StagedFile();

    Status write(const void* data, std::size_t size);
    Status resize(std::uint64_t size);
    Status commit(std::int64_t modified = 0);

private:
    StagedFile(std::filesystem::path target, std::filesystem::path temporary, int descriptor);
    std::filesystem::path target_;
    std::filesystem::path temporary_;
    int descriptor_ = -1;
};

// macOS marks downloads with a quarantine attribute so that apps are checked on first launch.
// Reading returns an empty string when there is none.
std::string readQuarantine(const std::filesystem::path& file);
Status writeQuarantine(const std::filesystem::path& file, const std::string& value);
// The value for files extracted from a quarantined archive. Approval of the archive does not carry over.
std::string inheritedQuarantine(const std::string& archiveValue);
std::string quarantineFor(const ExtractOptions& options, const std::filesystem::path& root,
                          const std::filesystem::path& output);
// Creates missing folders below root and marks each new one.
Status createFolders(const std::filesystem::path& root, const std::filesystem::path& folder,
                     const ExtractOptions& options);

// True when a symbolic link at `link` (relative to a root folder) cannot lead outside that root.
bool isContainedLink(const std::filesystem::path& link, const std::string& target);

// Creates symbolic links after all other entries, so no archive entry is written through one.
class LinkWriter {
public:
    void add(ArchiveEntry entry, std::filesystem::path relative, std::string target);
    // Links that would leave the destination are skipped and named in Status::warning.
    Status finish(const std::filesystem::path& root, const std::filesystem::path& archive,
                  const ExtractOptions& options) const;

private:
    struct Link {
        ArchiveEntry entry;
        std::filesystem::path relative;
        std::string target;
    };
    std::vector<Link> links_;
};

} // namespace bs
